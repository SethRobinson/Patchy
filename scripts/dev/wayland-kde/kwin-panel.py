# Docks a plain panel to the bottom edge of a virtual KWin through zwlr_layer_shell_v1, with an
# exclusive zone, so the compositor has a work area smaller than its output the way a Plasma
# desktop does (no Wayland protocol tells an application about it; GitHub issue 832).
# A raw Wayland client: no libraries. Runs until it is stopped.
#   kwin-panel.py SOCKET [HEIGHT]
import array, os, socket, struct, sys

sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
sock.connect(sys.argv[1])
height = int(sys.argv[2]) if len(sys.argv) > 2 else 44
buf = b""

REGISTRY, SYNC, COMPOSITOR, SHM, LAYER_SHELL, SURFACE, LAYER, POOL, BUFFER = range(2, 11)
ANCHOR_BOTTOM_LEFT_RIGHT = 2 | 4 | 8


def send(obj, opcode, payload=b"", fds=()):
    size = 8 + len(payload)
    data = struct.pack("<II", obj, (size << 16) | opcode) + payload
    ancillary = [(socket.SOL_SOCKET, socket.SCM_RIGHTS, array.array("i", fds))] if fds else []
    sock.sendmsg([data], ancillary)


def string(text):
    data = text.encode() + b"\0"
    return struct.pack("<I", len(data)) + data + b"\0" * ((4 - len(data) % 4) % 4)


def events():
    global buf
    while True:
        while len(buf) < 8 or len(buf) < struct.unpack("<I", buf[4:8])[0] >> 16:
            data = sock.recv(65536)
            if not data:
                sys.exit("kwin-panel: compositor closed the connection")
            buf += data
        obj, word = struct.unpack("<II", buf[:8])
        body, buf = buf[8:word >> 16], buf[word >> 16:]
        if obj == 1 and word & 0xFFFF == 0:
            sys.exit(f"kwin-panel: protocol error: {body!r}")
        yield obj, word & 0xFFFF, body


send(1, 1, struct.pack("<I", REGISTRY))
send(1, 0, struct.pack("<I", SYNC))
stream = events()
globals_ = {}
for obj, opcode, body in stream:
    if obj == REGISTRY and opcode == 0:
        name, length = struct.unpack("<II", body[:8])
        globals_[body[8:8 + length - 1].decode()] = name
    elif obj == SYNC:
        break
for iface, version, new_id in (("wl_compositor", 4, COMPOSITOR), ("wl_shm", 1, SHM),
                               ("zwlr_layer_shell_v1", 1, LAYER_SHELL)):
    send(REGISTRY, 0, struct.pack("<I", globals_[iface]) + string(iface) + struct.pack("<II", version, new_id))
send(COMPOSITOR, 0, struct.pack("<I", SURFACE))
# get_layer_surface(id, surface, output none, layer top, namespace)
send(LAYER_SHELL, 0, struct.pack("<IIII", LAYER, SURFACE, 0, 2) + string("rig-panel"))
send(LAYER, 0, struct.pack("<II", 0, height))
send(LAYER, 1, struct.pack("<I", ANCHOR_BOTTOM_LEFT_RIGHT))
send(LAYER, 2, struct.pack("<i", height))
send(SURFACE, 6)
for obj, opcode, body in stream:
    if obj != LAYER:
        continue
    if opcode == 1:
        sys.exit("kwin-panel: closed by the compositor")
    serial, width, given = struct.unpack("<III", body)
    send(LAYER, 6, struct.pack("<I", serial))
    stride, size = width * 4, width * 4 * given
    fd = os.memfd_create("rig-panel")
    os.write(fd, bytes((0xF0, 0xEE, 0xEC, 0xFF)) * (width * given))
    send(SHM, 0, struct.pack("<Ii", POOL, size), (fd,))
    send(POOL, 0, struct.pack("<IiiiiI", BUFFER, 0, width, given, stride, 1))
    send(SURFACE, 1, struct.pack("<Iii", BUFFER, 0, 0))
    send(SURFACE, 2, struct.pack("<iiii", 0, 0, width, given))
    send(SURFACE, 6)
    print(f"panel {width}x{given}", flush=True)
    break
for _ in stream:
    pass
