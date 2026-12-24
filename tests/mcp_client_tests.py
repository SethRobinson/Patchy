"""End-to-end tests using the official Python MCP client (development dependency).

Run from the repository root with: python tests/mcp_client_tests.py <patchy-mcp>
All artifacts stay under the project. No desktop UI or existing app is controlled.
"""
import asyncio
import base64
import configparser
import json
import os
from pathlib import Path
import queue
import shutil
import socket
import subprocess
import sys
import threading
import time
import uuid

from mcp import ClientSession, StdioServerParameters
from mcp.client.stdio import stdio_client

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "test-artifacts" / "mcp"
SESSION_TEMP = OUT / "sessions" / ("run-" + str(time.time_ns()))
TEMP_ENV = {key: str(SESSION_TEMP) for key in ("TMPDIR", "TEMP", "TMP")}
TEMP_ENV["PATCHY_SETTINGS_DIR"] = str(OUT / "brush-settings")
# Never the user's AutoRecover folder: an app adopts orphaned snapshots it finds there as
# extra "(Recovered)" documents (docs/document-recovery.md). Attached-app tests use their own.
TEMP_ENV["PATCHY_RECOVERY_DIR"] = str(SESSION_TEMP / "recovery")


def headless_without_desktop_bus(exe):
    if not sys.platform.startswith("linux"):
        return
    # Accept connections into a backlog but never answer D-Bus authentication.
    # A Qt portal lookup during QApplication startup would hang before MCP EOF.
    endpoint = OUT / ("bus-" + uuid.uuid4().hex[:12])
    try:
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as bus:
            bus.bind(str(endpoint))
            bus.listen(8)
            env = {**os.environ, **TEMP_ENV,
                   "DBUS_SESSION_BUS_ADDRESS": "unix:path=" + str(endpoint)}
            closed = subprocess.run([str(exe), "--attach"], input=b"", capture_output=True,
                                    env=env, cwd=OUT, timeout=5)
            assert closed.returncode == 0 and not closed.stdout, closed.stderr
            script = SESSION_TEMP / "no-desktop-bus.js"
            script.write_text("app.newDocument(8,8); console.log('no desktop bus');", encoding="utf-8")
            ran = subprocess.run([str(matching_app(exe)), "--headless", "--run-script", str(script)],
                                 capture_output=True, env=env, cwd=OUT, timeout=10)
            assert ran.returncode == 0, ran.stderr
    finally:
        endpoint.unlink(missing_ok=True)
    print("[PASS] Headless startup: MCP EOF and scripting ignore an unresponsive desktop bus")


def prompt_exit_after_close(exe):
    # An MCP client gives a connector 2 s to exit after it closes stdin, then kills it, and a
    # killed connector cannot remove its session settings folder. A fresh workspace seeds its
    # default patterns for 1.5 to 2 s after it starts, and the quit used to wait for all of it
    # (docs/ai-control.md). Closed right after initialize, it must now exit well inside that.
    for _ in range(2):
        process = subprocess.Popen([str(exe)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                   stderr=subprocess.DEVNULL, env={**os.environ, **TEMP_ENV}, cwd=OUT)
        process.stdin.write((json.dumps({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {
            "protocolVersion": "2025-06-18", "capabilities": {},
            "clientInfo": {"name": "exit-check", "version": "1"}}}) + "\n").encode())
        process.stdin.flush()
        assert json.loads(process.stdout.readline())["id"] == 1
        closed = time.monotonic()
        process.stdin.close()
        try:
            process.wait(timeout=30)
        finally:
            if process.poll() is None:
                process.kill()
        took = time.monotonic() - closed
        assert process.returncode == 0, process.returncode
        assert took < 1.5, "the connector took %.2f s to exit after stdin closed" % took
        assert not list(SESSION_TEMP.glob("patchy-mcp-*")), "Session settings were not cleaned up"
    print("[PASS] Prompt exit: an idle connector exits %.2f s after stdin closes, settings removed" % took)


async def sdk_workflow(exe):
    async with stdio_client(StdioServerParameters(command=str(exe), cwd=str(OUT), env=TEMP_ENV)) as (read, write):
        async with ClientSession(read, write) as session:
            initialized = await session.initialize()
            assert initialized.serverInfo.name == "patchy"
            listed = await session.list_tools()
            assert len(listed.tools) == 8

            async def call(name, args=None, error=False):
                result = await session.call_tool(name, args or {})
                assert bool(result.isError) == error, result.model_dump()
                return result

            info = (await call("get_info")).structuredContent
            assert info["mode"] == "offscreen" and not info["windowVisible"]
            assert info["workspaceAvailable"]
            kit = Path(info["skillDirectory"])
            assert (kit / "SKILL.md").is_file()
            # A client installs only the stable entry point. All working
            # instructions come from the connected installation, not this copy.
            installed = OUT / "client-skills" / ("patchy-control-" + str(time.time_ns()))
            installed.mkdir(parents=True)
            shutil.copyfile(kit / "SKILL.md", installed / "SKILL.md")
            bootstrap = (installed / "SKILL.md").read_bytes()
            workflow = (await call("get_help", {"topic": "workflow"})).structuredContent["text"]
            assert workflow == (kit / "references" / "workflow.md").read_bytes().decode("utf-8")
            assert workflow != bootstrap.decode("utf-8")
            assert (await call("get_help")).structuredContent["text"] == workflow
            assert list(installed.iterdir()) == [installed / "SKILL.md"]
            assert (installed / "SKILL.md").read_bytes() == bootstrap
            assert (await call("get_state")).structuredContent["documents"] == []
            assert "slowMode" in info["capabilities"]
            assert "pauseAutomation" in info["capabilities"]
            assert not (await call("get_state")).structuredContent["paused"]
            assert not (await call("get_state")).structuredContent["slowMode"]
            assert not (await call("get_state")).structuredContent["slowModeAvailable"]
            slow_doc = (await call("execute_script", {"code":
                "var d=app.newDocument(32,32);var l=d.addLayer('Slow ink');"
                "patchy.setResult({documentId:d.id,layerId:l.id});"})).structuredContent["result"]
            async def slow_preview():
                preview = await call("get_preview", {"documentId": slow_doc["documentId"]})
                return next(x.data for x in preview.content if x.type == "image")
            blank = await slow_preview()
            before_slow = (await call("get_state")).structuredContent
            await call("execute_script", {"code": "patchy.ui.slowMode=true;"}, error=True)
            assert (await call("get_state")).structuredContent == before_slow
            await call("execute_script", {"code": "patchy.ui.paused=true;"}, error=True)
            assert (await call("get_state")).structuredContent == before_slow
            await call("draw_strokes", {**slow_doc, "strokes": [
                {"size": 12, "color": "#883322", "points": [{"x": 8, "y": 8}]},
                {"size": 12, "color": "#224488", "points": [{"x": 24, "y": 24}]}]})
            painted = await slow_preview()
            await call("undo", {"documentId": slow_doc["documentId"]})
            assert await slow_preview() == blank
            await call("redo", {"documentId": slow_doc["documentId"]})
            assert await slow_preview() == painted
            await call("execute_script", {"code": "patchy.ui.slowMode=false;app.activeDocument.close();"})
            help_result = (await call("get_help", {"topic": "api"})).structuredContent
            assert "drawStrokes" in help_result["text"]
            assert help_result["text"] == (kit / "references" / "patchy.d.ts").read_bytes().decode("utf-8")
            assert (await call("get_help", {"topic": "reference-art"})).structuredContent["text"]
            assert {"vectorShapes", "vectorPaths", "vectorMasks", "vectorPaints"} <= set(info["capabilities"])
            assert {"brushTips", "brushPresets", "brushDynamics", "mixerBrush", "wetEdges", "timedAirbrush"} <= set(info["capabilities"])
            assert (await call("get_help", {"topic": "painting-guide"})).structuredContent["text"]
            abr_path = OUT / "ブラシ-dynamics.abr"
            shutil.copyfile(ROOT / "test-fixtures" / "abr" / "photoshop-dynamics.abr", abr_path)
            imported = (await call("execute_script", {"code":
                f"patchy.setResult(patchy.brushes.importAbr({json.dumps(str(abr_path))}));"})).structuredContent["result"]
            assert imported["ids"] and isinstance(imported["warnings"], list)
            resolved = (await call("execute_script", {"code":
                f"patchy.setResult(patchy.brushes.resolve({{tipId:{json.dumps(imported['ids'][0])}}}));"})).structuredContent["result"]
            assert abs(resolved["settings"]["dynamics"]["sizeJitter"] - .37) < 1e-9
            for topic in ("vector-art", "edit-shape", "paths-masks"):
                assert (await call("get_help", {"topic": topic})).structuredContent["text"] == (kit / "scripts" / (topic + ".js")).read_bytes().decode("utf-8")
            created = (await call("execute_script", {
                "code": (kit / "scripts" / "pixel-art.js").read_text(encoding="utf-8"),
                "args": {"out": str(OUT)},
            })).structuredContent
            assert created["status"] == "done"
            doc_id = created["result"]["documentId"]
            layer_id = created["result"]["layerId"]
            state_before = (await call("get_state")).structuredContent
            preview = await call("get_preview", {"documentId": doc_id,
                "options": {"nearestNeighbor": True, "maxWidth": 256, "maxHeight": 256}})
            original = base64.b64decode(next(x.data for x in preview.content if x.type == "image"))
            assert original.startswith(b"\x89PNG\r\n\x1a\n")
            (OUT / "mcp-original.png").write_bytes(original)
            assert preview.structuredContent["width"] == 256
            assert (await call("get_state")).structuredContent == state_before
            await call("draw_strokes", {"documentId": doc_id, "layerId": layer_id,
                "strokes": [{"color": "#ffffff", "size": 1, "seed": 0,
                             "points": [{"x": 1, "y": 1}, {"x": 28, "y": 1}]}]})
            changed = await call("get_preview", {"documentId": doc_id,
                "options": {"nearestNeighbor": True, "maxWidth": 256, "maxHeight": 256}})
            changed_png = base64.b64decode(next(x.data for x in changed.content if x.type == "image"))
            assert changed_png != original
            assert (await call("undo", {"documentId": doc_id})).structuredContent["changed"]
            restored = await call("get_preview", {"documentId": doc_id,
                "options": {"nearestNeighbor": True, "maxWidth": 256, "maxHeight": 256}})
            assert base64.b64decode(next(x.data for x in restored.content if x.type == "image")) == original
            await call("redo", {"documentId": doc_id})
            result = (await call("execute_script", {"code": "patchy.setResult(typeof doc);"})).structuredContent
            assert result["result"] == "undefined"
            # A malformed batch must not paint its earlier valid stroke.
            before_bad = (await call("get_state")).structuredContent
            await call("draw_strokes", {"documentId": doc_id, "layerId": layer_id,
                "strokes": [{"points": [{"x": 2, "y": 2}]}, {"points": [], "size": 0}]}, error=True)
            assert (await call("get_state")).structuredContent == before_bad
            await call("get_preview", {"documentId": "999999"}, error=True)
            await call("get_preview", {"options": {"maxWidth": -1}}, error=True)
            await call("execute_script", {"code": "app.runCommand('file.open');"}, error=True)
            await call("execute_script", {"code": "patchy.ui.createCanvas();"}, error=True)
            await call("execute_script", {"code": "app.undoEnabled=false;"}, error=True)
            await call("execute_script", {"code": "var l=app.activeDocument.addLayer('Partial'); throw new Error('expected');"}, error=True)
            partial = (await call("get_state")).structuredContent
            assert partial["documents"][0]["layers"][-1]["name"] == "Partial"
            await call("undo", {"documentId": doc_id})
            final = OUT / "final.psd"
            saved = (await call("execute_script", {"code":
                f"var d=app.getDocument({json.dumps(doc_id)}); patchy.setResult(d.saveAs({json.dumps(str(final))}));"})).structuredContent
            assert saved["result"] and final.stat().st_size > 0
            await call("execute_script", {"code": f"app.open({json.dumps(str(final))});"})
            assert len((await call("get_state")).structuredContent["documents"]) == 2
            reopened = await call("get_preview", {"options": {
                "nearestNeighbor": True, "maxWidth": 256, "maxHeight": 256}})
            assert base64.b64decode(next(x.data for x in reopened.content if x.type == "image")) == changed_png
            assert (await call("get_preview", {"target": "window"})).structuredContent["offscreen"]
            # The view API stages window captures where menu commands are refused.
            zoomed = (await call("execute_script", {"code":
                "patchy.ui.setWindowSize(1000, 700); patchy.ui.fitOnScreen(); var fit = patchy.ui.zoom;"
                " patchy.ui.zoom = 400; patchy.setResult({fit: fit, zoom: patchy.ui.zoom});"})).structuredContent["result"]
            assert zoomed["fit"] > 0 and zoomed["zoom"] == 400
            window = await call("get_preview", {"target": "window"})
            # The window never goes under its minimum, which holds the Options bar wrapped at
            # that width (wider fonts wrap it further, as on Linux).
            assert window.structuredContent["width"] == 1000 and window.structuredContent["height"] >= 700
            await call("execute_script", {"code": "patchy.ui.zoom = NaN;"}, error=True)
            # Exercise every shipped example without relying on a source checkout.
            for script, args in [("painting", {"out": str(OUT)}),
                                 ("brush-swatches", {"out": str(OUT)}),
                                 ("wet-paint", {"out": str(OUT)}),
                                 ("fur-strokes", {"out": str(OUT)}),
                                 ("timed-brush", {"out": str(OUT)}),
                                 ("brush-library", {}),
                                 ("edit-document", {"input": str(final), "output": str(OUT / "edited.psd")})]:
                await call("execute_script", {"code": (kit / "scripts" / (script + ".js")).read_text(encoding="utf-8"), "args": args})
            vector_code = (kit / "scripts" / "vector-art.js").read_text(encoding="utf-8")
            vector_id = ""
            for stage in range(1, 9):
                result = (await call("execute_script", {"code": vector_code, "args": {
                    "stage": str(stage), "documentId": vector_id, "watch": "true",
                    "output": str(OUT / "vector-example")}})).structuredContent
                vector_id = result["result"]["documentId"]
                preview = await call("get_preview", {"documentId": vector_id, "options": {"maxWidth": 480, "maxHeight": 480}})
                (OUT / ("vector-stage-%d.png" % stage)).write_bytes(base64.b64decode(next(x.data for x in preview.content if x.type == "image")))
            inspected = (await call("execute_script", {"code": "var d=app.getDocument(patchy.args.documentId); patchy.setResult({layerId:d.findLayer('Head').id,shape:d.findLayer('Head').getShape()});",
                                                    "args": {"documentId": vector_id}})).structuredContent["result"]
            assert inspected["shape"]["editable"] and inspected["shape"]["path"]["subpaths"]
            target_args = {"documentId": vector_id, "layerId": inspected["layerId"]}
            await call("execute_script", {"code": "app.getDocument(patchy.args.documentId).getLayer(patchy.args.layerId).updateShape({fill:'#112233'}); throw Error('later failure');",
                                          "args": target_args}, error=True)
            await call("undo", {"documentId": vector_id})
            restored = (await call("execute_script", {"code": "patchy.setResult(app.getDocument(patchy.args.documentId).getLayer(patchy.args.layerId).getShape());",
                                                     "args": target_args})).structuredContent["result"]
            assert restored == inspected["shape"], "Earlier vector edits must remain undoable after a later script failure"
            for example, action in (("edit-shape", "inspect"), ("edit-shape", "revise"), ("paths-masks", "create"), ("paths-masks", "selection")):
                await call("execute_script", {"code": (kit / "scripts" / (example + ".js")).read_text(encoding="utf-8"),
                                              "args": {"documentId": vector_id, "layerId": inspected["layerId"], "action": action}})
    print("[PASS] MCP SDK: discovery, examples, persistent edits, previews, undo/redo, errors, save/reopen")
    assert not list(SESSION_TEMP.glob("patchy-mcp-*")), "Session settings were not cleaned up"


async def visible_options(exe):
    # Test the flag without opening a desktop window. Report the actual backend.
    params = StdioServerParameters(command=str(exe), args=["--visible"], cwd=str(OUT),
                                   env={**TEMP_ENV, "QT_QPA_PLATFORM": "offscreen"})
    async with stdio_client(params) as (read, write):
        async with ClientSession(read, write) as session:
            await session.initialize()
            info = await session.call_tool("get_info", {})
            assert not info.isError
            assert info.structuredContent["mode"] == "offscreen"
            assert info.structuredContent["platform"] == "offscreen"
            assert not info.structuredContent["windowVisible"]
            assert not info.structuredContent["liveWindowAttachment"]
            made = await session.call_tool("execute_script", {"code": "app.newDocument(64,64);"})
            assert not made.isError
            preview = await session.call_tool("get_preview", {"target": "window"})
            assert not preview.isError and preview.structuredContent["offscreen"]
    assert not list(SESSION_TEMP.glob("patchy-mcp-*")), "Session settings were not cleaned up"
    invalid = subprocess.run([str(exe), "--visible", "--invalid"], capture_output=True,
                             cwd=OUT, env={**os.environ, **TEMP_ENV}, timeout=30)
    assert invalid.returncode == 2 and b"Usage:" in invalid.stderr
    print("[PASS] MCP visible option: protocol, actual-backend metadata, isolation, invalid arguments")


def matching_app(exe):
    candidates = [exe.with_name("patchy.exe"), exe.with_name("patchy"),
                  exe.parent / "Patchy.app" / "Contents" / "MacOS" / "Patchy",
                  exe.with_name("Patchy")]
    app_exe = next((path for path in candidates if path.is_file()), None)
    assert app_exe, "The matching Patchy application is required for attachment tests"
    return app_exe


async def attached_workspace(exe):
    app_exe = matching_app(exe)
    endpoint = "PatchyMcpTest-" + uuid.uuid4().hex
    if os.name != "nt":
        # Unix sockets have a short path limit. The isolated TMPDIR below is
        # deliberately deep, so put this socket directly in our artifact area.
        endpoint = str(OUT / ("s-" + uuid.uuid4().hex[:12]))
    settings = SESSION_TEMP / "attached-settings"
    ini = settings / "RTsoft" / "Patchy" / "Patchy.ini"
    ini.parent.mkdir(parents=True)
    # A profile with settings and no version record shows the What's New notes in a modal
    # dialog at startup (docs/auto-update-upgrade-notes.md), which holds off the workspace.
    ini.write_text("[updates]\ncheckOnStartup=false\nneverShowReleaseNotes=true\n", encoding="utf-8")
    env = {**os.environ, **TEMP_ENV, "QT_QPA_PLATFORM": "offscreen",
           "PATCHY_SETTINGS_DIR": str(settings), "PATCHY_MCP_ENDPOINT": endpoint,
           "PATCHY_RECOVERY_DIR": str(SESSION_TEMP / "attached-recovery"),
           "PATCHY_NO_SINGLE_INSTANCE": "1", "PATCHY_NO_SOUND": "1"}
    original = OUT / "final.psd"
    original_bytes = original.read_bytes()
    params = StdioServerParameters(command=str(exe), args=["--attach"], cwd=str(OUT), env=env)
    with (OUT / "attached-app-stderr.log").open("w", encoding="utf-8") as log:
        app = subprocess.Popen([str(app_exe), str(original)], cwd=OUT, env=env,
                               stdout=log, stderr=log)
        try:
            initialized = False
            deadline = time.monotonic() + 45
            while True:
                try:
                    async with stdio_client(params, errlog=log) as (read, write):
                        async with ClientSession(read, write) as client:
                            await client.initialize()
                            discovered = await client.call_tool("get_info", {})
                            if discovered.isError and discovered.structuredContent["error"] == "workspace_unavailable":
                                raise RuntimeError("Workspace is still starting")
                            initialized = True
                            assert not discovered.isError
                            info = discovered.structuredContent
                            assert info["liveWindowAttachment"] and info["requiresExpectedState"]
                            assert info["workspace"] == "attached" and int(info["processId"]) == app.pid
                            state = (await client.call_tool("get_state", {})).structuredContent
                            assert len(state["documents"]) == 1
                            assert Path(state["documents"][0]["path"]) == original
                            assert not state["documents"][0]["modified"]
                            slow_enabled = await client.call_tool("execute_script", {"code":
                                "patchy.ui.slowMode=true;", "expectedState": state["stateToken"]})
                            assert not slow_enabled.isError
                            slow_state = (await client.call_tool("get_state", {})).structuredContent
                            assert slow_state["slowMode"] and slow_state["documents"] == state["documents"]
                            assert slow_state["slowModeAvailable"]
                            assert slow_state["stateToken"] != state["stateToken"]
                            slow_window = await client.call_tool("get_preview", {"target": "window"})
                            (OUT / "slow-mode-window.png").write_bytes(base64.b64decode(
                                next(x.data for x in slow_window.content if x.type == "image")))
                            slow_disabled = await client.call_tool("execute_script", {"code":
                                "patchy.ui.slowMode=false;", "expectedState": slow_state["stateToken"]})
                            assert not slow_disabled.isError
                            state = (await client.call_tool("get_state", {})).structuredContent
                            # Brush selection invalidates state without changing document pixels/history.
                            activated = await client.call_tool("execute_script", {"code":
                                "patchy.brushes.activate({size:27,dynamics:{wetEdges:true}});",
                                "expectedState": state["stateToken"]})
                            assert not activated.isError
                            brush_state = (await client.call_tool("get_state", {})).structuredContent
                            assert brush_state["stateToken"] != state["stateToken"]
                            assert not brush_state["documents"][0]["modified"]
                            stale_brush = await client.call_tool("execute_script", {"code": "patchy.setResult(1);",
                                "expectedState": state["stateToken"]})
                            assert stale_brush.isError and stale_brush.structuredContent["error"] == "stale_state"
                            read_brush = await client.call_tool("execute_script", {"code":
                                "patchy.setResult(patchy.brushes.getCurrent());", "expectedState": brush_state["stateToken"]})
                            assert read_brush.structuredContent["result"]["dynamics"]["wetEdges"]
                            assert (await client.call_tool("get_state", {})).structuredContent == brush_state
                            # An isolated workspace writes the same persistent library, never the app's window settings.
                            isolated_params = StdioServerParameters(command=str(exe), cwd=str(OUT), env=env)
                            async with stdio_client(isolated_params, errlog=log) as (ir, iw):
                                async with ClientSession(ir, iw) as isolated:
                                    await isolated.initialize()
                                    saved_brush = await isolated.call_tool("execute_script", {"code":
                                        "patchy.setResult(patchy.brushes.savePreset('Cross-process oil',{size:29,dynamics:{wetEdges:true}}));"})
                                    assert not saved_brush.isError, saved_brush.model_dump()
                                    saved_id = saved_brush.structuredContent["result"]["id"]
                            state = (await client.call_tool("get_state", {})).structuredContent
                            assert state["brushLibraryRevision"] != brush_state["brushLibraryRevision"]
                            assert state["stateToken"] != brush_state["stateToken"]
                            persisted = await client.call_tool("execute_script", {"code":
                                f"patchy.setResult(patchy.brushes.getPreset({json.dumps(saved_id)}));",
                                "expectedState": state["stateToken"]})
                            assert persisted.structuredContent["result"]["name"] == "Cross-process oil"
                            before = await client.call_tool("get_preview", {})
                            assert before.structuredContent["stateToken"] == state["stateToken"]
                            code = "app.activeDocument.addLayer('Face correction').fillRect(0,0,4,4,'#ffc080');"
                            missing = await client.call_tool("execute_script", {"code": code})
                            assert missing.isError and missing.structuredContent["error"] == "stale_state"
                            changed = await client.call_tool("execute_script", {
                                "code": code, "name": "Face correction", "expectedState": state["stateToken"]})
                            assert not changed.isError, changed.model_dump()
                            assert changed.structuredContent["state"]["documents"][0]["modified"]
                            stale = await client.call_tool("execute_script", {"code": code, "expectedState": state["stateToken"]})
                            assert stale.isError and stale.structuredContent["error"] == "stale_state"
                            preview = await client.call_tool("get_preview", {})
                            changed_png = next(x.data for x in preview.content if x.type == "image")
                            assert changed_png != next(x.data for x in before.content if x.type == "image")
                            token = preview.structuredContent["stateToken"]
                            # Up to four clients share the window (docs/companions.md): a
                            # second one attaches beside the first with its own token.
                            async with stdio_client(params, errlog=log) as (er, ew):
                                async with ClientSession(er, ew) as extra:
                                    await extra.initialize()
                                    second = await extra.call_tool("get_info", {})
                                    assert not second.isError, second.model_dump()
                                    assert second.structuredContent["workspace"] == "attached"
                                    extra_state = (await extra.call_tool("get_state", {})).structuredContent
                                    assert extra_state["stateToken"] != token
                                    await extra.send_ping()
                    break
                except Exception:
                    # Retry startup only, never a mutation or failed assertion.
                    if initialized or app.poll() is not None or time.monotonic() >= deadline:
                        raise
                    await asyncio.sleep(0.1)
            assert app.poll() is None, "Disconnect must not close the artist's app"
            async with stdio_client(params, errlog=log) as (read, write):
                async with ClientSession(read, write) as client:
                    await client.initialize()
                    state = (await client.call_tool("get_state", {})).structuredContent
                    assert state["stateToken"] != token
                    assert state["documents"][0]["modified"]
                    preview = await client.call_tool("get_preview", {})
                    assert next(x.data for x in preview.content if x.type == "image") == changed_png
                    undone = await client.call_tool("undo", {"documentId": state["activeDocumentId"],
                                                             "expectedState": state["stateToken"]})
                    assert not undone.isError
                    preview = await client.call_tool("get_preview", {})
                    assert next(x.data for x in preview.content if x.type == "image") == next(x.data for x in before.content if x.type == "image")
            assert original.read_bytes() == original_bytes, "Attachment must not silently save the original"
            # App shutdown leaves discovery usable on the same client session.
            async with stdio_client(params, errlog=log) as (read, write):
                async with ClientSession(read, write) as client:
                    await client.initialize()
                    assert not (await client.call_tool("get_info", {})).isError
                    # A raw companion beside the SDK client (docs/companions.md): it opts in to
                    # events at initialize and receives them through its own stdio proxy.
                    companion = subprocess.Popen([str(exe), "--attach"], stdin=subprocess.PIPE,
                                                 stdout=subprocess.PIPE, stderr=log, cwd=OUT, env=env)
                    inbox = queue.Queue()
                    def companion_reader():
                        for line in companion.stdout:
                            inbox.put(json.loads(line))
                    threading.Thread(target=companion_reader, daemon=True).start()
                    def companion_send(message):
                        companion.stdin.write(json.dumps({"jsonrpc": "2.0", **message}).encode() + b"\n")
                        companion.stdin.flush()
                    def companion_take(match, timeout=30):
                        deadline = time.monotonic() + timeout
                        while True:
                            message = inbox.get(timeout=max(0.1, deadline - time.monotonic()))
                            if match(message):
                                return message
                    try:
                        companion_send({"id": 1, "method": "initialize", "params": {
                            "protocolVersion": "2025-11-25", "clientInfo": {"name": "Companion test", "version": "1"},
                            "capabilities": {"experimental": {"patchy/events": True, "patchy/companion": "io.example.test"}}}})
                        initialized_reply = companion_take(lambda m: m.get("id") == 1)
                        assert "patchy/events" in initialized_reply["result"]["capabilities"]["experimental"]
                        companion_send({"method": "notifications/initialized"})
                        companion_send({"id": 2, "method": "tools/call", "params": {"name": "get_info", "arguments": {}}})
                        companion_info = companion_take(lambda m: m.get("id") == 2)["result"]["structuredContent"]
                        assert companion_info["workspace"] == "attached", companion_info
                        assert companion_info["mainWindow"]["geometry"]["width"] > 0, companion_info
                        current = (await client.call_tool("get_state", {})).structuredContent["stateToken"]
                        selected = await client.call_tool("execute_script", {
                            "code": "app.activeDocument.selection.selectRect(3,4,5,6);", "expectedState": current})
                        assert not selected.isError, selected.model_dump()
                        event = companion_take(lambda m: m.get("method") == "notifications/patchy/event"
                                               and m["params"]["type"] == "selectionChanged")
                        assert event["params"]["bounds"] == {"x": 3, "y": 4, "width": 5, "height": 6}, event
                    finally:
                        companion.stdin.close()
                        try:
                            companion.wait(timeout=15)
                        except subprocess.TimeoutExpired:
                            companion.kill()  # only the test-owned connector process
                            companion.wait()
                    app.terminate()  # only the test-owned offscreen application
                    await asyncio.to_thread(app.wait, 10)
                    absent = await client.call_tool("get_info", {})
                    assert absent.isError and not absent.structuredContent["workspaceAvailable"]
                    assert not (await client.call_tool("get_help", {"topic": "workflow"})).isError
                    await client.send_ping()
        finally:
            if app.poll() is None:
                app.terminate()
                app.wait(timeout=10)
            if os.name != "nt":
                # Crash simulations leave filesystem sockets behind on Unix.
                Path(endpoint).unlink(missing_ok=True)
    print("[PASS] MCP attachment: existing document, guarded edits, previews, several clients, companion events, unsaved reconnect, undo, app exit, no fallback")


async def attached_recovery(exe):
    """One MCP transport survives absent, started, disconnected and restarted apps."""
    endpoint = "PatchyMcpRecovery-" + uuid.uuid4().hex
    if os.name != "nt":
        endpoint = str(OUT / ("r-" + uuid.uuid4().hex[:12]))
    settings = SESSION_TEMP / "recovery-settings"
    ini = settings / "RTsoft" / "Patchy" / "Patchy.ini"
    ini.parent.mkdir(parents=True)
    # A profile with settings and no version record shows the What's New notes in a modal
    # dialog at startup (docs/auto-update-upgrade-notes.md), which holds off the workspace.
    ini.write_text("[updates]\ncheckOnStartup=false\nneverShowReleaseNotes=true\n", encoding="utf-8")
    # Every restart below shares this recovery folder, as one user's launches would.
    env = {**os.environ, **TEMP_ENV, "QT_QPA_PLATFORM": "offscreen",
           "PATCHY_SETTINGS_DIR": str(settings), "PATCHY_MCP_ENDPOINT": endpoint,
           "PATCHY_RECOVERY_DIR": str(SESSION_TEMP / "restart-recovery"),
           "PATCHY_NO_SINGLE_INSTANCE": "1", "PATCHY_NO_SOUND": "1"}
    app_exe = matching_app(exe)
    params = StdioServerParameters(command=str(exe), args=["--attach"], cwd=str(OUT), env=env)
    app = None
    with (OUT / "recovery-stderr.log").open("w", encoding="utf-8") as log:
        try:
            async with stdio_client(params, errlog=log) as (read, write):
                async with ClientSession(read, write) as client:
                    await client.initialize()  # Must succeed before Patchy opens.
                    assert len((await client.list_tools()).tools) == 8
                    assert not (await client.call_tool("get_help", {"topic": "api"})).isError
                    unavailable = await client.call_tool("get_info", {})
                    assert unavailable.isError and unavailable.structuredContent["error"] == "workspace_unavailable"
                    assert unavailable.structuredContent["workspace"] == "attached"
                    assert not unavailable.structuredContent["workspaceAvailable"]
                    blocked = await client.call_tool("execute_script", {"code": "app.newDocument(16,16);"})
                    assert blocked.isError and blocked.structuredContent["error"] == "workspace_unavailable"

                    async def start_app():
                        process = subprocess.Popen([str(app_exe)], cwd=OUT, env=env, stdout=log, stderr=log)
                        deadline = time.monotonic() + 30
                        try:
                            while time.monotonic() < deadline:
                                result = await client.call_tool("get_info", {})
                                if not result.isError:
                                    assert result.structuredContent["workspaceAvailable"]
                                    assert int(result.structuredContent["processId"]) == process.pid
                                    return process
                                assert process.poll() is None
                                await asyncio.sleep(.05)
                            raise AssertionError("Workspace did not become available")
                        except BaseException:
                            process.terminate()
                            process.wait(timeout=10)
                            raise

                    app = await start_app()
                    state = (await client.call_tool("get_state", {})).structuredContent
                    assert state["documents"] == []  # No offline edit was queued.
                    created = await client.call_tool("execute_script", {
                        "code": "var d=app.newDocument(16,16);d.addLayer('Before disconnect').fill('#ff0000');",
                        "expectedState": state["stateToken"]})
                    assert not created.isError
                    old_token = created.structuredContent["state"]["stateToken"]
                    app.terminate()
                    await asyncio.to_thread(app.wait, 10)
                    unavailable = await client.call_tool("get_state", {})
                    assert unavailable.isError
                    await client.send_ping()
                    app = await start_app()
                    stale = await client.call_tool("execute_script", {
                        "code": "app.newDocument(32,32);", "expectedState": old_token})
                    assert stale.isError and stale.structuredContent["error"] == "stale_state"
                    state = (await client.call_tool("get_state", {})).structuredContent
                    assert state["documents"] == [] and state["stateToken"] != old_token

                    # Disconnect during an edit must return an uncertain result,
                    # never replay the script into a later workspace.
                    pending = asyncio.create_task(client.call_tool("execute_script", {
                        "code": "app.newDocument(8,8);setTimeout(function(){},30000);",
                        "expectedState": state["stateToken"]}))
                    # Wait for an observable busy reply proving the request was forwarded.
                    for _ in range(100):
                        await asyncio.sleep(.01)
                        busy = await client.call_tool("get_state", {})
                        if busy.isError and busy.structuredContent["error"] == "busy":
                            break
                    else:
                        raise AssertionError("Edit did not become pending")
                    app.terminate()
                    await asyncio.to_thread(app.wait, 10)
                    interrupted = await asyncio.wait_for(pending, 10)
                    assert interrupted.isError and interrupted.structuredContent["error"] == "workspace_disconnected"
                    assert not interrupted.structuredContent["retrySafe"]
                    app = await start_app()
                    state = (await client.call_tool("get_state", {})).structuredContent
                    assert state["documents"] == []
                    await client.send_ping()
            # Exercise cancellation and malformed input through the recovered
            # proxy, after the SDK releases its single-client attachment.
            protocol_edges(exe, env)
        finally:
            if app is not None and app.poll() is None:
                app.terminate()
                app.wait(timeout=10)
            if os.name != "nt":
                Path(endpoint).unlink(missing_ok=True)
    closed = subprocess.run([str(exe), "--attach"], input=b"", capture_output=True,
                            env=env, cwd=OUT, timeout=10)
    assert closed.returncode == 0 and not closed.stdout
    print("[PASS] MCP recovery: offline discovery, late open, app restart, stale tokens, interrupted edit, no replay, client EOF")


def protocol_edges(exe, attach_env=None):
    log = (OUT / ("attached-protocol-stderr.log" if attach_env else "protocol-stderr.log")).open("w", encoding="utf-8")
    proc = subprocess.Popen([str(exe), *(["--attach"] if attach_env else [])],
                            stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                            stderr=log, cwd=OUT, env={**os.environ, **TEMP_ENV, **(attach_env or {})})
    received = queue.Queue()
    state_token = ""
    def reader():
        for line in proc.stdout:
            received.put(json.loads(line))
    thread = threading.Thread(target=reader, daemon=True)
    thread.start()
    def send(method, params=None, request_id=None):
        message = {"jsonrpc": "2.0", "method": method, "params": params or {}}
        if attach_env and method == "tools/call" and message["params"].get("name") == "execute_script":
            message["params"]["arguments"]["expectedState"] = state_token
        if request_id is not None:
            message["id"] = request_id
        proc.stdin.write(json.dumps(message).encode() + b"\n")
        proc.stdin.flush()
    def take(request_id):
        nonlocal state_token
        message = received.get(timeout=30)
        assert message["id"] == request_id, message
        data = message.get("result", {}).get("structuredContent", {})
        state = data.get("state", data)
        state_token = state.get("stateToken", state_token)
        return message
    # Scripts signal progress by writing a marker file; the test waits for it
    # instead of sleeping, so a loaded machine cannot make the cancel arrive
    # before the work it is meant to interrupt.
    mode = "attached" if attach_env else "owned"
    def marker(name):
        path = SESSION_TEMP / f"protocol-{mode}-{name}.ready"
        path.unlink(missing_ok=True)
        return path
    def wait_for_marker(path, timeout=30):
        deadline = time.monotonic() + timeout
        while not path.is_file():
            assert proc.poll() is None, "connector exited before the script signalled"
            assert time.monotonic() < deadline, f"script never wrote {path.name}"
            time.sleep(0.01)
    try:
        send("initialize", {"protocolVersion": "2025-06-18", "capabilities": {},
                            "clientInfo": {"name": "test", "version": "1"}}, 1)
        assert take(1)["result"]["protocolVersion"] == "2025-06-18"
        send("notifications/initialized")
        send("tools/call", {"name": "get_state"}, 100)
        assert take(100)["result"]["structuredContent"]["documents"] == []
        partial = marker("partial-cancel")
        send("tools/call", {"name": "execute_script", "arguments": {
            "code": "app.newDocument(8,8).addShape('Partial cancel',{type:'ellipse',x:1,y:1,width:6,height:6});"
                    f"patchy.io.writeTextFile({json.dumps(str(partial))},'ready'); while(true){{}}"}}, 2)
        wait_for_marker(partial)
        send("tools/call", {"name": "get_state"}, 3)
        assert take(3)["result"]["structuredContent"]["error"] == "busy"
        send("notifications/cancelled", {"requestId": 2, "reason": "test cancellation"})
        cancelled = take(2)["result"]
        assert cancelled["isError"]
        assert cancelled["structuredContent"]["status"] == "cancelled"
        assert cancelled["structuredContent"]["state"]["documents"][0]["canUndo"]
        assert cancelled["structuredContent"]["state"]["documents"][0]["layers"][-1]["isShape"]
        send("tools/call", {"name": "execute_script", "arguments": {"code": "patchy.setResult(42);"}}, 4)
        assert take(4)["result"]["structuredContent"]["result"] == 42
        # Cancel inside simulated native painting, not just inside JavaScript.
        send("tools/call", {"name": "execute_script", "arguments": {"code":
            "app.newDocument(256,256).addLayer('Cancelled airbrush');"}}, 14)
        assert not take(14)["result"]["isError"]
        # The stroke call blocks the engine until it is cancelled, so the marker
        # is written as the statement right before it: the cancel round trip is
        # far longer than the gap between the write returning and native painting.
        stroke = marker("native-stroke")
        send("tools/call", {"name": "execute_script", "arguments": {"code":
            f"patchy.io.writeTextFile({json.dumps(str(stroke))},'ready');"
            "app.activeDocument.activeLayer.drawStrokes([{size:256,flow:10,airbrush:true,points:["
            "{x:128,y:128,timeMs:0},{x:128,y:128,timeMs:3600000}]}]);"}}, 15)
        wait_for_marker(stroke)
        send("notifications/cancelled", {"requestId": 15, "reason": "native stroke stop"})
        paint_cancelled = take(15)["result"]
        assert paint_cancelled["isError"] and paint_cancelled["structuredContent"]["status"] == "cancelled", paint_cancelled
        assert paint_cancelled["structuredContent"]["state"]["documents"][-1]["canUndo"]
        assert paint_cancelled["structuredContent"]["state"]["currentBrush"] == cancelled["structuredContent"]["state"]["currentBrush"]
        send("tools/call", {"name": "execute_script", "arguments": {"code": "patchy.setResult(43);"}}, 16)
        assert take(16)["result"]["structuredContent"]["result"] == 43
        # Immediate cancellation must not get lost while the engine is created.
        for request_id in range(20, 30):
            send("tools/call", {"name": "execute_script", "arguments": {"code": "while(true){}"}}, request_id)
            send("notifications/cancelled", {"requestId": request_id})
            assert take(request_id)["result"]["isError"]
        proc.stdin.write(b"{bad json}\n")
        proc.stdin.flush()
        assert received.get(timeout=5)["error"]["code"] == -32700
        # Disconnect while a callback keeps the run alive.
        send("tools/call", {"name": "execute_script", "arguments": {"code": "setInterval(function(){},50);"}}, 5)
        proc.stdin.close()
        assert proc.wait(timeout=15) == 0
        thread.join(timeout=2)
        assert not list(SESSION_TEMP.glob("patchy-mcp-*")), "Session settings were not cleaned up"
    finally:
        if proc.poll() is None:
            proc.kill()  # only the test-owned background process
            proc.wait()
        log.close()
    print("[PASS] MCP " + ("attached " if attach_env else "") + "protocol: version negotiation, busy, tight-loop cancellation, recovery, malformed JSON, disconnect")


async def shared_recent_history(exe):
    candidates = [exe.with_name("patchy.exe"), exe.with_name("patchy"),
                  exe.parent / "Patchy.app" / "Contents" / "MacOS" / "Patchy",
                  exe.with_name("Patchy")]
    app_exe = next(path for path in candidates if path.is_file())
    root = SESSION_TEMP / "recent-history"
    settings_root = root / "settings"
    ini = settings_root / "RTsoft" / "Patchy" / "Patchy.ini"
    ini.parent.mkdir(parents=True)
    ini.write_text("[view]\nvectorPreview=true\n[window]\nrecentHistorySentinel=keep\n", encoding="utf-8")
    env = {**os.environ, **TEMP_ENV, "PATCHY_SETTINGS_DIR": str(settings_root)}
    env.pop("PATCHY_RECENT_SETTINGS_FILE", None)
    env.pop("PATCHY_BRUSH_SETTINGS_FILE", None)
    source = root / "source.psd"
    copy_dir = root / "copies"
    copy_dir.mkdir()
    copy = copy_dir / "flat.png"
    saved = copy_dir / "mcp.psd"
    script = root / "create.js"
    script.write_text(
        "var d=app.newDocument(8,8); d.addLayer('One'); d.addLayer('Two');"
        f"if(!d.saveAs({json.dumps(source.as_posix())})) throw new Error('save');"
        f"if(!d.exportAs({json.dumps(copy.as_posix())})) throw new Error('copy');",
        encoding="utf-8")
    def history(key):
        data = configparser.ConfigParser(interpolation=None)
        data.read(ini, encoding="utf-8")
        value = data.get("General", key, fallback="")
        return [part.strip().strip('"') for part in value.split(",") if part.strip()]

    run = subprocess.run([str(app_exe), "--headless", "--run-script", str(script)],
                         env=env, cwd=root, capture_output=True, timeout=60)
    assert run.returncode == 0, run.stderr.decode(errors="replace")
    assert history("recentFiles") == [copy.as_posix(), source.as_posix()]
    assert history("recentFolders") == [copy_dir.as_posix(), root.as_posix()]
    params = StdioServerParameters(command=str(exe), cwd=str(root), env=env)
    # Both connectors start before either writes, exercising stale-workspace merges.
    async with stdio_client(params) as (read_a, write_a), stdio_client(params) as (read_b, write_b):
        async with ClientSession(read_a, write_a) as a, ClientSession(read_b, write_b) as b:
            await a.initialize()
            await b.initialize()
            opened = await a.call_tool("execute_script", {"code":
                f"app.open({json.dumps(source.as_posix())});"})
            assert not opened.isError, opened.model_dump()
            assert history("recentFiles") == [source.as_posix(), copy.as_posix()]
            exported = await b.call_tool("execute_script", {"code":
                "var d=app.newDocument(8,8); d.addLayer('Saved');"
                f"if(!d.saveAs({json.dumps(saved.as_posix())})) throw new Error('save');"})
            assert not exported.isError, exported.model_dump()
            assert history("recentFiles") == [saved.as_posix(), source.as_posix(), copy.as_posix()]
            failed = await a.call_tool("execute_script", {"code":
                f"if(app.activeDocument.saveAs({json.dumps((root / 'missing' / 'bad.psd').as_posix())})) "
                "throw new Error('unexpected save');"})
            assert not failed.isError, failed.model_dump()
            assert history("recentFiles") == [saved.as_posix(), source.as_posix(), copy.as_posix()]
            concurrent = [root / "concurrent-a.psd", root / "concurrent-b.psd"]
            results = await asyncio.gather(*(
                client.call_tool("execute_script", {"code":
                    "for(var i=0;i<8;++i) {"
                    f"if(!app.activeDocument.saveAs({json.dumps(path.as_posix())})) "
                    "throw new Error('concurrent save');}"})
                for client, path in zip((a, b), concurrent)))
            assert all(not result.isError for result in results)
            final_history = history("recentFiles")
            assert len(final_history) == 5
            assert set(final_history[:2]) == {path.as_posix() for path in concurrent}
            assert final_history[2:] == [saved.as_posix(), source.as_posix(), copy.as_posix()]
    # The persistent history survives disconnect; temporary view settings did not overwrite it.
    assert history("recentFiles") == final_history
    data = configparser.ConfigParser(interpolation=None)
    data.read(ini, encoding="utf-8")
    assert data.getboolean("view", "vectorPreview")
    assert data.get("window", "recentHistorySentinel") == "keep"

    # Remember recent files and folders off (GitHub issue 877) is stored with the history, so a
    # connector with its own window preferences and a headless run record nothing either, and
    # the first of them deletes the lists an older Patchy left.
    text = ini.read_text(encoding="utf-8")
    assert "[General]\n" in text
    ini.write_text(text.replace("[General]\n", "[General]\nrememberRecentFiles=false\n", 1), encoding="utf-8")
    async with stdio_client(params) as (read, write), ClientSession(read, write) as client:
        await client.initialize()
        opened = await client.call_tool("execute_script", {"code":
            f"app.open({json.dumps(source.as_posix())});"
            f"if(!app.activeDocument.saveAs({json.dumps(saved.as_posix())})) throw new Error('save');"})
        assert not opened.isError, opened.model_dump()
        assert history("recentFiles") == [] and history("recentFolders") == []
    run = subprocess.run([str(app_exe), "--headless", "--run-script", str(script)],
                         env=env, cwd=root, capture_output=True, timeout=60)
    assert run.returncode == 0, run.stderr.decode(errors="replace")
    data = configparser.ConfigParser(interpolation=None)
    data.read(ini, encoding="utf-8")
    assert not data.getboolean("General", "rememberRecentFiles")
    assert not data.has_option("General", "recentFiles") and not data.has_option("General", "recentFolders")
    assert data.get("window", "recentHistorySentinel") == "keep"
    print("[PASS] Shared recent history: headless save/copy, MCP open/save, concurrent writes, failure, isolation, "
          "turned off")


if __name__ == "__main__":
    # absolute(), not resolve(): a patchy-mcp symlink to the AppImage must keep its name, which
    # is how AppRun knows to start the connector (docs/appimage.md).
    executable = Path(sys.argv[1]).absolute()
    OUT.mkdir(parents=True, exist_ok=True)
    SESSION_TEMP.mkdir(parents=True, exist_ok=True)
    headless_without_desktop_bus(executable)
    if "--attachment-recovery-only" in sys.argv[2:]:
        asyncio.run(attached_recovery(executable))
        sys.exit(0)
    asyncio.run(shared_recent_history(executable))
    if "--recent-history-only" not in sys.argv[2:]:
        prompt_exit_after_close(executable)
        asyncio.run(sdk_workflow(executable))
        asyncio.run(visible_options(executable))
        protocol_edges(executable)
        asyncio.run(attached_workspace(executable))
        asyncio.run(attached_recovery(executable))
