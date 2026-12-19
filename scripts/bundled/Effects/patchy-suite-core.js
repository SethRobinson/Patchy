// @name Patchy Suite Core
// @description Eight photo tools in one window: LUT, Sky Recovery, Shadows &
// @description Highlights, Punchy Tone, Strong Clarity, Subject Boost, Hair Detail and
// @description Whiten Teeth. Pick a tool on the left, set it on the right with a live
// @description preview, then switch to another; each tool works on the result of the
// @description ones above it. OK keeps the result as one History step, Cancel or
// @description closing the window leaves the photo as it was.
// @author Mike Bertrand
// @window
//
// Copyright (c) 2026 Mike Bertrand. MIT License (Patchy's LICENSE file).
//
// Patchy Suite Core is the part of Mike Bertrand's Patchy Suite that ships with Patchy,
// under Patchy's MIT license with his agreement. It is a hand-maintained copy: Mike's
// suite is generated from separate source files, which Patchy does not have, so edit
// this file directly. Differences from Mike's suite: Remove Haze and Portrait Retouch
// are not included; Sky Recovery works on the sky you click instead of finding it;
// Shadows & Highlights measures local brightness with a plain blur and lifts dark
// pixels only (no grey blotches in a sky after Sky Recovery); Hair Detail
// compares each pixel with the clicked color in a straight line; Whiten Teeth takes a
// click only (no dragged box) and measures against the clicked tooth color. The window
// closes cleanly with its X (onClose) and Cancel leaves no History step
// (app.discardChanges). An unattended --run-script run applies nothing and ends at once.
// Comments that name another .js file (sky-recovery.js, all-hard.js...) mean Mike's
// standalone version of that tool, which is not part of Patchy.

// ===========================================================================
// How the suite works (read this before adding a tool)
//
// Each tool registers itself in SUITE_TOOLS:
//
//   SUITE_TOOLS.push({ id: "punchy", name: "Punchy Tone", make: function (ctx) {
//     return {
//       version: 0,          // bump whenever this tool's result on the canvas changes
//       prepare(input),      // new input (see below): JS analysis only, no document edits
//       step(),              // at most ONE document edit step; returns 0 (nothing done),
//                            // 1 (edited) or 2 (edited, and the next step must be mine too:
//                            // e.g. between setting the selection aside and restoring it)
//       pending(),           // true while edit steps are still queued
//       dragging(),          // true while one of its sliders is held
//       draw(g),             // preview + controls in the panel (ctx.L has the layout)
//       mouseDown(x, y), mouseMove(x, y), mouseUp(), key(name) -> true if handled
//       wheel(x, y, dy),     // optional: mouse wheel (dy > 0 = rolled away from you)
//       resize(proxy),       // the window was resized: ctx.pw, ctx.ph, ctx.scale,
//                            // ctx.selProxy and every ctx.L field already hold the new
//                            // layout, proxy is the tool's last input at the new preview
//                            // size. Re-allocate preview-size buffers, recompute cached
//                            // control rects from L, mark the preview dirty. JS only: no
//                            // document edits, and the result on the canvas must not
//                            // change (no version bump).
//       layers(),            // its visible result layers, bottom to top
//       summary(),           // a few words for the list on the left
//       isNoop(),            // true when it would change nothing (removed on OK)
//       setPreview(on),      // Preview checkbox: show or hide its effect (window + layer;
//                            // syncing the layer is a step, and counts as pending)
//       finish(keep)         // end of run: final names, or remove everything it made;
//                            // returns the kept layer(s) (one, an array, or null)
//     };
//   }});
//
// input = { img: doc-size image data at 0,0 (the composite of the photo layer and the
// result layers of the tools above this one in the list), full: its bytes,
// proxy: the same at preview size (ctx.pw x ctx.ph) }.
//
// The shell (at the end of this file) owns the window, the tool list, OK/Cancel and
// the edit queue: one document edit per frame and a quiet frame after it (Mike's
// "crash rule #1", kept from the original). Tool layers sit right above the photo layer in list order; a tool
// makes its first layer with ctx.newLayer(this, name). When a tool higher in the list
// changes, the tools below it are rebuilt from the new composite before OK finishes
// (and when you open them again).
// ===========================================================================

var SUITE_TOOLS = [];
// The window is resizable: the preview grows with it. Its size is saved in
// SUITE_SETTINGS when a resize settles and used the next time the suite opens; Patchy
// itself remembers where the window was (rememberPosition).
var SUITE_SETTINGS = patchy.scripts.userFolder + "/patchy-suite-core-settings.json";

function suiteLoadSettings() {
  var s = { w: 0, h: 0 };
  try {
    if (patchy.io.fileExists(SUITE_SETTINGS)) {
      var r = JSON.parse(patchy.io.readTextFile(SUITE_SETTINGS));
      if (r && r.w >= 64 && r.h >= 64) { s.w = r.w | 0; s.h = r.h | 0; }
    }
  } catch (e) { /* unreadable: defaults */ }
  return s;
}

function suiteSaveSettings(s) {
  try { patchy.io.writeTextFile(SUITE_SETTINGS, JSON.stringify(s)); } catch (e) { /* not saved */ }
}

// ===========================================================================
// Shared helpers
// ===========================================================================

function clamp01(v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }

// Box-average an RGBA buffer down to pw x ph (samples at most ~4x4 per cell).
function downsample(d, W, H, pw, ph) {
  var out = new Uint8ClampedArray(pw * ph * 4);
  for (var py = 0; py < ph; py++) {
    var y0 = Math.floor(py * H / ph), y1 = Math.max(y0 + 1, Math.floor((py + 1) * H / ph));
    var sy = Math.max(1, Math.floor((y1 - y0) / 4));
    for (var px = 0; px < pw; px++) {
      var x0 = Math.floor(px * W / pw), x1 = Math.max(x0 + 1, Math.floor((px + 1) * W / pw));
      var sx = Math.max(1, Math.floor((x1 - x0) / 4));
      var r = 0, g = 0, b = 0, a = 0, n = 0;
      for (var y = y0; y < y1; y += sy) {
        for (var x = x0; x < x1; x += sx) {
          var i = (y * W + x) * 4;
          r += d[i]; g += d[i + 1]; b += d[i + 2]; a += d[i + 3]; n++;
        }
      }
      var o = (py * pw + px) * 4;
      out[o] = r / n; out[o + 1] = g / n; out[o + 2] = b / n; out[o + 3] = a / n;
    }
  }
  return out;
}

// Nearest-sample a one-byte-per-pixel mask down to pw x ph.
function downsampleMask(m, W, H, pw, ph) {
  var out = new Uint8Array(pw * ph);
  for (var py = 0; py < ph; py++) {
    var y = Math.min(H - 1, Math.floor((py + 0.5) * H / ph));
    for (var px = 0; px < pw; px++) {
      var x = Math.min(W - 1, Math.floor((px + 0.5) * W / pw));
      out[py * pw + px] = m[y * W + x];
    }
  }
  return out;
}

// The document's selection as a W x H mask over the whole canvas, or null.
function selectionMaskForDoc(doc) {
  if (!doc.selection.exists) { return null; }
  var W = doc.width, H = doc.height;
  var block = doc.selection.getMask({ x: 0, y: 0, width: W, height: H });
  if (!block) { return null; }
  var bd = new Uint8Array(block.data);
  var out = new Uint8Array(W * H);
  for (var by = 0; by < block.height; by++) {
    var ly = block.y + by;
    if (ly < 0 || ly >= H) { continue; }
    out.set(bd.subarray(by * block.width, (by + 1) * block.width), ly * W + block.x);
  }
  return out;
}

// Separable box blur of a Float32 image, in place (running sums; the cost does not
// grow with the radius). Edge windows are averaged over the pixels inside. Both
// passes walk memory in order (the vertical one keeps a running sum per column),
// and counts are precomputed reciprocals: about 2-3x faster than per-pixel
// division with Math.min/max (Dec 8, for Shadows & Highlights' brightness maps).
function boxBlur(m, w, h, r) {
  if (r < 1) { return; }
  var tmp = new Float32Array(w * h), x, y, o, acc;
  var invW = new Float32Array(w), invH = new Float32Array(h);
  for (x = 0; x < w; x++) { invW[x] = 1 / (Math.min(w - 1, x + r) - Math.max(0, x - r) + 1); }
  for (y = 0; y < h; y++) { invH[y] = 1 / (Math.min(h - 1, y + r) - Math.max(0, y - r) + 1); }
  var addEnd = w - r - 1;   // x < addEnd: the pixel entering the window exists
  for (y = 0; y < h; y++) {
    o = y * w; acc = 0;
    for (x = 0; x <= Math.min(w - 1, r); x++) { acc += m[o + x]; }
    for (x = 0; x < w; x++) {
      tmp[o + x] = acc * invW[x];
      if (x < addEnd) { acc += m[o + x + r + 1]; }
      if (x >= r) { acc -= m[o + x - r]; }
    }
  }
  var col = new Float32Array(w);   // running vertical sums
  for (y = 0; y <= Math.min(h - 1, r); y++) {
    o = y * w;
    for (x = 0; x < w; x++) { col[x] += tmp[o + x]; }
  }
  for (y = 0; y < h; y++) {
    o = y * w;
    var iv = invH[y], add = y + r + 1 < h ? (y + r + 1) * w : -1, sub = y - r >= 0 ? (y - r) * w : -1;
    for (x = 0; x < w; x++) { m[o + x] = col[x] * iv; }
    if (add >= 0) { for (x = 0; x < w; x++) { col[x] += tmp[add + x]; } }
    if (sub >= 0) { for (x = 0; x < w; x++) { col[x] -= tmp[sub + x]; } }
  }
}


// ===========================================================================
// Click-to-protect (Object Selection), shared by the tools.
// prot.click(px, py) queues a click on the preview; the tool's step() calls
// prot.run() a frame later (so "Finding..." shows), which releases the object
// there or finds one with Object Selection in a small throwaway document (never
// the user's: crash rule #1), then asks the shell for two quiet frames. The tool
// then pushes its layer mask with prot.cutInto(mask).
// opts (optional): { soft: true } blurs the outline by one pixel at the picker's
// size before scaling it up; { toEdges: true } carries an area that stops a few
// pixels short of the photo's edge out to the edge (Object Selection tends to leave a
// thin unpicked strip there, which shows along the top of a picked sky); words: { added, removed, cleared, finding, count }
// replace the protect wording (Subject Boost picks subjects with the same machinery).
// ===========================================================================

// Object Selection runs in a helper document (crash rule #1), created on the first
// pick and kept open in the background until the script ends. Opening and closing it
// on every click made Patchy's window jump (down and left) and back (user, Dec 8);
// objectSelect works on a document that isn't the active one (probe, Dec 8).
var PICKER = null;   // { doc, img, w, h }
function pickerDocFor(image, name, userDoc) {
  if (PICKER && (PICKER.w !== image.width || PICKER.h !== image.height)) { closePickerDoc(userDoc); }
  if (!PICKER) {
    var d = app.newDocument(image.width, image.height, { name: name });
    PICKER = { doc: d, img: null, w: image.width, h: image.height };
    userDoc.activate();
  }
  if (PICKER.img !== image) { PICKER.doc.layers[0].setPixels(image); PICKER.img = image; }
  return PICKER.doc;
}
function closePickerDoc(userDoc) {
  if (!PICKER) { return; }
  var d = PICKER.doc;
  PICKER = null;
  try { d.close(); } catch (e) {}
  if (userDoc) { try { userDoc.activate(); } catch (e2) {} }
}

function makeProtection(ctx, pickerName, opts) {
  opts = opts || {};
  var words = opts.words || {};
  var WORD = {
    added: words.added || "Protected. Click it again to release.",
    removed: words.removed || "Released.",
    cleared: words.cleared || "Protection cleared.",
    finding: words.finding || "Finding the object...",
    count: words.count || function (n) { return n + " protected"; }
  };
  var W = ctx.W, H = ctx.H, pw = ctx.pw, ph = ctx.ph;
  var full = null, pickImg = null, pickScale = 1, pickW = 0, pickH = 0;
  var p = {
    objs: [],                         // {x, y, w, h, data}: blocks in doc coordinates
    proxy: new Uint8Array(pw * ph),   // their union at preview size
    msg: "",
    pending: null,
    busy: 0
  };

  p.setSource = function (bytes) { full = bytes; pickImg = null; };

  function pickObject(docX, docY) {
    if (!pickImg) {   // nearest-sampled copy, at most 2048 px on the long side
      pickScale = Math.max(1, Math.max(W, H) / 2048);
      pickW = Math.max(1, Math.round(W / pickScale)); pickH = Math.max(1, Math.round(H / pickScale));
      var pb = new Uint8Array(pickW * pickH * 4), xs = new Int32Array(pickW);
      for (var x = 0; x < pickW; x++) { xs[x] = Math.min(W - 1, Math.floor((x + 0.5) * W / pickW)) * 4; }
      for (var y = 0; y < pickH; y++) {
        var row = Math.min(H - 1, Math.floor((y + 0.5) * H / pickH)) * W * 4, o = y * pickW * 4;
        for (x = 0; x < pickW; x++, o += 4) {
          var q = row + xs[x];
          pb[o] = full[q]; pb[o + 1] = full[q + 1]; pb[o + 2] = full[q + 2]; pb[o + 3] = 255;
        }
      }
      pickImg = { x: 0, y: 0, width: pickW, height: pickH, data: pb.buffer };
    }
    var tmp = pickerDocFor(pickImg, pickerName, ctx.doc);   // kept open in the background
    tmp.selection.objectSelect({ point: { x: docX / pickScale, y: docY / pickScale } });
    var blk = tmp.selection.exists ? tmp.selection.getMask() : null;
    if (!blk) { return null; }
    if (opts.toEdges) { blk = fillToEdges(blk, pickW, pickH, Math.max(2, Math.round(Math.min(pickW, pickH) * 0.01))); }
    if (opts.soft) { blk = softenBlock(blk); if (!blk) { return null; } }
    var bw = blk.width, bd = new Uint8Array(blk.data);
    var fx0 = Math.max(0, Math.floor(blk.x * pickScale)), fy0 = Math.max(0, Math.floor(blk.y * pickScale));
    var fw = Math.min(W - fx0, Math.ceil((blk.x + bw) * pickScale) - fx0);
    var fh = Math.min(H - fy0, Math.ceil((blk.y + blk.height) * pickScale) - fy0);
    if (fw <= 0 || fh <= 0) { return null; }
    var out = new Uint8Array(fw * fh), cols = new Int32Array(fw), lastRow = -1;
    for (var c = 0; c < fw; c++) {
      cols[c] = Math.max(0, Math.min(bw - 1, Math.floor((fx0 + c + 0.5) / pickScale) - blk.x));
    }
    for (var r = 0; r < fh; r++) {
      var sr = Math.max(0, Math.min(blk.height - 1, Math.floor((fy0 + r + 0.5) / pickScale) - blk.y)), ro = r * fw;
      if (sr === lastRow) { out.copyWithin(ro, ro - fw, ro); continue; }   // same source row
      lastRow = sr;
      var br = sr * bw;
      for (c = 0; c < fw; c++) { out[ro + c] = bd[br + cols[c]]; }
    }
    return { x: fx0, y: fy0, w: fw, h: fh, data: out };
  }

  // The block grown to every image edge it comes within m pixels of; along that edge
  // each column (or row) repeats its first picked value (128 or more) out to the edge.
  function fillToEdges(blk, w, h, m) {
    var x0 = blk.x <= m ? 0 : blk.x, y0 = blk.y <= m ? 0 : blk.y;
    var x1 = blk.x + blk.width >= w - m ? w : blk.x + blk.width;
    var y1 = blk.y + blk.height >= h - m ? h : blk.y + blk.height;
    var nw = x1 - x0, nh = y1 - y0, src = new Uint8Array(blk.data), out = new Uint8Array(nw * nh), r, c, k, v;
    for (r = 0; r < blk.height; r++) {
      out.set(src.subarray(r * blk.width, (r + 1) * blk.width), (blk.y - y0 + r) * nw + (blk.x - x0));
    }
    function at(cc, rr) { return out[rr * nw + cc]; }
    if (y0 === 0) {        // top edge: per column
      for (c = 0; c < nw; c++) {
        for (r = 0; r <= m && r < nh; r++) { v = at(c, r); if (v >= 128) { for (k = 0; k < r; k++) { out[k * nw + c] = v; } break; } }
      }
    }
    if (y1 === h) {        // bottom edge
      for (c = 0; c < nw; c++) {
        for (r = nh - 1; r >= nh - 1 - m && r >= 0; r--) { v = at(c, r); if (v >= 128) { for (k = nh - 1; k > r; k--) { out[k * nw + c] = v; } break; } }
      }
    }
    if (x0 === 0) {        // left edge: per row
      for (r = 0; r < nh; r++) {
        for (c = 0; c <= m && c < nw; c++) { v = at(c, r); if (v >= 128) { for (k = 0; k < c; k++) { out[r * nw + k] = v; } break; } }
      }
    }
    if (x1 === w) {        // right edge
      for (r = 0; r < nh; r++) {
        for (c = nw - 1; c >= nw - 1 - m && c >= 0; c--) { v = at(c, r); if (v >= 128) { for (k = nw - 1; k > c; k--) { out[r * nw + k] = v; } break; } }
      }
    }
    return { x: x0, y: y0, width: nw, height: nh, data: out.buffer };
  }

  // The picker's mask block padded by 2 px and box-blurred once (radius 1), or
  // null when it is empty.
  function softenBlock(blk) {
    var pad = 2, sw = blk.width + pad * 2, sh = blk.height + pad * 2;
    var soft = new Float32Array(sw * sh), raw = new Uint8Array(blk.data), any = false;
    for (var r = 0; r < blk.height; r++) {
      for (var c = 0; c < blk.width; c++) {
        var v = raw[r * blk.width + c];
        soft[(r + pad) * sw + c + pad] = v;
        if (v) { any = true; }
      }
    }
    if (!any) { return null; }
    boxBlur(soft, sw, sh, 1);
    var out = new Uint8Array(sw * sh);
    for (var i = 0; i < out.length; i++) { out[i] = soft[i] + 0.5; }
    return { x: blk.x - pad, y: blk.y - pad, width: sw, height: sh, data: out.buffer };
  }

  function rebuildProxy() {
    p.proxy.fill(0);
    for (var k = 0; k < p.objs.length; k++) {
      var o = p.objs[k];
      for (var py = 0; py < ph; py++) {
        var dy = Math.floor((py + 0.5) * H / ph) - o.y;
        if (dy < 0 || dy >= o.h) { continue; }
        for (var px = 0; px < pw; px++) {
          var dx = Math.floor((px + 0.5) * W / pw) - o.x;
          if (dx < 0 || dx >= o.w) { continue; }
          var v = o.data[dy * o.w + dx];
          if (v > p.proxy[py * pw + px]) { p.proxy[py * pw + px] = v; }
        }
      }
    }
  }

  // New preview size (ctx.pw/ph already changed): p.proxy is a new array.
  p.resize = function () {
    var opw = pw, oph = ph;
    pw = ctx.pw; ph = ctx.ph;
    p.proxy = new Uint8Array(pw * ph);
    rebuildProxy();
    if (p.pending) {
      p.pending.px = Math.min(pw - 1, Math.floor(p.pending.px * pw / opw));
      p.pending.py = Math.min(ph - 1, Math.floor(p.pending.py * ph / oph));
    }
  };

  p.click = function (px, py) {
    if (!p.pending) { p.pending = { px: px, py: py }; p.busy = 0; }
  };

  // True when it is time to run the queued click (one frame after it).
  p.due = function () { return !!p.pending && p.busy++ >= 1; };

  p.run = function () {
    var px = p.pending.px, py = p.pending.py;
    p.pending = null;
    var docX = (px + 0.5) * W / pw, docY = (py + 0.5) * H / ph;
    p.msg = "";
    if (p.proxy[py * pw + px] > 127) {
      for (var k = p.objs.length - 1; k >= 0; k--) {
        var o = p.objs[k], ox = Math.floor(docX) - o.x, oy = Math.floor(docY) - o.y;
        if (ox >= 0 && oy >= 0 && ox < o.w && oy < o.h && o.data[oy * o.w + ox] > 127) {
          p.objs.splice(k, 1);
          p.msg = WORD.removed;
          break;
        }
      }
    } else {
      var obj = null;
      try { obj = pickObject(docX, docY); } catch (e) { p.msg = "Object Selection failed: " + e; }
      ctx.quiet(2);   // a document switch: let Patchy redraw before the next edit
      if (obj) { p.objs.push(obj); p.msg = WORD.added; }
      else if (!p.msg) { p.msg = "Nothing found there."; }
    }
    rebuildProxy();
  };

  p.clear = function () {
    if (!p.objs.length) { return false; }
    p.objs = [];
    p.msg = WORD.cleared;
    rebuildProxy();
    return true;
  };

  // Cut the protected objects out of a W x H mask, in place.
  p.cutInto = function (mask) {
    for (var k = 0; k < p.objs.length; k++) {
      var o = p.objs[k];
      for (var by = 0; by < o.h; by++) {
        var ly = o.y + by;
        if (ly < 0 || ly >= H) { continue; }
        for (var bx = 0; bx < o.w; bx++) {
          var v = o.data[by * o.w + bx];
          if (!v) { continue; }
          var lx = o.x + bx;
          if (lx < 0 || lx >= W) { continue; }
          var q = ly * W + lx;
          mask[q] = mask[q] * (255 - v) / 255;
        }
      }
    }
  };

  // Tint protected pixels green in an RGBA preview buffer.
  p.tint = function (out) {
    for (var i = 0; i < pw * ph; i++) {
      if (!p.proxy[i]) { continue; }
      var z = i * 4, t = p.proxy[i] / 255 * 0.4;
      out[z] = out[z] * (1 - t) + 60 * t;
      out[z + 1] = out[z + 1] * (1 - t) + 220 * t;
      out[z + 2] = out[z + 2] * (1 - t) + 90 * t;
    }
  };

  p.note = function (fallback) {
    if (p.pending) { return WORD.finding; }
    if (p.msg) { return p.msg + (p.objs.length ? "  (" + WORD.count(p.objs.length) + ")" : ""); }
    return fallback;
  };

  return p;
}

// ===========================================================================
// Drawing kit for tool panels (layout in ctx.L)
// ===========================================================================

// --- Slider rows (begin) ---------------------------------------------------------
// User, Dec 8: the value sits in an editable box above the slider (a number at
// the track's right end read as its maximum). A row at y: label at the left and
// the value box centered over the track (user, Dec 8) on the line y-10..y+8, the
// track from x0 to x1 at y+14. Click the box and type a number: it applies as you
// type (user, Dec 8; the caller's setter clamps it); Return, Enter, Tab or a click
// elsewhere ends the edit, Escape puts back the value from before it, Up/Down step
// by 1. While a box is being edited, every key goes to it (no shortcuts).
// Keys typed without Ctrl, Alt or Command reach a script window and never run a
// Patchy hotkey, so Delete and Backspace edit the box and never touch the photo.
var SLD = { on: false, id: null, text: "", fresh: false, apply: null, orig: 0, down: {} };
var SLD_BOX_W = 46;
function sldBox(y, x0, x1) { return { x: Math.round((x0 + x1 - SLD_BOX_W) / 2), y: y - 10, w: SLD_BOX_W, h: 18 }; }
function sldTrack(x0, x1) { return { x: x0 + 7, w: Math.max(10, x1 - x0 - 14) }; }
function sldHit(x, y, rowY, x0, x1) { return x >= x0 && x < x1 && y >= rowY + 5 && y < rowY + 27; }
function sldBoxHit(x, y, rowY, x0, x1) {
  var b = sldBox(rowY, x0, x1);
  return x >= b.x - 2 && x < b.x + b.w + 2 && y >= b.y - 2 && y < b.y + b.h + 2;
}
function sldValueAt(x, x0, x1, min, max) {
  var t = sldTrack(x0, x1), u = (x - t.x) / t.w;
  return min + (u < 0 ? 0 : (u > 1 ? 1 : u)) * (max - min);
}
// apply(v) sets the value (clamped) and returns the value it set.
function sldStart(id, value, apply) {
  if (SLD.on) { SLD.on = false; sldLive(); }   // the previous box: its value stays, the lock too
  SLD.on = true; SLD.id = id; SLD.text = String(value); SLD.fresh = true; SLD.apply = apply; SLD.orig = value;
}
function sldEditing(id) { return SLD.on && (id === undefined || SLD.id === id); }
function sldCommit() {
  if (!SLD.on) { return; }
  SLD.on = false;
  var v = parseInt(SLD.text, 10);
  if (!isNaN(v)) { SLD.apply(v); }
}
function sldCancel() { if (SLD.on) { SLD.on = false; SLD.apply(SLD.orig); } }
function sldLive() {   // apply what has been typed so far (nothing for "" or "-")
  var v = parseInt(SLD.text, 10);
  if (!isNaN(v)) { SLD.apply(v); }
}
function sldKey(k) {
  if (!SLD.on) { return false; }
  SLD.down[k] = true;
  if (k.length === 1 && k >= "0" && k <= "9") {
    SLD.text = ((SLD.fresh ? "" : SLD.text) + k).slice(0, 5); SLD.fresh = false; sldLive();
  } else if (k === "-" || k === "Minus") {
    var t = SLD.fresh ? "" : SLD.text;
    SLD.text = t.charAt(0) === "-" ? t.slice(1) : "-" + t; SLD.fresh = false; sldLive();
  } else if (k === "Backspace" || k === "Delete") {
    SLD.text = SLD.fresh ? "" : SLD.text.slice(0, -1); SLD.fresh = false; sldLive();
  } else if (k === "Up" || k === "Down") {
    var v = parseInt(SLD.text, 10);
    if (isNaN(v)) { v = 0; }
    SLD.text = String(SLD.apply(v + (k === "Up" ? 1 : -1))); SLD.fresh = true;
  } else if (k === "Return" || k === "Enter" || k === "Tab" || k === "Backtab") {
    sldCommit();
  } else if (k === "Escape") {
    sldCancel();
  }
  return true;
}
// A release whose press never came is handled as the key (older Patchy versions sent
// Delete/Backspace presses to their own shortcut; harmless now).
function sldKeyUp(k) {
  var seen = SLD.down[k];
  SLD.down[k] = false;
  if (seen || !SLD.on || (k !== "Backspace" && k !== "Delete")) { return; }
  sldKey(k);
  SLD.down[k] = false;
}
// opt: { tick: a value to mark (the default look), fromZero: fill from 0 (signed
// sliders), disabled, color (label and value), suffix (after the value), text
// (shown instead of the value) }.
function sldDraw(g, id, label, y, x0, x1, value, min, max, opt) {
  opt = opt || {};
  var dim = !!opt.disabled, col = opt.color || (dim ? "#6b7480" : "#e0e4e8");
  g.text(x0, y + 4, label, col, 10);
  var b = sldBox(y, x0, x1), ed = SLD.on && SLD.id === id;
  g.fillRect(b.x, b.y, b.w, b.h, "#1b1f24");
  g.strokeRect(b.x, b.y, b.w, b.h, ed ? "#4a90e2" : "#3d444d", 1);
  var s = ed ? SLD.text : opt.text !== undefined ? opt.text : String(value) + (opt.suffix || ""), tw = s.length * 6.2;
  var tx = b.x + (b.w - tw) / 2;
  if (ed && SLD.fresh && s.length) { g.fillRect(tx - 2, b.y + 3, tw + 4, b.h - 6, "#2f5a8a"); }
  g.text(tx, b.y + 13, s, col, 10);
  if (ed && !SLD.fresh) { g.fillRect(tx + tw + 2, b.y + 3, 1, b.h - 6, "#e0e4e8"); }
  var tr = sldTrack(x0, x1), ty = y + 14, span = (max - min) || 1;
  var u = (value - min) / span, t = u < 0 ? 0 : (u > 1 ? 1 : u);
  var t0 = opt.fromZero ? Math.max(0, Math.min(1, -min / span)) : 0;
  g.fillRect(tr.x, ty, tr.w, 4, "#454c55");
  if (!dim) { g.fillRect(tr.x + tr.w * Math.min(t, t0), ty, tr.w * Math.abs(t - t0), 4, "#4a90e2"); }
  if (opt.tick !== undefined) {
    var tk = Math.max(0, Math.min(1, (opt.tick - min) / span));
    g.fillRect(tr.x + tr.w * tk - 1, ty - 4, 2, 12, "#6b7480");
  }
  g.circle(tr.x + tr.w * t, ty + 2, 6, dim ? "#5a5f66" : "#f2f4f6", true);
}
// --- Slider rows (end) ---------------------------------------------------------------

var UI = {
  inside: function (x, y, r) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; },
  // Slider rows (see sldDraw): row i of the panel spans L.sx0..L.x1; opt as in
  // sldDraw plus min/max (default 0..100). Ids are "r" + row, unique within a tool.
  sliderHit: function (L, row, x, y) { return sldHit(x, y, L.rowY + row * L.ROW, L.sx0, L.x1); },
  sliderValue: function (L, x, min, max) {
    return Math.round(sldValueAt(x, L.sx0, L.x1, min === undefined ? 0 : min, max === undefined ? 100 : max));
  },
  boxHit: function (L, row, x, y) { return sldBoxHit(x, y, L.rowY + row * L.ROW, L.sx0, L.x1); },
  editSlider: function (row, value, apply) { sldStart("r" + row, value, apply); },
  drawSlider: function (g, L, row, label, value, opt) {
    opt = opt || {};
    sldDraw(g, "r" + row, label, L.rowY + row * L.ROW, L.sx0, L.x1, value,
            opt.min === undefined ? 0 : opt.min, opt.max === undefined ? 100 : opt.max, opt);
  },
  checkRect: function (L, row, x) { return { x: x, y: L.rowY + row * L.ROW + 5, w: 130, h: 18 }; },
  drawCheck: function (g, r, label, on) {
    g.strokeRect(r.x, r.y + 2, 14, 14, "#9aa4ae", 1);
    if (on) { g.fillRect(r.x + 3, r.y + 5, 8, 8, "#4a90e2"); }
    g.text(r.x + 20, r.y + 14, label, "#e0e4e8", 10);
  },
  drawButton: function (g, b, primary, hover) {
    var bg = primary ? (hover ? "#3d8bf0" : "#2f74d0") : (hover ? "#4a525c" : "#3a4048");
    g.fillRect(b.x, b.y, b.w, b.h, bg);
    g.strokeRect(b.x, b.y, b.w, b.h, primary ? "#6aa8ff" : "#5a636e", 1);
    g.text(b.x + b.w / 2 - b.label.length * 3.6, b.y + 19, b.label, "#ffffff", 10);
  },
  // The preview image with its frame; alpha shown over gray.
  drawPreview: function (g, L, img) {
    g.drawImage(img, L.previewX, L.previewY);
    g.strokeRect(L.previewX - 1, L.previewY - 1, L.pw + 2, L.ph + 2, "#40464f", 1);
  },
  previewHit: function (L, x, y) {
    if (!UI.inside(x, y, { x: L.previewX, y: L.previewY, w: L.pw, h: L.ph })) { return null; }
    return { px: Math.min(L.pw - 1, Math.floor(x - L.previewX)), py: Math.min(L.ph - 1, Math.floor(y - L.previewY)) };
  },
  note: function (g, L, text, warn) {
    g.text(L.x0 + L.PAD, L.rowY - 16, text, warn ? "#f0b060" : "#9aa4ae", 9);
  }
};

// ===========================================================================
// Tool: LUT
// Browse the .cube files in LUT_DIRS and apply one to the tool's input: window
// preview through a 64^3 quick table, on-image preview on two double-buffered
// layers (quick render stretched natively, then the exact full-size tetrahedral
// render, cached per color). Strength = layer opacity. A selection limits it
// through a layer mask. Kept on OK as "LUT: <name>".
// ===========================================================================

SUITE_TOOLS.push({ id: "lut", name: "LUT", make: function (ctx) {
  var OPTIONS = {
    canvasMax: 2560,   // longest side of the quick on-image preview (scaled up natively)
    refineDelay: 800,  // ms on one LUT before the on-image preview is redone at full size
    stepBudget: 300,   // ms of full-size render per step (pure JS, in sub-chunks)
    strength: 100      // default Strength (the layer's opacity), 0..100
  };
  // Folders searched for .cube files (in this order; a name found twice is listed once):
  // "luts" in Patchy's user scripts folder. Patchy's own built-in looks
  // (app.listBuiltinLuts) are listed after them.
  var LUT_DIRS = [patchy.scripts.userFolder + "/luts"];

  var doc = ctx.doc, W = ctx.W, H = ctx.H, pw = ctx.pw, ph = ctx.ph, L = ctx.L;

  // --- LUT files and math (see lut-browser.js for the measurements) -----------

  function findLuts() {
    var seen = {}, out = [];
    for (var d = 0; d < LUT_DIRS.length; d++) {
      var names;
      try { names = patchy.io.listFiles(LUT_DIRS[d], "*.cube"); } catch (e) { continue; }
      for (var i = 0; i < names.length; i++) {
        var key = names[i].toLowerCase();
        if (seen[key]) { continue; }
        seen[key] = true;
        out.push({ path: LUT_DIRS[d] + "/" + names[i],
                   label: names[i].replace(/\.cube$/i, "").replace(/\s+/g, " ").trim(),
                   tables: null, quick: null, preview: null, error: null });
      }
    }
    out.sort(function (a, b) { return a.label.toLowerCase() < b.label.toLowerCase() ? -1 : 1; });
    var builtin = [];
    try { builtin = app.listBuiltinLuts ? app.listBuiltinLuts() : []; } catch (e2) { builtin = []; }
    for (var b = 0; b < builtin.length; b++) {
      out.push({ path: builtin[b].path, label: builtin[b].name,
                 tables: null, quick: null, preview: null, error: null });
    }
    return out;
  }

  // Parse a .cube (3D only). Values are stored scaled to 0..255.
  function parseCube(text) {
    var lines = text.split(/\r?\n/), N = 0, min = [0, 0, 0], max = [1, 1, 1], vals = null, k = 0;
    for (var i = 0; i < lines.length; i++) {
      var s = lines[i].trim();
      if (!s || s.charAt(0) === "#") { continue; }
      var c = s.charCodeAt(0);
      if ((c >= 48 && c <= 57) || c === 45 || c === 46 || c === 43) {
        if (!vals) { throw new Error("data before LUT_3D_SIZE"); }
        var p = s.split(/\s+/);
        if (k + 3 > vals.length) { throw new Error("more data than LUT_3D_SIZE allows"); }
        vals[k++] = +p[0]; vals[k++] = +p[1]; vals[k++] = +p[2];
        continue;
      }
      var q = s.split(/\s+/);
      if (q[0] === "LUT_3D_SIZE") { N = parseInt(q[1], 10); vals = new Float32Array(N * N * N * 3); }
      else if (q[0] === "LUT_1D_SIZE") { throw new Error("1D LUTs are not supported"); }
      else if (q[0] === "DOMAIN_MIN") { min = [+q[1], +q[2], +q[3]]; }
      else if (q[0] === "DOMAIN_MAX") { max = [+q[1], +q[2], +q[3]]; }
    }
    if (!N || N < 2 || k !== N * N * N * 3) { throw new Error("incomplete LUT (" + k / 3 + " entries for size " + N + ")"); }
    for (var j = 0; j < vals.length; j++) { vals[j] *= 255; }
    return { N: N, data: vals, min: min, max: max };
  }

  // Per-channel tables for 8-bit input: offset of the cell's lower corner and fraction.
  // .cube order: red changes fastest, then green, then blue.
  function lutTables(lut) {
    var N = lut.N, st = [3, 3 * N, 3 * N * N], off = [], fr = [];
    for (var ch = 0; ch < 3; ch++) {
      var o = new Int32Array(256), f = new Float32Array(256);
      var lo = lut.min[ch], hi = lut.max[ch];
      for (var v = 0; v < 256; v++) {
        var t = (v / 255 - lo) / (hi - lo);
        t = t < 0 ? 0 : (t > 1 ? 1 : t);
        var pos = t * (N - 1), i0 = Math.floor(pos);
        if (i0 > N - 2) { i0 = N - 2; }
        o[v] = i0 * st[ch]; f[v] = pos - i0;
      }
      off.push(o); fr.push(f);
    }
    return { off: off, fr: fr, dr: st[0], dg: st[1], db: st[2], L: lut.data };
  }

  // Tetrahedral interpolation of pixels [p0, p1) of srcD (RGBA bytes) into dst; alpha copied.
  function applyRange(T, srcD, dst, p0, p1) {
    var Lt = T.L, oR = T.off[0], oG = T.off[1], oB = T.off[2];
    var fR = T.fr[0], fG = T.fr[1], fB = T.fr[2], dr = T.dr, dg = T.dg, db = T.db;
    for (var p = p0; p < p1; p++) {
      var z = p * 4, r = srcD[z], g = srcD[z + 1], b = srcD[z + 2];
      var c0 = oR[r] + oG[g] + oB[b], x = fR[r], y = fG[g], w = fB[b];
      var c1, c2, w0, w1, w2, w3;
      if (x > y) {
        if (y > w) { c1 = c0 + dr; c2 = c1 + dg; w0 = 1 - x; w1 = x - y; w2 = y - w; w3 = w; }
        else if (x > w) { c1 = c0 + dr; c2 = c1 + db; w0 = 1 - x; w1 = x - w; w2 = w - y; w3 = y; }
        else { c1 = c0 + db; c2 = c1 + dr; w0 = 1 - w; w1 = w - x; w2 = x - y; w3 = y; }
      } else {
        if (w > y) { c1 = c0 + db; c2 = c1 + dg; w0 = 1 - w; w1 = w - y; w2 = y - x; w3 = x; }
        else if (w > x) { c1 = c0 + dg; c2 = c1 + db; w0 = 1 - y; w1 = y - w; w2 = w - x; w3 = x; }
        else { c1 = c0 + dg; c2 = c1 + dr; w0 = 1 - y; w1 = y - x; w2 = x - w; w3 = w; }
      }
      var c3 = c0 + dr + dg + db;
      dst[z] = w0 * Lt[c0] + w1 * Lt[c1] + w2 * Lt[c2] + w3 * Lt[c3] + 0.5;
      dst[z + 1] = w0 * Lt[c0 + 1] + w1 * Lt[c1 + 1] + w2 * Lt[c2 + 1] + w3 * Lt[c3 + 1] + 0.5;
      dst[z + 2] = w0 * Lt[c0 + 2] + w1 * Lt[c1 + 2] + w2 * Lt[c2 + 2] + w3 * Lt[c3 + 2] + 0.5;
      dst[z + 3] = srcD[z + 3];
    }
  }

  // Same result as applyRange, each distinct color computed once (cache: -1 = not yet).
  function applyRangeCached(T, cache, srcD, dst, p0, p1) {
    for (var p = p0; p < p1; p++) {
      var z = p * 4, key = (srcD[z] << 16) | (srcD[z + 1] << 8) | srcD[z + 2], v = cache[key];
      if (v < 0) {
        applyRange(T, srcD, dst, p, p + 1);
        cache[key] = (dst[z] << 16) | (dst[z + 1] << 8) | dst[z + 2];
      } else {
        dst[z] = v >> 16; dst[z + 1] = (v >> 8) & 255; dst[z + 2] = v & 255; dst[z + 3] = srcD[z + 3];
      }
    }
  }

  // Previews: the LUT's results at 6-bit input (bucket centers), packed 0xRRGGBB.
  function quickTable(T) {
    var n = 64 * 64 * 64, inp = new Uint8Array(n * 4), out = new Uint8ClampedArray(n * 4);
    for (var i = 0; i < n; i++) {
      var z = i * 4;
      inp[z] = Math.min(255, ((i >> 12) & 63) * 4 + 2);
      inp[z + 1] = Math.min(255, ((i >> 6) & 63) * 4 + 2);
      inp[z + 2] = Math.min(255, (i & 63) * 4 + 2);
    }
    applyRange(T, inp, out, 0, n);
    var q = new Int32Array(n);
    for (i = 0; i < n; i++) { q[i] = (out[i * 4] << 16) | (out[i * 4 + 1] << 8) | out[i * 4 + 2]; }
    return q;
  }
  function applyQuick(q, srcD, dst, n) {
    for (var p = 0; p < n; p++) {
      var z = p * 4, v = q[((srcD[z] >> 2) << 12) | ((srcD[z + 1] >> 2) << 6) | (srcD[z + 2] >> 2)];
      dst[z] = v >> 16; dst[z + 1] = (v >> 8) & 255; dst[z + 2] = v & 255; dst[z + 3] = srcD[z + 3];
    }
  }

  // Average 2x2 samples per cell down to mw x mh with a one-pixel border repeated
  // around it, so the block can be stretched natively with its edge just outside.
  function downsamplePadded(d, mw, mh) {
    var bw = mw + 2, out = new Uint8ClampedArray(bw * (mh + 2) * 4);
    var xa = new Int32Array(mw), xb = new Int32Array(mw);
    for (var px = 0; px < mw; px++) {
      xa[px] = Math.floor((px + 0.25) * W / mw) * 4;
      xb[px] = Math.min(W - 1, Math.floor((px + 0.75) * W / mw)) * 4;
    }
    for (var py = 0; py < mh; py++) {
      var ya = Math.floor((py + 0.25) * H / mh) * W * 4;
      var yb = Math.min(H - 1, Math.floor((py + 0.75) * H / mh)) * W * 4;
      var o = ((py + 1) * bw + 1) * 4;
      for (px = 0; px < mw; px++, o += 4) {
        var a = ya + xa[px], b = ya + xb[px], c = yb + xa[px], e = yb + xb[px];
        out[o] = (d[a] + d[b] + d[c] + d[e] + 2) >> 2;
        out[o + 1] = (d[a + 1] + d[b + 1] + d[c + 1] + d[e + 1] + 2) >> 2;
        out[o + 2] = (d[a + 2] + d[b + 2] + d[c + 2] + d[e + 2] + 2) >> 2;
        out[o + 3] = (d[a + 3] + d[b + 3] + d[c + 3] + d[e + 3] + 2) >> 2;
      }
    }
    var row = bw * 4;
    for (py = 1; py <= mh; py++) {
      out.copyWithin(py * row, py * row + 4, py * row + 8);
      out.copyWithin(py * row + row - 4, py * row + row - 8, py * row + row - 4);
    }
    out.copyWithin(0, row, row * 2);
    out.copyWithin((mh + 1) * row, mh * row, (mh + 1) * row);
    return out;
  }

  // --- State --------------------------------------------------------------------
  var luts = findLuts(), lutCount = luts.length;
  luts.unshift({ label: "None (no LUT)", none: true });   // row 0, selected at start

  // Quick on-image render: mw x mh, stretched natively; photos up to ~1.3x canvasMax
  // go straight to the full-size render.
  var mScale = Math.max(W, H) / OPTIONS.canvasMax, useMid = mScale > 1.3;
  var mw = useMid ? Math.max(1, Math.round(W / mScale)) : W;
  var mh = useMid ? Math.max(1, Math.round(H / mScale)) : H;

  var srcData = null, proxy = null, midSrc = null, midOut = null, midFor = null;
  var gen = 0;                       // input generation (prepare() bumps it)
  var cache = null, cacheFor = null; // per-color results of one LUT (valid across inputs)
  var fullR = { lut: null, gen: -1, pos: 0, out: null };   // full-size render

  var st = { selected: 0, strength: OPTIONS.strength, scroll: 0 };
  var load = -1, loadWait = 0;       // a LUT to load once "Loading..." has been drawn
  var lastChange = 0, comparing = false, dragging = false, showing = true;
  var previewDirty = true, lastPreview = 0, resultKey = "none";

  // Two preview layers: a render goes into the hidden (back) one, then they swap.
  var bufs = [null, null], front = 0, job = null;
  var shown = { lut: null, full: false, gen: -1, opacity: -1, visible: false };

  var previewBuf = new ArrayBuffer(pw * ph * 4);
  var previewImg = { x: 0, y: 0, width: pw, height: ph, data: previewBuf };
  var self = { version: 0 };

  function selEntry() { return luts[st.selected]; }
  function selOk() { var e = selEntry(); return !e.none && !e.error; }
  function current() { var e = selEntry(); return !e.none && e.tables ? e : null; }
  function wantLut() { return !!current() && st.strength > 0; }
  function wantVisible() { return showing && !comparing && shown.lut !== null && selOk(); }
  function frontLayer() { return bufs[front]; }
  function backLayer() { return bufs[1 - front]; }
  function upToDate(e) { return shown.lut === e && shown.full && shown.gen === gen; }

  function loadLut(e) {
    if (e.tables || e.error) { return; }
    try {
      e.tables = lutTables(parseCube(patchy.io.readTextFile(e.path)));
      e.quick = quickTable(e.tables);
    } catch (err) {
      e.error = String(err && err.message ? err.message : err);
    }
  }

  // --- Document edits -----------------------------------------------------------
  function pushMid(B) {
    if (B.getLayerMask()) { B.removeLayerMask(); }
    B.setPixels({ x: 0, y: 0, width: mw + 2, height: mh + 2, data: midOut.buffer });
    var ox = W / mw, oy = H / mh;
    B.transform({ quad: [[-ox, -oy], [W + ox, -oy], [W + ox, H + oy], [-ox, H + oy]], interpolation: "bilinear" });
  }
  function pushFull(B) {
    if (B.getLayerMask()) { B.removeLayerMask(); }
    B.setPixels({ x: 0, y: 0, width: W, height: H, data: fullR.out });
  }

  // Full-size render, time-bounded per call; restarted when the LUT or input changes.
  function stepFull(e) {
    if (fullR.lut !== e || fullR.gen !== gen) { fullR.lut = e; fullR.gen = gen; fullR.pos = 0; }
    if (!fullR.out) { fullR.out = new ArrayBuffer(W * H * 4); }
    if (!cache) { cache = new Int32Array(1 << 24); }
    if (cacheFor !== e) { cache.fill(-1); cacheFor = e; }
    var dst = new Uint8ClampedArray(fullR.out), t0 = Date.now(), n = W * H;
    while (fullR.pos < n && Date.now() - t0 < OPTIONS.stepBudget) {
      var end = Math.min(n, fullR.pos + 262144);
      applyRangeCached(e.tables, cache, srcData, dst, fullR.pos, end);
      fullR.pos = end;
    }
  }
  function fullReady(e) { return fullR.lut === e && fullR.gen === gen && fullR.pos >= W * H; }

  // A render job for the back layer, one stage per step. The transform of the quick
  // render would move only selected pixels, so the selection is set aside around it
  // (those steps hold the queue). The mask comes from ctx.selFull.
  function startJob(e, isFull) {
    var sel = !!ctx.selFull, s;
    if (isFull) { s = sel ? ["push", "mask", "show", "hide"] : ["push", "show", "hide"]; }
    else { s = sel ? ["deselect", "push", "reselect", "mask", "show", "hide"] : ["push", "show", "hide"]; }
    job = { lut: e, full: isFull, gen: gen, stages: s, i: 0 };
  }

  function runJob() {
    var B = backLayer(), F = frontLayer(), stage = job.stages[job.i++];
    if (stage === "deselect") { doc.selection.deselect(); return 2; }
    if (stage === "push") {
      if (job.full) { pushFull(B); } else { pushMid(B); }
      B.opacity = st.strength;
      return job.full ? 1 : 2;   // quick: still deselected
    }
    if (stage === "reselect") { doc.selection.setMask(ctx.savedSelection); return 1; }
    if (stage === "mask") {
      B.setLayerMask({ x: 0, y: 0, width: W, height: H, data: ctx.selFull.buffer, defaultColor: 0 });
      return 1;
    }
    if (stage === "show") {
      shown.lut = job.lut; shown.full = job.full; shown.gen = job.gen;   // what the back layer holds
      B.opacity = st.strength;
      if (wantVisible()) { B.visible = true; return 2; }   // hide the old one next, before anything else
      job.i++;
      finishSwap();
      return 1;
    }
    F.visible = false;   // "hide"
    finishSwap();
    return 1;
  }
  function finishSwap() {
    front = 1 - front;
    shown.visible = frontLayer().visible;
    shown.opacity = st.strength;
    job = null;
  }

  function syncVersion() {
    var k = (selOk() && shown.lut && st.strength > 0) ?
      shown.lut.label + "|" + shown.full + "|" + shown.gen + "|" + st.strength : "none";
    if (k !== resultKey) { resultKey = k; self.version++; }
  }

  self.prepare = function (input) {
    srcData = input.full;
    proxy = input.proxy;
    gen++;
    midSrc = useMid ? downsamplePadded(srcData, mw, mh) : null;
    midFor = null;
    for (var i = 0; i < luts.length; i++) { luts[i].preview = null; }
    previewDirty = true;
  };

  function nextStep() {
    if (job) { return runJob(); }
    if (load >= 0) {   // pure JS, a frame after "Loading..." was drawn
      if (loadWait++ >= 1) { loadLut(luts[load]); load = -1; previewDirty = true; }
      return 0;
    }
    var F = frontLayer();
    if (F && shown.opacity !== st.strength) { F.opacity = st.strength; shown.opacity = st.strength; return 1; }
    if (F && shown.visible !== wantVisible()) { shown.visible = wantVisible(); F.visible = shown.visible; return 1; }
    if (!wantLut() || dragging) { return 0; }
    var e = current();
    if (upToDate(e)) { return 0; }
    for (var k = 0; k < 2; k++) {
      if (!bufs[k]) { bufs[k] = ctx.newLayer(self, "LUT (preview)"); return 1; }
    }
    if (useMid && !(shown.lut === e && shown.gen === gen)) {
      if (midFor !== e) {   // pure JS
        if (!midOut) { midOut = new Uint8ClampedArray((mw + 2) * (mh + 2) * 4); }
        applyQuick(e.quick, midSrc, midOut, (mw + 2) * (mh + 2));
        midFor = e;
        return 0;
      }
      startJob(e, false);
      return runJob();
    }
    if (useMid && Date.now() - lastChange < OPTIONS.refineDelay) { return 0; }
    if (!fullReady(e)) { stepFull(e); return 0; }
    startJob(e, true);
    return runJob();
  }

  self.step = function () {
    var r = nextStep();
    if (r) { syncVersion(); }
    return r;
  };

  self.setPreview = function (on) { if (on !== showing) { showing = on; previewDirty = true; } };

  self.pending = function () {
    var F = frontLayer();
    if (job || load >= 0) { return true; }
    if (F && (shown.opacity !== st.strength || shown.visible !== wantVisible())) { return true; }
    return wantLut() && !upToDate(current());
  };
  self.dragging = function () { return dragging; };
  self.layers = function () {
    var out = [];
    for (var k = 0; k < 2; k++) { if (bufs[k]) { out.push(bufs[k]); } }
    return out;
  };
  self.summary = function () {
    var e = selEntry();
    return e.none ? "None" : e.label + ", " + st.strength + " %";
  };
  self.isNoop = function () { return !selOk() || st.strength === 0; };

  self.finish = function (keep) {
    var kept = null;
    if (keep && !self.isNoop() && current() && upToDate(current())) {
      kept = frontLayer();
      kept.name = "LUT: " + current().label;
      kept.opacity = st.strength;
      kept.visible = true;
      console.log("LUT applied: " + current().label + ", strength " + st.strength + " %.");
    }
    for (var k = 0; k < 2; k++) {
      if (bufs[k] && bufs[k] !== kept) { try { bufs[k].remove(); } catch (e) {} }
      bufs[k] = null;
    }
    return kept;
  };

  // --- Panel ----------------------------------------------------------------------
  // Rows 0-2 of the control area hold the list, row 3 the Strength slider.
  var LROW = 22, VISIBLE = 4;
  var listX, listY, listW, listRect, upBtn, downBtn;
  function placeList() {   // from L (again after a resize)
    listX = L.sx0; listY = L.rowY - 3; listW = L.x1 - 34 - listX;   // ends above row 3's value box
    listRect = { x: listX, y: listY, w: listW, h: LROW * VISIBLE };
    upBtn = { x: listX + listW + 10, y: listY, w: 24, h: 20 };
    downBtn = { x: listX + listW + 10, y: listY + LROW * VISIBLE - 20, w: 24, h: 20 };
  }
  placeList();
  var maxScroll = Math.max(0, luts.length - VISIBLE);

  function select(i) {
    i = Math.max(0, Math.min(luts.length - 1, i));
    if (i < st.scroll) { st.scroll = i; }
    if (i >= st.scroll + VISIBLE) { st.scroll = i - VISIBLE + 1; }
    if (i === st.selected) { return; }
    st.selected = i;
    lastChange = Date.now();
    var e = luts[i];
    if (!e.none && !e.tables && !e.error) { load = i; loadWait = 0; }
    previewDirty = true;
  }

  function setStrength(v) {
    v = Math.max(0, Math.min(100, Math.round(v)));
    if (v !== st.strength) { st.strength = v; previewDirty = true; }
  }

  function rebuildPreview() {
    var e = selEntry();
    if (e.quick && !e.preview) {
      e.preview = new Uint8ClampedArray(pw * ph * 4);
      applyQuick(e.quick, proxy, e.preview, pw * ph);
    }
    var fx = (showing && !comparing && !e.none && e.preview) ? e.preview : null;
    var s = st.strength / 100, sel = ctx.selProxy;
    var out = new Uint8ClampedArray(previewBuf);
    out.set(proxy);
    for (var p = 0; p < pw * ph; p++) {
      var z = p * 4;
      if (fx) {
        var m = s * (sel ? sel[p] / 255 : 1);
        if (m > 0) {
          out[z] += (fx[z] - out[z]) * m;
          out[z + 1] += (fx[z + 1] - out[z + 1]) * m;
          out[z + 2] += (fx[z + 2] - out[z + 2]) * m;
        }
      }
      out[z + 3] = 255;
    }
    previewDirty = false;
    lastPreview = Date.now();
  }

  self.mouseDown = function (x, y) {
    if (UI.inside(x, y, listRect)) {
      var i = st.scroll + Math.floor((y - listY) / LROW);
      if (i < luts.length) { select(i); }
      return true;
    }
    if (UI.inside(x, y, upBtn)) { st.scroll = Math.max(0, st.scroll - VISIBLE + 1); return true; }
    if (UI.inside(x, y, downBtn)) { st.scroll = Math.min(maxScroll, st.scroll + VISIBLE - 1); return true; }
    if (UI.boxHit(L, 3, x, y)) { UI.editSlider(3, st.strength, function (v) { setStrength(v); return st.strength; }); return true; }
    if (UI.sliderHit(L, 3, x, y)) { dragging = true; setStrength(UI.sliderValue(L, x)); return true; }
    if (UI.previewHit(L, x, y)) { comparing = true; previewDirty = true; return true; }
    return false;
  };
  self.mouseMove = function (x) { if (dragging) { setStrength(UI.sliderValue(L, x)); } };

  // The wheel scrolls the list (a notch = a row; trackpad fractions add up). Over the
  // list it only scrolls; anywhere else it moves the selection, like Up/Down.
  var wheelAcc = 0;
  self.wheel = function (x, y, dy) {
    wheelAcc -= dy;
    var n = wheelAcc > 0 ? Math.floor(wheelAcc) : Math.ceil(wheelAcc);
    if (!n) { return; }
    wheelAcc -= n;
    if (UI.inside(x, y, listRect)) { st.scroll = Math.max(0, Math.min(maxScroll, st.scroll + n)); }
    else { select(st.selected + n); }
  };

  self.resize = function (newProxy) {
    pw = ctx.pw; ph = ctx.ph;
    proxy = newProxy;
    previewBuf = new ArrayBuffer(pw * ph * 4);
    previewImg = { x: 0, y: 0, width: pw, height: ph, data: previewBuf };
    for (var i = 0; i < luts.length; i++) { luts[i].preview = null; }
    placeList();
    previewDirty = true;
  };
  self.mouseUp = function () {
    dragging = false;
    if (comparing) { comparing = false; previewDirty = true; }
  };

  self.key = function (k) {
    if (k === "Down") { select(st.selected + 1); }
    else if (k === "Up") { select(st.selected - 1); }
    else if (k === "PgDown") { select(st.selected + VISIBLE - 1); }
    else if (k === "PgUp") { select(st.selected - VISIBLE + 1); }
    else if (k === "Left" || k === "Right") { setStrength(st.strength + (k === "Right" ? 5 : -5)); }
    else { return false; }
    return true;
  };

  function fit(str, px, size) {
    var n = Math.floor(px / (size * 0.7));
    return str.length > n ? str.substring(0, n - 1) + "..." : str;
  }

  function noteText() {
    var e = selEntry(), cur = current();
    if (load >= 0) { return "Loading " + luts[load].label + "..."; }
    if (e.none) {
      return lutCount ? "No LUT: the input as it is. Click a LUT (or Down) to preview it (" + lutCount + " found)." :
        "No .cube files found in " + LUT_DIRS.join(" or ") + ".";
    }
    if (e.error) { return e.label + ": " + e.error; }
    if (comparing) { return "Before (release to see " + e.label + ")"; }
    var pct = cur && fullR.lut === cur && fullR.gen === gen ? Math.round(100 * fullR.pos / (W * H)) : 0;
    var where = !showing || !st.strength ? "" :
      upToDate(cur) ? "On image: full size.  " :
      (shown.lut === cur && shown.gen === gen) ? "On image: quick preview" + (pct > 0 ? " (full size " + pct + "%)" : "") + ".  " :
      "On image: updating" + (pct > 0 ? " " + pct + "%" : "") + "...  ";
    return (ctx.selFull ? "Selection only.  " : "") + where + "Hold on the preview to compare.";
  }

  self.draw = function (g) {
    if (previewDirty && (!dragging || Date.now() - lastPreview > 60)) { rebuildPreview(); }
    UI.drawPreview(g, L, previewImg);
    var e = selEntry();
    UI.note(g, L, fit(noteText(), L.x1 - listX, 9), !!e.error);

    g.fillRect(listX, listY, listW, listRect.h, "#1c1f24");
    var hoverRow = UI.inside(ctx.mouse.x, ctx.mouse.y, listRect) ? st.scroll + Math.floor((ctx.mouse.y - listY) / LROW) : -1;
    for (var r = 0; r < VISIBLE; r++) {
      var i = st.scroll + r;
      if (i >= luts.length) { break; }
      var ry = listY + r * LROW;
      if (i === st.selected) { g.fillRect(listX, ry, listW, LROW, "#2f74d0"); }
      else if (i === hoverRow) { g.fillRect(listX, ry, listW, LROW, "#333a42"); }
      g.text(listX + 8, ry + 16, fit(luts[i].label, listW - 16, 10), luts[i].error ? "#e08080" : "#e0e4e8", 10);
    }
    g.strokeRect(listX - 1, listY - 1, listW + 2, listRect.h + 2, "#40464f", 1);
    if (maxScroll > 0) {
      g.fillRect(upBtn.x, upBtn.y, upBtn.w, upBtn.h, st.scroll > 0 ? "#3a4048" : "#2c3036");
      g.text(upBtn.x + 8, upBtn.y + 14, "^", "#e0e4e8", 10);
      g.fillRect(downBtn.x, downBtn.y, downBtn.w, downBtn.h, st.scroll < maxScroll ? "#3a4048" : "#2c3036");
      g.text(downBtn.x + 8, downBtn.y + 14, "v", "#e0e4e8", 10);
    }
    UI.drawSlider(g, L, 3, "Strength", st.strength);
  };

  return self;
}});

// ===========================================================================
// Tool: Sky Recovery
// Click the sky: Patchy's Object Selection finds it (one click point per area, in the
// shared picker document, like Subject Boost's subjects), and a develop-filter fix is
// applied on a layer masked to the clicked areas. Mike's suite found the sky by itself;
// Patchy Suite Core works on the sky you click. The user's selection is ignored (set
// aside while the filters run).
// ===========================================================================

SUITE_TOOLS.push({ id: "sky", name: "Sky Recovery", make: function (ctx) {
  var DEFAULTS = { strength: 60 };
  // Develop filter settings at Strength 100; lower strengths scale them down.
  var FIX_AT_FULL = { highlights: -45, vibrance: 100, saturation: 45, temperature: -65, tint: 45 };

  var doc = ctx.doc, W = ctx.W, H = ctx.H, pw = ctx.pw, ph = ctx.ph, L = ctx.L;

  function fixParams(strength) {
    var s = strength / 100, p = {};
    for (var k in FIX_AT_FULL) { p[k] = Math.round(FIX_AT_FULL[k] * s); }
    return p;
  }

  // --- State ------------------------------------------------------------------
  var st = { strength: DEFAULTS.strength, showMask: false };
  var img = null, proxy = null, proxyImg = null;
  var sky = makeProtection(ctx, "Sky picker", { soft: true, toEdges: true, words: {
    added: "Sky added. Click it again to remove it.",
    removed: "Sky area removed.",
    cleared: "Sky cleared.",
    finding: "Finding the sky...",
    count: function (n) { return n + " sky area" + (n > 1 ? "s" : ""); }
  }});
  var result = null, thumb = null;
  var maskDirty = false, canvasDirty = false, lastCanvas = 0;
  var thumbFixed = null, thumbStrength = -1, previewDirty = true;
  var selAside = false;                     // the user's selection is set aside right now
  var showing = true, layerShown = false;   // Preview checkbox; what the layer shows now
  var built = false;                        // first canvas update + mask done
  var dragging = null;
  var previewBuf = new ArrayBuffer(pw * ph * 4);
  var previewImg = { x: 0, y: 0, width: pw, height: ph, data: previewBuf };
  var self = { version: 0 };

  // The clicked areas' union as the layer mask; only their bounding box is sent.
  function pushMask() {
    var objs = sky.objs;
    maskDirty = false;
    self.version++;
    if (!objs.length) {
      result.setLayerMask({ x: 0, y: 0, width: 1, height: 1, data: new Uint8Array(1).buffer, defaultColor: 0 });
      return;
    }
    var x0 = Infinity, y0 = Infinity, x1 = -Infinity, y1 = -Infinity, k;
    for (k = 0; k < objs.length; k++) {
      x0 = Math.min(x0, objs[k].x); y0 = Math.min(y0, objs[k].y);
      x1 = Math.max(x1, objs[k].x + objs[k].w); y1 = Math.max(y1, objs[k].y + objs[k].h);
    }
    var bw = x1 - x0, bh = y1 - y0, mask = new Uint8Array(bw * bh);
    for (k = 0; k < objs.length; k++) {
      var o = objs[k];
      for (var by = 0; by < o.h; by++) {
        var ro = (o.y - y0 + by) * bw + (o.x - x0), so = by * o.w;
        for (var bx = 0; bx < o.w; bx++) {
          var v = o.data[so + bx];
          if (v > mask[ro + bx]) { mask[ro + bx] = v; }
        }
      }
    }
    result.setLayerMask({ x: x0, y: y0, width: bw, height: bh, data: mask.buffer, defaultColor: 0 });
  }

  // Selection is aside (the develop filter would clip to it).
  function updateCanvas() {
    result.setPixels(img);
    if (st.strength > 0) { result.applyCameraRawFilter(fixParams(st.strength)); }
    canvasDirty = false;
    lastCanvas = Date.now();
    self.version++;
  }

  function updateThumb() {
    thumb.setPixels(proxyImg);
    if (st.strength > 0) { thumb.applyCameraRawFilter(fixParams(st.strength)); }
    thumbFixed = new Uint8Array(thumb.getPixels().data);
    thumbStrength = st.strength;
    previewDirty = true;
  }

  function rebuildPreview() {
    var out = new Uint8ClampedArray(previewBuf), mask = sky.proxy;
    out.set(proxy);
    for (var p = 0; p < pw * ph; p++) {
      var z = p * 4;
      if (showing && thumbFixed) {
        var m = mask[p] / 255;
        if (m > 0) {
          out[z] += (thumbFixed[z] - out[z]) * m;
          out[z + 1] += (thumbFixed[z + 1] - out[z + 1]) * m;
          out[z + 2] += (thumbFixed[z + 2] - out[z + 2]) * m;
        }
      }
      if (st.showMask) {
        var mk = mask[p] / 255 * 0.55;
        out[z] = out[z] * (1 - mk) + 255 * mk;
        out[z + 1] = out[z + 1] * (1 - mk) + 40 * mk;
        out[z + 2] = out[z + 2] * (1 - mk) + 40 * mk;
      }
      out[z + 3] = 255;
    }
    previewDirty = false;
  }

  // --- Tool interface -----------------------------------------------------------
  // A new input (a tool above changed): the fix is redone from it; the clicked sky
  // areas stay (Object Selection ran on the photo, which hasn't moved).
  self.prepare = function (input) {
    img = input.img;
    proxy = input.proxy;
    var pb = new ArrayBuffer(pw * ph * 4);
    new Uint8ClampedArray(pb).set(proxy);
    proxyImg = { x: 0, y: 0, width: pw, height: ph, data: pb };
    sky.setSource(input.full);
    canvasDirty = true;
    maskDirty = true;
    thumbStrength = -1;
    built = false;
    previewDirty = true;
  };

  // New preview size (window resized): the display buffers and the window's copy of
  // the mask again; the layer stays as it is. The helper is re-filtered at the new
  // size by the next step().
  self.resize = function (newProxy) {
    pw = ctx.pw; ph = ctx.ph;
    proxy = newProxy;
    var pb = new ArrayBuffer(pw * ph * 4);
    new Uint8ClampedArray(pb).set(proxy);
    proxyImg = { x: 0, y: 0, width: pw, height: ph, data: pb };
    previewBuf = new ArrayBuffer(pw * ph * 4);
    previewImg = { x: 0, y: 0, width: pw, height: ph, data: previewBuf };
    sky.resize();
    thumbStrength = -1;
    thumbFixed = null;
    placeControls();
    previewDirty = true;
  };

  // Filter work due now (needs the selection aside).
  function filterDue() {
    if (canvasDirty && (!dragging || Date.now() - lastCanvas > 150)) { return "canvas"; }
    if (thumbStrength !== st.strength) { return "thumb"; }
    return "";
  }

  self.step = function () {
    if (!result) { result = ctx.newLayer(self, "Sky Recovery (preview)"); layerShown = false; return 1; }
    if (!thumb) {
      thumb = doc.addLayer("Sky Recovery (helper)");
      thumb.visible = false;
      doc.activeLayer = ctx.src;
      return 1;
    }
    var f = filterDue();
    if (f) {
      if (ctx.savedSelection && !selAside) { doc.selection.deselect(); selAside = true; return 2; }
      if (f === "canvas") { updateCanvas(); } else { updateThumb(); }
      return selAside ? 2 : 1;
    }
    if (selAside) { doc.selection.setMask(ctx.savedSelection); selAside = false; return 1; }
    if (dragging) { return 0; }
    if (sky.due()) { sky.run(); maskDirty = true; previewDirty = true; return 1; }
    if (maskDirty) { pushMask(); return 1; }
    if (!built) { built = true; }
    if (visibilityDue()) { result.visible = showing; layerShown = showing; self.version++; return 1; }
    return 0;
  };

  function visibilityDue() { return !!result && built && !canvasDirty && !maskDirty && layerShown !== showing; }

  self.setPreview = function (on) { if (on !== showing) { showing = on; previewDirty = true; } };

  self.pending = function () {
    return !result || !thumb || maskDirty || canvasDirty || selAside || thumbStrength !== st.strength ||
           !!sky.pending || !built || visibilityDue();
  };
  self.dragging = function () { return !!dragging; };
  self.layers = function () { return result ? [result] : []; };
  self.summary = function () {
    var n = sky.objs.length;
    return n ? "Strength " + st.strength + ", " + n + " sky area" + (n > 1 ? "s" : "") : "Click the sky";
  };
  self.isNoop = function () { return st.strength === 0 || !sky.objs.length; };

  self.finish = function (keep) {
    if (thumb) { try { thumb.remove(); } catch (e) {} thumb = null; }
    if (!result) { return null; }
    if (keep && !self.isNoop()) {
      result.name = "Sky Recovery";
      result.visible = true;
      console.log("Sky Recovery applied: " + self.summary() + ".");
      return result;
    }
    try { result.remove(); } catch (e2) {}
    result = null;
    return null;
  };

  // --- Panel ------------------------------------------------------------------
  var maskCheck, clearBtn;
  function placeControls() {   // from L (again after a resize)
    maskCheck = UI.checkRect(L, 1, L.x0 + L.PAD);
    clearBtn = { x: L.x0 + L.PAD + 150, y: L.rowY + L.ROW + 1, w: 96, h: 26, label: "Clear sky" };
  }
  placeControls();

  function setStrength(v) {
    v = Math.max(0, Math.min(100, Math.round(v)));
    if (v === st.strength) { return; }
    st.strength = v;
    canvasDirty = true;
    previewDirty = true;
  }
  function clearSky() { if (sky.clear()) { maskDirty = true; previewDirty = true; } }

  self.mouseDown = function (x, y) {
    if (UI.boxHit(L, 0, x, y)) { UI.editSlider(0, st.strength, function (v) { setStrength(v); return st.strength; }); return true; }
    if (UI.sliderHit(L, 0, x, y)) { dragging = "strength"; setStrength(UI.sliderValue(L, x)); return true; }
    if (UI.inside(x, y, maskCheck)) { st.showMask = !st.showMask; previewDirty = true; return true; }
    if (sky.objs.length && UI.inside(x, y, clearBtn)) { clearSky(); return true; }
    var hit = UI.previewHit(L, x, y);
    if (hit) { sky.click(hit.px, hit.py); return true; }
    return false;
  };
  self.mouseMove = function (x) { if (dragging) { setStrength(UI.sliderValue(L, x)); } };
  self.mouseUp = function () { dragging = null; };

  // Left/Right Strength, M sky mask, C clear.
  self.key = function (k) {
    if (k === "M") { st.showMask = !st.showMask; previewDirty = true; }
    else if (k === "C") { clearSky(); }
    else if (k === "Left" || k === "Right") { setStrength(st.strength + (k === "Right" ? 5 : -5)); }
    else { return false; }
    return true;
  };

  self.draw = function (g) {
    if (previewDirty) { rebuildPreview(); }
    UI.drawPreview(g, L, previewImg);
    UI.note(g, L, sky.note("Click the sky (click each part a building or tree splits off).  Keys: Left/Right, M mask"), false);
    UI.drawSlider(g, L, 0, "Strength", st.strength);
    UI.drawCheck(g, maskCheck, "Show sky mask (M)", st.showMask);
    if (sky.objs.length) { UI.drawButton(g, clearBtn, false, UI.inside(ctx.mouse.x, ctx.mouse.y, clearBtn)); }
  };

  return self;
}});

// ===========================================================================
// Tool: Shadows & Highlights
// Local shadows/highlights: a blurred brightness map of the input (a Gaussian-like
// blur, three box passes, at mapMax size) gives each area a gain; the gains sit on two gray
// layers scaled up natively (setPixels + bilinear transform): "Shadows (local)"
// in Divide (255/gain), "Highlights (local)" in Multiply (gain). Opacity scales a
// gain linearly, so the sliders are layer opacity; the sign picks the blend mode.
// Contrast (gray copy in Soft Light, inverted for negative values) and Sharpen
// (High Pass x2 in Linear Light = Unsharp Mask 400 % x opacity) sit below them.
// Brightness (bottom): a copy of the input in Screen (+) or Multiply (-) over the
// input itself = 2v - v^2 / v^2 per channel, x opacity: black and white stay put.
// Layers left at 0 are removed on OK.
// ===========================================================================

SUITE_TOOLS.push({ id: "sh", name: "Shadows & Highlights", make: function (ctx) {
  var st, lum, lumS, maxc, gains, self, showing, toneMask;   // declared further down; named here first so Qt does not warn that they are used before their declaration
  var DEFAULTS = { shadows: 0, highlights: 0, radius: 50, contrast: 0, brightness: 0, sharpen: 0 };
  var MAP_MAX = 1024;   // longest side of the brightness map (scaled up natively)
  // Measured against the reference editor (Dec 4), see shadows-highlights.js. Brightness L of an
  // area (0..1, display) -> gain at Shadows +100 / Highlights -100.
  var SHADOW_TABLE = [
    // Dec 8: a reference editor's Shadows/Highlights, Shadows 28 % (defaults
    // otherwise), measured on a test portrait from the user's screenshot (gain by pixel
    // brightness, bright areas matched within 1-2 levels). The reference editor at 28 % gave 10->43,
    // 24->72, 40->90, 72->112, 120->143; the old table (fitted Dec 4 on the animal
    // photo) gave about half that lift, so +100 looked weak. The lift (gain - 1) here is
    // fitted so that +65..67 = the reference editor at 28 %: start at 1.5x its lift by pixel
    // brightness, then two passes of measured-shortfall correction (the gain follows the
    // local brightness, so dark pixels in slightly brighter areas fell short). Suite +65 on
    // test portrait: 10->39, 24->69, 40->88, 55->101, 72->104, 89->113, 104->128, 120->142,
    // 152->163 (72-104 still 6-11 levels short). +100 ~ the reference editor at 42 % (extrapolated).
    // Up to x14 in near-black areas, so JPEG chroma noise in deep shadows shows.
    [0.00, 13.811], [0.039, 13.811], [0.094, 6.220], [0.157, 3.767], [0.216, 2.751], [0.282, 2.631],
    [0.349, 2.573], [0.412, 1.721], [0.471, 1.346], [0.533, 1.158], [0.596, 1.095],
    [0.655, 1.031], [0.722, 1.001], [0.80, 1.00]
  ];
  var HIGHLIGHT_TABLE = [
    [0.00, 1.00], [0.35, 1.00], [0.45, 0.935], [0.475, 0.875], [0.525, 0.81], [0.575, 0.82],
    [0.625, 0.82], [0.675, 0.81], [0.725, 0.86], [0.775, 0.91], [0.825, 0.96], [0.875, 0.98],
    [0.95, 0.98], [1.00, 0.98]
  ];
  var SHADOW_RADIUS = 32 / 1024;
  // The shadow gain is capped so the brightest sampled pixel within this many map
  // cells doesn't clip (1 = the reach of the bilinear upscale). It was rs/2 (~16
  // cells) of the cell averages: on a test portrait (Dec 8) a white shirt and sky
  // 60 px away pulled the dark hair's gain from 1.6-2.1 down to 1.00, so Shadows
  // +100 barely touched it while the reference editor's lifted it clearly.
  var SHADOW_CAP_RADIUS = 1;
  var HIGHLIGHT_RADIUS = 64 / 1024;
  var SHARPEN_RADIUS = 1 / 3000;
  // Color correction for lifted shadows (Dec 10, user: trees turned cyan/navy). Multiplying
  // RGB keeps the near-black's slight blue cast and makes it visible once bright; like
  // a reference editor's Color Correction, the lifted areas are desaturated so their chroma grows
  // by gain^SHADOW_COLOR_KEEP instead of gain: a gray layer in Saturation mode (keeps
  // luminance, 0.30/0.59/0.11) whose alpha is 1 - gain^(KEEP - 1), scaled up like the
  // gain maps, just above the Shadows layer. Not matched against the reference editor.
  var SHADOW_COLOR_KEEP = 0.5;
  var SIGNED = { shadows: true, highlights: true, contrast: true, brightness: true };
  var ORDER = ["brightness", "contrast", "sharpen", "shadows", "highlights"];   // bottom to top
  var NAMES = { brightness: "Brightness", contrast: "Contrast", sharpen: "Sharpen",
                shadows: "Shadows (local)", highlights: "Highlights (local)" };

  var doc = ctx.doc, W = ctx.W, H = ctx.H, pw = ctx.pw, ph = ctx.ph, L = ctx.L;
  var mscale = Math.max(1, Math.max(W, H) / MAP_MAX);
  var mw = Math.max(2, Math.round(W / mscale)), mh = Math.max(2, Math.round(H / mscale));
  var sel = !!ctx.savedSelection;

  // --- Math (same as shadows-highlights.js) -----------------------------------
  function radiusScale(v) { return Math.pow(2, (v - 50) / 25); }

  function lookup(table, x) {
    if (x <= table[0][0]) { return table[0][1]; }
    for (var k = 1; k < table.length; k++) {
      if (x <= table[k][0]) {
        var a = table[k - 1], b = table[k];
        return a[1] + (b[1] - a[1]) * (x - a[0]) / (b[0] - a[0]);
      }
    }
    return table[table.length - 1][1];
  }

  // The tables sampled at 4096 steps: one array read per pixel instead of a scan.
  var LUT_N = 4096;
  function tableLut(table) {
    var t = new Float32Array(LUT_N + 1);
    for (var i = 0; i <= LUT_N; i++) { t[i] = lookup(table, i / LUT_N); }
    return t;
  }
  var SHADOW_LUT = tableLut(SHADOW_TABLE), HIGHLIGHT_LUT = tableLut(HIGHLIGHT_TABLE);

  function softLight(a, b) {
    if (b <= 0.5) { return a - (1 - 2 * b) * a * (1 - a); }
    var d = a <= 0.25 ? ((16 * a - 12) * a + 4) * a : Math.sqrt(a);
    return a + (2 * b - 1) * (d - a);
  }

  function shMaxLine(srcA, off, stride, len, r, out, g, hb) {
    var k = 2 * r + 1, N = len + 2 * r, j, o;
    var c = 0;   // position inside the current block of k (instead of j % k)
    for (j = 0; j < N; j++, c++) {
      if (c === k) { c = 0; }
      o = j - r;
      var v = (o >= 0 && o < len) ? srcA[off + o * stride] : 0;
      g[j] = c === 0 ? v : (g[j - 1] > v ? g[j - 1] : v);
    }
    c = (N - 1) % k;   // j % k, counted down
    for (j = N - 1; j >= 0; j--, c--) {
      if (c < 0) { c = k - 1; }
      o = j - r;
      var u = (o >= 0 && o < len) ? srcA[off + o * stride] : 0;
      hb[j] = (j === N - 1 || c === k - 1) ? u : (hb[j + 1] > u ? hb[j + 1] : u);
    }
    for (var i = 0; i < len; i++) { out[off + i * stride] = Math.max(hb[i], g[i + 2 * r]); }
  }

  function shMaxFilter(a, w, h, r) {
    var tmp = new Float32Array(w * h), out = new Float32Array(w * h);
    if (r < 1) { out.set(a); return out; }
    var n = Math.max(w, h) + 2 * r, g = new Float32Array(n), hb = new Float32Array(n);
    for (var y = 0; y < h; y++) { shMaxLine(a, y * w, 1, w, r, tmp, g, hb); }
    for (var x = 0; x < w; x++) { shMaxLine(tmp, x, w, h, r, out, g, hb); }
    return out;
  }

  // The analysis as a list of small JS pieces (each ~0.1-0.3 s at 1024 px), run
  // one per frame by step(): the window stays live and shows progress, and the
  // preview opens at once (all sliders start at 0, so the input is the preview).
  // Local brightness: lum blurred by three box passes (close to a Gaussian). Patchy
  // Suite Core uses a plain blur here; Mike's suite used an edge-preserving filter,
  // which Patchy keeps out until it is reviewed. Three passes of radius 0.8 r spread
  // about as far as the two box passes of radius r that filter made in flat areas.
  function blurSteps(src, r, out, key) {
    var rb = Math.max(1, Math.round(r * 0.8)), m = null;
    return [
      function () { m = new Float32Array(src()); boxBlur(m, mw, mh, rb); },
      function () { boxBlur(m, mw, mh, rb); },
      function () {
        boxBlur(m, mw, mh, rb);
        for (var i = 0; i < m.length; i++) { var v = m[i]; m[i] = v < 0 ? 0 : (v > 1 ? 1 : v); }
        out[key] = m;
      }
    ];
  }

  // Pieces that turn lum/maxc into gains (for the given Radius) in `into.gains`.
  function gainSteps(radiusValue, into) {
    var n = mw * mh, long = Math.max(mw, mh), k = radiusScale(radiusValue);
    var rs = Math.max(1, Math.round(SHADOW_RADIUS * long * k));
    var rh = Math.max(1, Math.round(HIGHLIGHT_RADIUS * long * k));
    var r2 = SHADOW_CAP_RADIUS, t = {};
    return blurSteps(function () { return lumS; }, rs, t, "Ls").concat(blurSteps(function () { return lum; }, rh, t, "Lh"), [
      function () { t.lmax = shMaxFilter(maxc, mw, mh, r2); },   // so lifted specks don't clip
      function () { boxBlur(t.lmax, mw, mh, r2); },
      function () {
        var raw = new Float32Array(n), cap = new Float32Array(n), gh = new Float32Array(n);
        var Ls = t.Ls, Lh = t.Lh, lmax = t.lmax;
        for (var i = 0; i < n; i++) {
          raw[i] = SHADOW_LUT[(Ls[i] * LUT_N + 0.5) | 0];   // Ls, Lh are clamped to 0..1
          cap[i] = 0.97 / (lmax[i] > 1e-3 ? lmax[i] : 1e-3);
          gh[i] = HIGHLIGHT_LUT[(Lh[i] * LUT_N + 0.5) | 0];
        }
        into.gains = { raw: raw, cap: cap, gh: gh };
      }
    ]);
  }

  // Brightness (lum) and max channel (maxc) of the map. Same samples as
  // downsample() (each cell: every sx-th pixel of every sy-th row, at most ~4 x 4,
  // averaged and rounded to 8 bits), so the map matches the standalone script; the
  // sample columns are precomputed and the sums run row by row, about 2x faster.
  // (Fewer samples, 2 x 2 per cell, was faster still but moved gains up to 35-80
  // levels at edges with the original edge-preserving maps. Dec 8.)
  var mapCols = null, mapColStart = null;
  function buildMapInit() {
    var n = mw * mh, px;
    lum = new Float32Array(n); lumS = new Float32Array(n); maxc = new Float32Array(n);
    var cols = [], ncol = 0;
    var colOf = [], colStart = new Int32Array(mw + 1);
    for (px = 0; px < mw; px++) {
      var x0 = Math.floor(px * W / mw), x1 = Math.max(x0 + 1, Math.floor((px + 1) * W / mw));
      var sx = Math.max(1, Math.floor((x1 - x0) / 4));
      colStart[px] = ncol;
      for (var x = x0; x < x1; x += sx) { cols.push(x * 4); ncol++; }
    }
    colStart[mw] = ncol;
    mapCols = new Int32Array(cols);
    mapColStart = colStart;
  }

  function buildMapRows(full, pyFrom, pyTo) {
    var colX = mapCols, colStart = mapColStart, px, py, k;
    var sr = new Float64Array(mw), sg = new Float64Array(mw), sb = new Float64Array(mw);
    var m1 = new Float64Array(mw), m2 = new Float64Array(mw), m3 = new Float64Array(mw);   // 3 brightest samples
    for (py = pyFrom; py < pyTo; py++) {
      var y0 = Math.floor(py * H / mh), y1 = Math.max(y0 + 1, Math.floor((py + 1) * H / mh));
      var sy = Math.max(1, Math.floor((y1 - y0) / 4)), rows = 0;
      sr.fill(0); sg.fill(0); sb.fill(0); m1.fill(0); m2.fill(0); m3.fill(0);
      for (var y = y0; y < y1; y += sy, rows++) {
        var base = y * W * 4;
        for (px = 0; px < mw; px++) {
          var r = 0, g = 0, b = 0, a1 = m1[px], a2 = m2[px], a3 = m3[px], e = colStart[px + 1];
          for (k = colStart[px]; k < e; k++) {
            var q = base + colX[k], cr = full[q], cg = full[q + 1], cb = full[q + 2];
            r += cr; g += cg; b += cb;
            var m = cr > cg ? cr : cg; if (cb > m) { m = cb; }
            if (m > a3) {
              if (m > a1) { a3 = a2; a2 = a1; a1 = m; }
              else if (m > a2) { a3 = a2; a2 = m; }
              else { a3 = m; }
            }
          }
          sr[px] += r; sg[px] += g; sb[px] += b; m1[px] = a1; m2[px] = a2; m3[px] = a3;
        }
      }
      for (px = 0; px < mw; px++) {
        var cnt = rows * (colStart[px + 1] - colStart[px]);
        // rounded to 8 bits as downsample()'s Uint8ClampedArray does
        var R = Math.round(sr[px] / cnt) / 255, G = Math.round(sg[px] / cnt) / 255, B = Math.round(sb[px] / cnt) / 255;
        var i = py * mw + px;
        lum[i] = 0.299 * R + 0.587 * G + 0.114 * B;
        // What Shadows lifts by: halfway between the luminance and the brightest channel.
        // On luminance alone a deep blue sky (after Sky Recovery, luminance about 0.48)
        // counted as a shadow; the lift then switched on and off cell by cell as its blue
        // neared the clip cap below, which left grey blotches in the sky. Gray pixels
        // are unchanged (their luminance is their brightest channel).
        var V = R > G ? R : G; if (B > V) { V = B; }
        lumS[i] = 0.5 * (lum[i] + V);
        // A bright sample, not the cell average (see gainSteps), but the 3rd brightest
        // of the ~16: a lone speck (sky through leaves) capped its cell's gain to ~1,
        // which showed as dark dots all over lifted trees (a test photo, Dec 10).
        maxc[i] = (cnt >= 12 ? m3[px] : cnt >= 6 ? m2[px] : m1[px]) / 255;
      }
    }
  }

  // The cap (so a bright pixel in a lifted area doesn't clip) limits the gain the
  // image actually gets, 1 + a (g - 1) at Shadows a: so it depends on the slider. It
  // was applied to the +100 gain and the slider only scaled opacity, so at +30 a tree
  // area whose +100 gain was capped to ~2 got x1.3 instead of ~x4, and every bright
  // leaf or patch of sky left a dark round hole in the lift (a test photo, Dec 10).
  // Now the Shadows layer is built for the slider value a (mapAmount), as the gain g'
  // with 1 + a (g' - 1) = the capped effective gain, and rebuilt when the slider is
  // released (into a hidden spare layer, then swapped: no blink). Negative Shadows
  // keeps the +100 map (darkening never clips).
  function mapAmount() { return st.shadows > 0 ? st.shadows / 100 : 1; }
  function effectiveGain(g, c, a) {   // what Shadows a does to an area with gain g, cap c
    var e = 1 + a * (g - 1);
    return e > c ? (c > 1 ? c : 1) : e;
  }
  function shadowBlock(a) {
    var n = mw * mh, out = new Uint8Array(n * 4), raw = gains.raw, cap = gains.cap;
    for (var i = 0, o = 0; i < n; i++, o += 4) {
      var g = 1 + (effectiveGain(raw[i], cap[i], a) - 1) / a;
      out[o] = out[o + 1] = out[o + 2] = Math.max(1, Math.min(255, Math.round(255 / g)));
      out[o + 3] = 255;
    }
    return out;
  }

  function colorAlpha(e) { return 1 - Math.pow(e, SHADOW_COLOR_KEEP - 1); }   // e = effective gain >= 1
  function colorBlock(a) {
    var n = mw * mh, out = new Uint8Array(n * 4), raw = gains.raw, cap = gains.cap;
    for (var i = 0, o = 0; i < n; i++, o += 4) {
      out[o] = out[o + 1] = out[o + 2] = 128;
      out[o + 3] = Math.round(255 * colorAlpha(effectiveGain(raw[i], cap[i], a)));
    }
    return out;
  }

  function layerBlocks(a) {
    var n = mw * mh, h = new Uint8Array(n * 4), s = shadowBlock(a);
    for (var i = 0, o = 0; i < n; i++, o += 4) {
      var vh = Math.max(0, Math.min(255, Math.round(255 * gains.gh[i])));
      h[o] = h[o + 1] = h[o + 2] = vh; h[o + 3] = 255;
    }
    return { shadows: s, highlights: h };
  }

  // --- State ------------------------------------------------------------------
  var st = { shadows: DEFAULTS.shadows, highlights: DEFAULTS.highlights, radius: DEFAULTS.radius,
             contrast: DEFAULTS.contrast, brightness: DEFAULTS.brightness, sharpen: DEFAULTS.sharpen };
  var img = null, proxy = null, lum = null, maxc = null, gains = null, mapRadius = -1;
  // One entry per layer: ready = filled/pushed (may be shown); shown = its visibility now.
  var E = {};
  for (var oi = 0; oi < ORDER.length; oi++) {
    E[ORDER[oi]] = { layer: null, ready: false, shown: false, propsDirty: false, inverted: false, warm: false, warmed: false };
  }
  var spare = null;        // second Shadows layer, hidden (see repushSteps)
  // Shadows color layer (see SHADOW_COLOR_KEEP): built for Shadows amount `forAmount`;
  // while the slider moves its opacity follows (amount / forAmount), and on release
  // it is rebuilt for the new amount (hidden while its pixels are replaced).
  var CL = { layer: null, ready: false, shown: false, forAmount: 1, opacity: -1 };
  function colorOpacity() {
    return st.shadows > 0 ? Math.min(100, Math.round(100 * (st.shadows / 100) / CL.forAmount)) : 0;
  }
  function colorVisible() { return showing && CL.ready && st.shadows > 0; }
  function colorDue() {
    return !!(CL.layer && CL.ready && (CL.shown !== colorVisible() || (CL.shown && CL.opacity !== colorOpacity())));
  }
  function applyColor() {
    var vis = colorVisible();
    if (vis && CL.opacity !== colorOpacity()) { CL.opacity = colorOpacity(); CL.layer.opacity = CL.opacity; }
    if (CL.shown !== vis) { CL.layer.visible = vis; CL.shown = vis; }
    self.version++;
  }
  function colorPushSteps(a) {
    var block = colorBlock(a), quad = mapQuad();
    return [{ run: function () {
      CL.ready = false;
      if (CL.shown) { CL.layer.visible = false; CL.shown = false; self.version++; }
    } }].concat(asideSteps([{ run: function () {
      var l = CL.layer;
      if (l.getLayerMask()) { l.removeLayerMask(); }
      l.setPixels({ x: 0, y: 0, width: mw, height: mh, data: block.buffer });
      l.transform({ quad: quad, interpolation: "bilinear" });
    } }])).concat([{ run: function () {
      CL.layer.blendMode = "saturation";
      CL.layer.setLayerMask(shadowMaskBlock());
      CL.forAmount = a; CL.opacity = -1; CL.ready = true;
    } }]);
  }
  var queue = [];          // pending edit steps: {run, hold}
  var analysis = [], analysisTotal = 0;   // JS pieces still to run (see gainSteps)
  var analysisFor = null;  // {gains}: filled by the last piece
  var showing = true, dragging = null, previewDirty = true;
  var holding = false;     // inside a selection-aside sequence (my last step returned 2)
  var prevGs = new Float32Array(pw * ph), prevCap = new Float32Array(pw * ph), prevGh = new Float32Array(pw * ph);
  var pushedAmount = -1;   // the Shadows amount the live Shadows layer was built for
  var previewBuf = new ArrayBuffer(pw * ph * 4);
  var previewImg = { x: 0, y: 0, width: pw, height: ph, data: previewBuf };
  var self = { version: 0 };

  function samplePreviewGains() {   // bilinear from the map grid
    for (var py = 0; py < ph; py++) {
      var v = Math.max(0, Math.min(mh - 1.001, (py + 0.5) * mh / ph - 0.5));
      var y0 = Math.floor(v), fy = v - y0;
      for (var px = 0; px < pw; px++) {
        var u = Math.max(0, Math.min(mw - 1.001, (px + 0.5) * mw / pw - 0.5));
        var x0 = Math.floor(u), fx = u - x0;
        var q = y0 * mw + x0, p = py * pw + px;
        prevGs[p] = (gains.raw[q] * (1 - fx) + gains.raw[q + 1] * fx) * (1 - fy) +
                    (gains.raw[q + mw] * (1 - fx) + gains.raw[q + mw + 1] * fx) * fy;
        prevCap[p] = (gains.cap[q] * (1 - fx) + gains.cap[q + 1] * fx) * (1 - fy) +
                     (gains.cap[q + mw] * (1 - fx) + gains.cap[q + mw + 1] * fx) * fy;
        prevGh[p] = (gains.gh[q] * (1 - fx) + gains.gh[q + 1] * fx) * (1 - fy) +
                    (gains.gh[q + mw] * (1 - fx) + gains.gh[q + mw + 1] * fx) * fy;
      }
    }
  }

  // --- Edit steps ---------------------------------------------------------------
  function maskBlock() {
    return { x: 0, y: 0, width: W, height: H, data: new Uint8Array(ctx.selFull).buffer, defaultColor: 0 };
  }
  // Shadows (and its color layer) act on dark pixels only: full weight while a pixel's
  // brightest channel is at most 150, none from 235 up, linear between. The gains come
  // from a blurred map, so near a dark ridge they reach into a bright sky; there the
  // per-cell clip cap switched the lift on and off cell by cell and left grey blotches
  // when Sky Recovery ran first (Patchy Suite Core, December 2026). Times the selection.
  var TONE_W = new Float32Array(256);
  for (var tv = 0; tv < 256; tv++) { TONE_W[tv] = tv <= 150 ? 1 : (tv >= 235 ? 0 : (235 - tv) / 85); }
  function buildToneMask(full) {
    var n = W * H, out = new Uint8Array(n), sf = ctx.selFull;
    for (var i = 0, q = 0; i < n; i++, q += 4) {
      var v = full[q] > full[q + 1] ? full[q] : full[q + 1]; if (full[q + 2] > v) { v = full[q + 2]; }
      var w = TONE_W[v];
      out[i] = sf ? Math.round(255 * w * sf[i] / 255) : Math.round(255 * w);
    }
    toneMask = out;
  }
  function shadowMaskBlock() {
    return { x: 0, y: 0, width: W, height: H, data: new Uint8Array(toneMask).buffer, defaultColor: 0 };
  }
  function blendFor(key) {
    if (key === "shadows") { return st.shadows < 0 ? "multiply" : "divide"; }
    if (key === "highlights") { return st.highlights > 0 ? "divide" : "multiply"; }
    if (key === "brightness") { return st.brightness < 0 ? "multiply" : "screen"; }
    return key === "sharpen" ? "linear-light" : "soft-light";
  }
  function applyProps(key) {
    var e = E[key];
    e.layer.blendMode = blendFor(key);
    e.layer.opacity = Math.abs(st[key]);
    e.propsDirty = false;
  }
  function hide(key) {
    var e = E[key];
    e.ready = false;
    if (e.shown) { e.layer.visible = false; e.shown = false; self.version++; }
  }
  // Warm-up: a layer left at 0 % is shown once at 1 % while the window prepares, then
  // set back. On a test portrait (4000 x 3000, not on an 8192 px photo) the first
  // Highlights change made Patchy's whole window flicker twice after the release,
  // though the script only changed the opacity (Dec 8); most likely Patchy drawing
  // a 0 % layer for the first time. This moves that first draw into the setup.
  function warmSteps(key) {
    var e = E[key];
    return [
      { run: function () {
        e.layer.visible = showing; e.shown = showing;
        if (showing && st[key] === 0) { e.layer.opacity = 1; e.warm = true; }
      } },
      { run: function () { if (e.warm) { e.warm = false; applyProps(key); } } }
    ];
  }
  function createStep(key) {
    return { run: function () { if (!E[key].layer) { E[key].layer = ctx.newLayer(self, NAMES[key] + " (preview)"); } } };
  }
  // Filters on helper copies run with the selection set aside (they would clip to it;
  // the layer mask limits the result instead); the steps in between hold the queue.
  function asideSteps(steps) {
    if (!sel) { return steps; }
    var out = [{ run: function () { doc.selection.deselect(); }, hold: true }];
    for (var i = 0; i < steps.length; i++) { out.push({ run: steps[i].run, hold: true }); }
    out.push({ run: function () { doc.selection.setMask(ctx.savedSelection); } });
    return out;
  }

  // Contrast / Sharpen: a gray copy of the input, filled hidden, then shown.
  // Brightness: a plain copy (no filters).
  function fillSteps(key) {
    var e = E[key], filters = [];
    if (key === "sharpen") {
      var r = Math.max(1, Math.round(Math.max(W, H) * SHARPEN_RADIUS * 10) / 10);
      filters.push({ run: function () { e.layer.applyFilter("patchy.filters.high_pass", { radius: r }); } });
    }
    if (key !== "brightness") { filters.push({ run: function () { e.layer.applyCameraRawFilter({ saturation: -100 }); } }); }
    if (key === "sharpen") {
      filters.push({ run: function () { e.layer.applyFilter("patchy.filters.brightness_contrast", { brightness: 0, contrast: 100 }); } });
    } else if (key === "contrast") {
      filters.push({ run: function () {   // negative Contrast: the inverted copy (reverse S-curve)
        e.inverted = st.contrast < 0;
        if (e.inverted) { e.layer.applyFilter("patchy.filters.invert", {}); }
      } });
    }
    return [
      { run: function () { hide(key); } },
      { run: function () { e.layer.setPixels(img); } }
    ].concat(filters.length ? asideSteps(filters) : []).concat([
      { run: function () {
        applyProps(key);
        if (ctx.selFull) { e.layer.setLayerMask(maskBlock()); }
        e.ready = true;
      } }
    ]).concat(e.warmed ? [] : (e.warmed = true, warmSteps(key)));
  }

  // The gains map onto a layer: its pixels become the small block, then a bilinear
  // transform scales it to the photo (overhanging by one map pixel). Transform also
  // scales a mask and moves only selected pixels: mask off, selection aside.
  function mapQuad() {
    var ox = W / mw, oy = H / mh;
    return [[-ox, -oy], [W + ox, -oy], [W + ox, H + oy], [-ox, H + oy]];
  }
  function pushSteps() {
    var a = mapAmount(), blocks = layerBlocks(a), quad = mapQuad();
    pushedAmount = a;
    function push(key) {
      return { run: function () {
        var l = E[key].layer;
        if (l.getLayerMask()) { l.removeLayerMask(); }
        l.setPixels({ x: 0, y: 0, width: mw, height: mh, data: blocks[key].buffer });
        l.transform({ quad: quad, interpolation: "bilinear" });
        self.version++;
      } };
    }
    var steps = asideSteps([push("shadows"), push("highlights")]).concat(colorPushSteps(a));
    ["shadows", "highlights"].forEach(function (key) {
      steps.push({ run: function () {
        applyProps(key);
        if (key === "shadows") { E[key].layer.setLayerMask(shadowMaskBlock()); }
        else if (ctx.selFull) { E[key].layer.setLayerMask(maskBlock()); }
        E[key].ready = true;
        self.version++;
      } });
      if (!E[key].warmed) { E[key].warmed = true; steps = steps.concat(warmSteps(key)); }
    });
    return steps;
  }

  // The Shadows layer rebuilt for a new slider value: into the hidden spare, then the
  // two swap (Patchy repaints after setPixels and after transform, so rendering into
  // the shown layer would flash the half-done block).
  function repushDue() {
    return !!(gains && E.shadows.ready && spare && st.shadows !== 0 && pushedAmount !== mapAmount());
  }
  function repushSteps() {
    var a = mapAmount(), block = shadowBlock(a), quad = mapQuad();
    pushedAmount = a;
    return asideSteps([{ run: function () {
      if (spare.getLayerMask()) { spare.removeLayerMask(); }
      spare.setPixels({ x: 0, y: 0, width: mw, height: mh, data: block.buffer });
      spare.transform({ quad: quad, interpolation: "bilinear" });
    } }]).concat([
      { run: function () {
        spare.blendMode = blendFor("shadows");
        spare.opacity = Math.abs(st.shadows);
        spare.setLayerMask(shadowMaskBlock());
      } },
      { run: function () {
        var e = E.shadows, old = e.layer;
        old.visible = false;
        spare.visible = e.shown;
        e.layer = spare; spare = old;
        e.propsDirty = true;   // in case the slider moved meanwhile
        self.version++;
      } }
    ]).concat(colorPushSteps(a));
  }

  function contrastSignDue() {
    var e = E.contrast;
    return e.ready && e.inverted !== (st.contrast < 0);
  }
  function visibilityDue() {
    for (var i = 0; i < ORDER.length; i++) {
      var e = E[ORDER[i]];
      if (e.layer && e.ready && e.shown !== showing) { return ORDER[i]; }
    }
    return null;
  }
  function propsDue() {
    for (var i = 0; i < ORDER.length; i++) {
      var e = E[ORDER[i]];
      if (e.layer && e.ready && e.propsDirty) { return ORDER[i]; }
    }
    return null;
  }

  function rebuildPreview() {
    var out = new Uint8ClampedArray(previewBuf), selP = ctx.selProxy;
    var s = showing && gains ? st.shadows / 100 : 0;   // no gains yet: not measured
    var h = showing && gains ? st.highlights / 100 : 0;
    var ct = showing ? st.contrast / 100 : 0, br = showing ? st.brightness / 100 : 0, rgb = [0, 0, 0];
    for (var p = 0; p < pw * ph; p++) {
      var z = p * 4, m = selP ? selP[p] / 255 : 1;
      var Y = (0.299 * proxy[z] + 0.587 * proxy[z + 1] + 0.114 * proxy[z + 2]) / 255;
      var gs = 1, t = 0;
      var vmax = proxy[z] > proxy[z + 1] ? proxy[z] : proxy[z + 1]; if (proxy[z + 2] > vmax) { vmax = proxy[z + 2]; }
      var ms = m * TONE_W[vmax];   // Shadows' weight (see buildToneMask)
      if (s > 0) { var e = effectiveGain(prevGs[p], prevCap[p], s); gs = 1 + ms * (e - 1); t = ms * colorAlpha(e); }
      else if (s < 0) { gs = 1 + ms * s * (1 - 1 / effectiveGain(prevGs[p], prevCap[p], 1)); }
      var hg = h <= 0 ? 1 + m * h * (1 - prevGh[p]) : 1 + m * h * (1 / prevGh[p] - 1);
      for (var c = 0; c < 3; c++) {
        var v0 = proxy[z + c];
        // Brightness: Screen with itself (2v - v^2) or Multiply (v^2), the same step either way
        if (br !== 0) { v0 += m * br * (v0 - v0 * v0 / 255); }
        if (ct > 0) { v0 += m * ct * (255 * softLight(v0 / 255, Y) - v0); }
        else if (ct < 0) { v0 -= m * ct * (255 * softLight(v0 / 255, 1 - Y) - v0); }
        var v = v0 * gs;
        rgb[c] = v > 255 ? 255 : v;
      }
      if (t > 0) {   // the Shadows color layer (Saturation mode, alpha t)
        var Yl = 0.3 * rgb[0] + 0.59 * rgb[1] + 0.11 * rgb[2];
        for (c = 0; c < 3; c++) { rgb[c] += t * (Yl - rgb[c]); }
      }
      for (c = 0; c < 3; c++) { var w = rgb[c] * hg; out[z + c] = w > 255 ? 255 : w; }
      out[z + 3] = 255;
    }
    previewDirty = false;
  }

  // --- Interface ----------------------------------------------------------------
  // Queue the analysis: the map (from `full`, in bands of rows) if given, then the
  // gains for this Radius. When the last piece has run, step() pushes them.
  function startAnalysis(radiusValue, full) {
    analysisFor = {};
    analysis = [];
    if (full) {
      analysis.push(function () { buildMapInit(); });
      analysis.push(function () { buildToneMask(full); });
      var band = Math.max(1, Math.ceil(mh / 6));
      for (var y = 0; y < mh; y += band) {
        (function (a, b) { analysis.push(function () { buildMapRows(full, a, b); }); })(y, Math.min(mh, y + band));
      }
    }
    analysis = analysis.concat(gainSteps(radiusValue, analysisFor));
    analysisTotal = analysis.length;
    mapRadius = radiusValue;
    previewDirty = true;
  }

  self.prepare = function (input) {
    img = input.img;
    proxy = input.proxy;

    gains = null;                  // the window shows the input until they're measured
    startAnalysis(st.radius, input.full);
    // Layers are created bottom to top (ctx.newLayer stacks above my earlier ones),
    // Contrast and Sharpen filled while the window opens so their sliders are live.
    queue = [];
    if (!E.brightness.layer) { queue.push(createStep("brightness")); }
    if (!E.contrast.layer) { queue.push(createStep("contrast")); }
    if (!E.sharpen.layer) { queue.push(createStep("sharpen")); }
    queue = queue.concat(fillSteps("brightness"), fillSteps("contrast"), fillSteps("sharpen"));
    if (!E.shadows.layer) { queue.push(createStep("shadows")); }
    if (!spare) { queue.push({ run: function () { spare = ctx.newLayer(self, NAMES.shadows + " (preview)"); } }); }
    if (!CL.layer) { queue.push({ run: function () { CL.layer = ctx.newLayer(self, "Shadows color (preview)"); } }); }
    if (!E.highlights.layer) { queue.push(createStep("highlights")); }
    previewDirty = true;
  };

  self.step = function () {
    var key;
    // Opacity / blend mode: instant, so they follow a dragged slider.
    if ((key = propsDue())) { applyProps(key); self.version++; return holding ? 2 : 1; }
    if (colorDue()) { applyColor(); return holding ? 2 : 1; }
    // Analysis: one JS piece per frame (no document edit), not inside a held sequence.
    if (analysis.length && !holding && !dragging) {   // drags stay smooth
      analysis.shift()();
      if (!analysis.length) {
        if (mapRadius !== st.radius) { startAnalysis(st.radius, null); return 0; }   // moved meanwhile
        gains = analysisFor.gains;
        samplePreviewGains();
        previewDirty = true;
        queue = queue.concat(pushSteps());
      }
      return 0;
    }
    // A step sequence with the selection set aside always runs on (the shell holds it).
    if (queue.length && (!dragging || holding)) {
      var s = queue.shift();
      s.run();
      holding = !!s.hold;
      return holding ? 2 : 1;
    }
    if (dragging || queue.length) { return 0; }
    if (repushDue()) { queue = repushSteps(); return self.step(); }
    if (contrastSignDue()) {
      queue = asideSteps([{ run: function () {
        E.contrast.layer.applyFilter("patchy.filters.invert", {});
        E.contrast.inverted = !E.contrast.inverted;
        self.version++;
      } }]);
      return self.step();
    }
    if ((key = visibilityDue())) {
      E[key].layer.visible = showing; E[key].shown = showing; self.version++;
      return 1;
    }
    return 0;
  };

  // New preview size (window resized). The analysis (map, gains) doesn't depend on
  // it, nor do the layers; only the window's gains and buffers are rebuilt. If the
  // analysis is still running, its last piece samples the gains at the new size.
  self.resize = function (newProxy) {
    pw = ctx.pw; ph = ctx.ph;
    proxy = newProxy;
    prevGs = new Float32Array(pw * ph); prevCap = new Float32Array(pw * ph); prevGh = new Float32Array(pw * ph);
    previewBuf = new ArrayBuffer(pw * ph * 4);
    previewImg = { x: 0, y: 0, width: pw, height: ph, data: previewBuf };
    if (gains) { samplePreviewGains(); }
    placeSliders();
    previewDirty = true;
  };

  self.pending = function () {
    return queue.length > 0 || analysis.length > 0 || !!propsDue() || repushDue() || colorDue() || contrastSignDue() || !!visibilityDue();
  };
  self.dragging = function () { return !!dragging; };
  self.setPreview = function (on) { if (on !== showing) { showing = on; previewDirty = true; } };

  self.layers = function () {
    var out = [];
    for (var i = 0; i < ORDER.length; i++) {
      if (E[ORDER[i]].layer) { out.push(E[ORDER[i]].layer); }
      if (ORDER[i] === "shadows" && spare) { out.push(spare); }
      if (ORDER[i] === "shadows" && CL.layer) { out.push(CL.layer); }
    }
    return out;
  };

  function signed(v) { return v > 0 ? "+" + v : String(v); }
  self.summary = function () {
    var parts = [];
    if (st.shadows) { parts.push("S " + signed(st.shadows)); }
    if (st.highlights) { parts.push("H " + signed(st.highlights)); }
    if (st.contrast) { parts.push("C " + signed(st.contrast)); }
    if (st.brightness) { parts.push("B " + signed(st.brightness)); }
    if (st.sharpen) { parts.push("Sharpen " + st.sharpen); }
    return parts.join(", ");
  };
  self.isNoop = function () { return !st.shadows && !st.highlights && !st.contrast && !st.brightness && !st.sharpen; };

  // Layers left at 0 (or never filled) are removed; the rest keep their final names.
  self.finish = function (keep) {
    var kept = [];
    if (spare) { try { spare.remove(); } catch (err) {} spare = null; }
    if (CL.layer) {
      if (keep && st.shadows > 0 && CL.ready && E.shadows.ready) {
        CL.layer.name = "Shadows color";
        CL.layer.opacity = 100 * Math.min(1, (st.shadows / 100) / CL.forAmount);
        CL.layer.visible = true;
        kept.push(CL.layer);
      } else {
        try { CL.layer.remove(); } catch (err) {}
        CL.layer = null;
      }
    }
    for (var i = 0; i < ORDER.length; i++) {
      var key = ORDER[i], e = E[key];
      if (!e.layer) { continue; }
      if (keep && st[key] !== 0 && e.ready) {
        e.layer.name = NAMES[key];
        e.layer.visible = true;
        kept.push(e.layer);
      } else {
        try { e.layer.remove(); } catch (err) {}
        e.layer = null;
      }
    }
    if (keep && kept.length) {
      console.log("Shadows & Highlights applied: shadows " + st.shadows + ", highlights " + st.highlights +
                  ", radius " + st.radius + ", contrast " + st.contrast + ", brightness " + st.brightness + ", sharpen " + st.sharpen + ".");
    }
    return kept.length ? kept : null;
  };

  // --- Panel: two half-width sliders per row (user, Dec 10) -----------------------
  // Shadows | Highlights, Contrast | Brightness, Sharpen | Radius.
  // Slider rows (sldDraw): x0..x1 each; Radius's box shows its scale and isn't typed into.
  var SLIDERS = [
    { key: "shadows", label: "Shadows", row: 0, col: 0 },
    { key: "highlights", label: "Highlights", row: 0, col: 1 },
    { key: "contrast", label: "Contrast", row: 1, col: 0 },
    { key: "brightness", label: "Brightness", row: 1, col: 1 },
    { key: "sharpen", label: "Sharpen", row: 2, col: 0 },
    { key: "radius", label: "Radius", row: 2, col: 1 }
  ];
  function placeSliders() {   // spans from L (again after a resize)
    var spanX = L.sx0, halfW = Math.floor((L.x1 - spanX - 24) / 2);
    for (var k = 0; k < SLIDERS.length; k++) {
      var s = SLIDERS[k];
      s.x0 = s.col ? spanX + halfW + 24 : spanX;
      s.x1 = s.col ? L.x1 : spanX + halfW;
    }
  }
  placeSliders();

  function sliderAt(x, y) {
    for (var k = 0; k < SLIDERS.length; k++) {
      var s = SLIDERS[k];
      if (sldHit(x, y, L.rowY + s.row * L.ROW, s.x0, s.x1)) { return s; }
    }
    return null;
  }
  function boxAt(x, y) {
    for (var k = 0; k < SLIDERS.length; k++) {
      var s = SLIDERS[k];
      if (s.key !== "radius" && sldBoxHit(x, y, L.rowY + s.row * L.ROW, s.x0, s.x1)) { return s; }
    }
    return null;
  }

  function setValue(key, v) {
    var lo = SIGNED[key] ? -100 : 0;
    v = Math.max(lo, Math.min(100, Math.round(v)));
    if (v === st[key]) { return; }
    st[key] = v;
    previewDirty = true;
    if (E[key]) { E[key].propsDirty = true; }   // opacity / blend mode, next step
  }

  function valueAt(s, x) { return sldValueAt(x, s.x0, s.x1, SIGNED[s.key] ? -100 : 0, 100); }

  function release() {
    if (dragging && dragging.key === "radius" && st.radius !== mapRadius) { startAnalysis(st.radius, null); }
    dragging = null;
  }

  self.mouseDown = function (x, y) {
    var b = boxAt(x, y);
    if (b) { sldStart("sh-" + b.key, st[b.key], function (v) { setValue(b.key, v); return st[b.key]; }); return true; }
    var s = sliderAt(x, y);
    if (!s) { return false; }
    dragging = s;
    setValue(s.key, valueAt(s, x));
    return true;
  };
  self.mouseMove = function (x) { if (dragging) { setValue(dragging.key, valueAt(dragging, x)); } };
  self.mouseUp = function () { release(); };

  // Left/Right Shadows, Down/Up Highlights (as in the standalone script).
  self.key = function (k) {
    if (k === "Left" || k === "Right") { setValue("shadows", st.shadows + (k === "Right" ? 5 : -5)); }
    else if (k === "Up" || k === "Down") { setValue("highlights", st.highlights + (k === "Up" ? 5 : -5)); }
    else { return false; }
    return true;
  };

  self.draw = function (g) {
    if (previewDirty) { rebuildPreview(); }
    UI.drawPreview(g, L, previewImg);
    var note = analysis.length ?
        (gains ? "Updating for the new Radius... " : "Measuring the brightness... ") +
        Math.round(100 * (analysisTotal - analysis.length) / Math.max(1, analysisTotal)) + " %" :
      queue.length ? "Updating the image..." :
      sel ? "Using your selection." :
      st.sharpen > 0 ? "Sharpening shows on the main image, not in this preview." :
      "Shadows brightens dark areas, Highlights recovers bright ones (arrow keys).";
    UI.note(g, L, note, false);
    for (var k = 0; k < SLIDERS.length; k++) {
      var s = SLIDERS[k], y = L.rowY + s.row * L.ROW, v = st[s.key], sg = !!SIGNED[s.key];
      sldDraw(g, "sh-" + s.key, s.label, y, s.x0, s.x1, v, sg ? -100 : 0, 100,
              { fromZero: sg, tick: sg ? 0 : undefined,
                text: s.key === "radius" ? "x" + radiusScale(v).toFixed(2) : sg ? signed(v) : String(v) });
    }
  };

  return self;
}});

// ===========================================================================
// Tool: Punchy Tone
// Develop filter contrast/highlights/shadows, then a Brightness/Contrast stretch that
// puts black/white back at 0/255 (measured per strength on a 256 x 1 ramp helper)
// plus the reference look's whites/blacks. Strength 0-100 (100 = 150 % of the reference look, 67 = the reference look).
// ===========================================================================

SUITE_TOOLS.push({ id: "allhard", name: "Punchy Tone", make: function (ctx) {
  var DEFAULTS = { strength: 20 };   // user's choice: 30 % of the reference look (standalone: 67 = the reference look)
  var MAX_STRENGTH = 100, STRENGTH_SCALE = 1.5;   // slider 100 = 150 % of the reference look (Dec 8; was 0-150 %)
  // The reference look's values (local adjustment, Amount 1, shown x100).
  var LOOK = { contrast: 35, highlights: -25, shadows: 30, whites: 25, blacks: -15 };
  // Patchy's Highlights/Shadows are global curves: scaled down (see all-hard.js).
  var HIGHLIGHTS_SHADOWS_SCALE = 1 / 3;
  // Whites/Blacks: levels (0..255) the white/black input point moves per step.
  var LEVELS_PER_STEP = 0.3;

  var doc = ctx.doc, pw = ctx.pw, ph = ctx.ph, L = ctx.L;

  function developParams(strength) {
    var s = strength * STRENGTH_SCALE / 100, hs = s * HIGHLIGHTS_SHADOWS_SCALE;
    return {
      contrast: Math.round(LOOK.contrast * s),
      highlights: Math.round(LOOK.highlights * hs),
      shadows: Math.round(LOOK.shadows * hs)
    };
  }

  // Develop filter, then Brightness/Contrast (exactly out = (in - 128)(1 + c/100) + 128 + b)
  // mapping the black point lo to 0 and the white point hi to 255.
  function applyAllHard(layer, strength, ends) {
    var s = strength * STRENGTH_SCALE / 100;
    if (s <= 0) { return; }
    layer.applyCameraRawFilter(developParams(strength));
    var lo = ends[0] - LOOK.blacks * s * LEVELS_PER_STEP;
    var hi = ends[1] - LOOK.whites * s * LEVELS_PER_STEP;
    var k = 255 / (hi - lo);
    var contrast = (k - 1) * 100;
    var brightness = -128 - (lo - 128) * k;
    if (Math.abs(contrast) > 0.05 || Math.abs(brightness) > 0.05) {
      layer.applyFilter("patchy.filters.brightness_contrast", { brightness: brightness, contrast: contrast });
    }
  }

  // --- State ------------------------------------------------------------------
  var st = { strength: DEFAULTS.strength };
  var img = null, proxy = null, proxyImg = null;
  var result = null, thumb = null, ramp = null;
  var endsCache = {};          // strength -> [black, white] after the develop filter (doc-independent)
  var canvasDirty = false, lastCanvas = 0;
  var thumbFixed = null, thumbStrength = -1, previewDirty = true;
  var showing = true, layerShown = false;   // Preview checkbox; what the layer shows now
  var comparing = false;                    // mouse held on the preview: show the input
  var dragging = false;
  var previewBuf = new ArrayBuffer(pw * ph * 4);
  var previewImg = { x: 0, y: 0, width: pw, height: ph, data: previewBuf };
  var rampBuf = new ArrayBuffer(256 * 4);
  (function () {
    var u = new Uint8ClampedArray(rampBuf);
    for (var i = 0; i < 256; i++) { u[i * 4] = u[i * 4 + 1] = u[i * 4 + 2] = i; u[i * 4 + 3] = 255; }
  })();

  var self = { version: 0 };

  function endsKnown() { return st.strength <= 0 || !!endsCache[st.strength]; }
  function ends() { return st.strength <= 0 ? [0, 255] : endsCache[st.strength]; }

  // One step on the ramp helper (the selection set aside: it sits at the corner).
  function measureEnds(strength) {
    if (ctx.savedSelection) { doc.selection.deselect(); }
    ramp.setPixels({ x: 0, y: 0, width: 256, height: 1, data: rampBuf });
    ramp.applyCameraRawFilter(developParams(strength));
    var u = new Uint8Array(ramp.getPixels().data);
    if (ctx.savedSelection) { doc.selection.setMask(ctx.savedSelection); }
    var e = [u[0], u[255 * 4]];
    if (e[1] - e[0] < 64) { e = [0, 255]; }   // never stretch wildly
    endsCache[strength] = e;
  }

  // The selection stays active, so the filters clip to it (as in all-hard.js).
  function updateCanvas() {
    result.setPixels(img);
    applyAllHard(result, st.strength, ends());
    if (layerShown !== showing) { result.visible = showing; layerShown = showing; }
    canvasDirty = false;
    lastCanvas = Date.now();
    self.version++;
  }

  function updateThumb() {
    if (ctx.savedSelection) { doc.selection.deselect(); }
    thumb.setPixels(proxyImg);
    applyAllHard(thumb, st.strength, ends());
    if (ctx.savedSelection) { doc.selection.setMask(ctx.savedSelection); }
    thumbFixed = new Uint8Array(thumb.getPixels().data);
    thumbStrength = st.strength;
    previewDirty = true;
  }

  function rebuildPreview() {
    var out = new Uint8ClampedArray(previewBuf), sel = ctx.selProxy;
    out.set(proxy);
    var fix = thumbFixed && showing && !comparing;
    for (var p = 0; p < pw * ph; p++) {
      var z = p * 4;
      if (fix) {
        var m = sel ? sel[p] / 255 : 1;
        if (m > 0) {
          out[z] += (thumbFixed[z] - out[z]) * m;
          out[z + 1] += (thumbFixed[z + 1] - out[z + 1]) * m;
          out[z + 2] += (thumbFixed[z + 2] - out[z + 2]) * m;
        }
      }
      out[z + 3] = 255;
    }
    previewDirty = false;
  }

  // --- Tool interface -----------------------------------------------------------
  self.prepare = function (input) {
    img = input.img;
    proxy = input.proxy;
    var pb = new ArrayBuffer(pw * ph * 4);
    new Uint8ClampedArray(pb).set(proxy);
    proxyImg = { x: 0, y: 0, width: pw, height: ph, data: pb };
    canvasDirty = true;
    thumbStrength = -1;
    thumbFixed = null;
    previewDirty = true;
  };

  // New preview size (window resized): the proxy-size buffers again; the helper is
  // re-filtered at the new size by the next step(). The canvas result is unchanged.
  self.resize = function (newProxy) {
    pw = ctx.pw; ph = ctx.ph;
    proxy = newProxy;
    var pb = new ArrayBuffer(pw * ph * 4);
    new Uint8ClampedArray(pb).set(proxy);
    proxyImg = { x: 0, y: 0, width: pw, height: ph, data: pb };
    previewBuf = new ArrayBuffer(pw * ph * 4);
    previewImg = { x: 0, y: 0, width: pw, height: ph, data: previewBuf };
    thumbStrength = -1;
    thumbFixed = null;
    previewDirty = true;
  };

  self.step = function () {
    if (!result) { result = ctx.newLayer(self, "Punchy Tone (preview)"); return 1; }
    if (!thumb) {
      thumb = doc.addLayer("Punchy Tone (helper)");
      thumb.visible = false;
      doc.activeLayer = ctx.src;
      return 1;
    }
    if (!ramp) {
      ramp = doc.addLayer("Punchy Tone (ramp helper)");
      ramp.visible = false;
      doc.activeLayer = ctx.src;
      return 1;
    }
    if (!endsKnown()) { measureEnds(st.strength); return 1; }   // tiny helper
    if (dragging) {   // Develop filter + B/C take ~0.15 s on 24 MP: live, every 150 ms
      if (canvasDirty && Date.now() - lastCanvas > 150) { updateCanvas(); return 1; }
      if (thumbStrength !== st.strength) { updateThumb(); return 1; }
      return 0;
    }
    if (canvasDirty) { updateCanvas(); return 1; }
    if (thumbStrength !== st.strength) { updateThumb(); return 1; }
    if (visibilityDue()) { result.visible = showing; layerShown = showing; return 1; }
    return 0;
  };

  function visibilityDue() { return !!result && !canvasDirty && layerShown !== showing; }

  self.setPreview = function (on) { if (on !== showing) { showing = on; previewDirty = true; } };

  self.pending = function () {
    return !result || !thumb || !ramp || !endsKnown() || canvasDirty || visibilityDue();
  };
  self.dragging = function () { return dragging; };
  self.layers = function () { return result ? [result] : []; };
  self.summary = function () { return "Strength " + st.strength; };
  self.isNoop = function () { return st.strength === 0; };

  self.finish = function (keep) {
    if (thumb) { try { thumb.remove(); } catch (e) {} thumb = null; }
    if (ramp) { try { ramp.remove(); } catch (e1) {} ramp = null; }
    if (!result) { return null; }
    if (keep && !self.isNoop()) {
      result.name = "Punchy Tone";
      result.visible = true;
      console.log("Punchy Tone applied: " + self.summary() + ".");
      return result;
    }
    try { result.remove(); } catch (e2) {}
    result = null;
    return null;
  };

  // --- Panel ------------------------------------------------------------------
  function setStrength(v) {
    v = Math.max(0, Math.min(MAX_STRENGTH, Math.round(v)));
    if (v === st.strength) { return; }
    st.strength = v;
    canvasDirty = true;
    previewDirty = true;
  }
  function sliderStrength(x) { return clamp01((x - L.trackX) / L.trackW) * MAX_STRENGTH; }

  self.mouseDown = function (x, y) {
    if (UI.boxHit(L, 0, x, y)) { UI.editSlider(0, st.strength, function (v) { setStrength(v); return st.strength; }); return true; }
    if (UI.sliderHit(L, 0, x, y)) { dragging = true; setStrength(sliderStrength(x)); return true; }
    if (UI.previewHit(L, x, y)) { comparing = true; previewDirty = true; return true; }
    return false;
  };
  self.mouseMove = function (x) { if (dragging) { setStrength(sliderStrength(x)); } };
  self.mouseUp = function () {
    dragging = false;
    if (comparing) { comparing = false; previewDirty = true; }
  };

  self.key = function (k) {
    if (k === "Left" || k === "Right") { setStrength(st.strength + (k === "Right" ? 5 : -5)); return true; }
    return false;
  };

  self.draw = function (g) {
    if (previewDirty) { rebuildPreview(); }
    UI.drawPreview(g, L, previewImg);
    UI.note(g, L, comparing ? "Input (release to see the result)" :
      (ctx.savedSelection ? "Selection only.  " : "") +
      "Hold the mouse on the preview to compare.  Left/Right strength.", false);
    // Strength slider, 0-100, with a tick at the reference look's own value (67).
    UI.drawSlider(g, L, 0, "Strength", st.strength, { max: MAX_STRENGTH, tick: Math.round(100 / STRENGTH_SCALE) });
  };

  return self;
}});

// ===========================================================================
// Tool: Strong Clarity
// High Pass (gray, doubled) of the input in Overlay mode; opacity = Strength.
// ===========================================================================

SUITE_TOOLS.push({ id: "clarity", name: "Strong Clarity", make: function (ctx) {
  var DEFAULTS = { strength: 10 };   // the reference look's +50 was too strong as a start

  var doc = ctx.doc, W = ctx.W, H = ctx.H, pw = ctx.pw, ph = ctx.ph, L = ctx.L;
  var bigRadius = Math.max(4, Math.round(Math.max(W, H) / 80));
  var smallRadius = Math.max(1, Math.round(bigRadius / ctx.scale));

  function detailInJS(p) {
    var n = pw * ph, lum = new Float32Array(n), blur = new Float32Array(n), i;
    for (i = 0; i < n; i++) { lum[i] = 0.299 * p[i * 4] + 0.587 * p[i * 4 + 1] + 0.114 * p[i * 4 + 2]; }
    blur.set(lum);
    var r = Math.max(1, Math.round(smallRadius * 0.9));
    boxBlur(blur, pw, ph, r); boxBlur(blur, pw, ph, r); boxBlur(blur, pw, ph, r);
    var out = new Uint8ClampedArray(n);
    for (i = 0; i < n; i++) { out[i] = 128 + 2 * (lum[i] - blur[i]); }
    return out;
  }

  function overlay(b, s) { return b < 128 ? 2 * b * s / 255 : 255 - 2 * (255 - b) * (255 - s) / 255; }

  var st = { strength: DEFAULTS.strength };
  var img = null, proxy = null, detailProxy = null;
  var result = null;
  var queue = [];            // pending build steps: {run, hold}
  var built = false, maskDirty = false, opacityDirty = false;
  var prot = makeProtection(ctx, "Clarity picker");
  var dragging = false, previewDirty = true;
  var showing = true, layerShown = false;   // Preview checkbox; what the layer shows now
  var previewBuf = new ArrayBuffer(pw * ph * 4);
  var previewImg = { x: 0, y: 0, width: pw, height: ph, data: previewBuf };
  var self = { version: 0 };

  // Build (or rebuild from a new input) the detail layer, one edit per step.
  // The layer stays hidden until the last step; the selection is set aside while
  // the filters run (they would clip to it) and the steps in between hold the
  // queue (step returns 2) so no other tool edits without it.
  function buildSteps() {
    var sel = !!ctx.savedSelection;
    return [
      { run: function () { if (!result) { result = ctx.newLayer(self, "Strong Clarity (preview)"); } else { result.visible = false; } layerShown = false; } },
      { run: function () { result.setPixels(img); } },
      { run: function () { if (sel) { doc.selection.deselect(); } }, hold: true },
      { run: function () { result.applyFilter("patchy.filters.high_pass", { radius: bigRadius }); }, hold: true },
      { run: function () { result.applyCameraRawFilter({ saturation: -100 }); }, hold: true },
      { run: function () { result.applyFilter("patchy.filters.brightness_contrast", { brightness: 0, contrast: 100 }); }, hold: sel },
      { run: function () { if (sel) { doc.selection.setMask(ctx.savedSelection); } } },
      { run: function () { result.blendMode = "overlay"; result.opacity = st.strength; opacityDirty = false; } },
      { run: function () { if (ctx.selFull || prot.objs.length) { pushMask(); } } },
      { run: function () { result.visible = showing; layerShown = showing; built = true; self.version++; } }
    ];
  }

  function pushMask() {
    var mask;
    if (ctx.selFull) { mask = new Uint8Array(ctx.selFull); }
    else { mask = new Uint8Array(W * H); mask.fill(255); }
    prot.cutInto(mask);
    result.setLayerMask({ x: 0, y: 0, width: W, height: H, data: mask.buffer, defaultColor: 0 });
    maskDirty = false;
    self.version++;
  }

  function rebuildPreview() {
    var out = new Uint8ClampedArray(previewBuf), sel = ctx.selProxy, pp = prot.proxy;
    var op = showing ? st.strength / 100 : 0;
    for (var p = 0; p < pw * ph; p++) {
      var z = p * 4, m = op * (sel ? sel[p] / 255 : 1) * (1 - pp[p] / 255), s = detailProxy[p];
      for (var c = 0; c < 3; c++) {
        var b = proxy[z + c];
        out[z + c] = b + (overlay(b, s) - b) * m;
      }
      out[z + 3] = 255;
    }
    prot.tint(out);
    previewDirty = false;
  }

  self.prepare = function (input) {
    img = input.img;
    proxy = input.proxy;
    detailProxy = detailInJS(proxy);
    prot.setSource(input.full);
    built = false;
    queue = buildSteps();
    previewDirty = true;
  };

  self.step = function () {
    if (queue.length) {
      var s = queue.shift();
      s.run();
      return s.hold ? 2 : 1;
    }
    if (opacityDirty) { result.opacity = st.strength; opacityDirty = false; self.version++; return 1; }
    if (dragging) { return 0; }
    if (prot.due()) { prot.run(); maskDirty = true; previewDirty = true; return 1; }
    if (maskDirty) { pushMask(); return 1; }
    if (visibilityDue()) { result.visible = showing; layerShown = showing; return 1; }
    return 0;
  };

  function visibilityDue() { return built && !queue.length && layerShown !== showing; }
  self.setPreview = function (on) { if (on !== showing) { showing = on; previewDirty = true; } };

  self.pending = function () { return queue.length > 0 || opacityDirty || maskDirty || !!prot.pending || visibilityDue(); };
  self.dragging = function () { return dragging; };
  self.layers = function () { return result ? [result] : []; };
  self.summary = function () {
    return "Strength " + st.strength + (prot.objs.length ? ", " + prot.objs.length + " protected" : "");
  };
  self.isNoop = function () { return st.strength === 0; };

  self.finish = function (keep) {
    if (!result) { return null; }
    if (keep && !self.isNoop()) {
      result.name = "Strong Clarity";
      result.visible = true;
      console.log("Strong Clarity applied: " + self.summary() + ".");
      return result;
    }
    try { result.remove(); } catch (e) {}
    result = null;
    return null;
  };

  // --- Panel ------------------------------------------------------------------
  var clearBtn;
  function placeControls() {
    clearBtn = { x: L.x0 + L.PAD, y: L.rowY + L.ROW + 1, w: 118, h: 26, label: "Clear protected" };
  }
  placeControls();

  // Window resized (ctx.pw/ph/scale/selProxy and L already new): the preview's
  // detail is recomputed at the new size; the layer is untouched.
  self.resize = function (newProxy) {
    pw = ctx.pw; ph = ctx.ph;
    smallRadius = Math.max(1, Math.round(bigRadius / ctx.scale));
    proxy = newProxy;
    if (proxy) { detailProxy = detailInJS(proxy); }
    previewBuf = new ArrayBuffer(pw * ph * 4);
    previewImg = { x: 0, y: 0, width: pw, height: ph, data: previewBuf };
    prot.resize();
    placeControls();
    previewDirty = true;
  };

  // Opacity is instant on the main image, so it follows the slider every frame.
  function setStrength(v) {
    v = Math.max(0, Math.min(100, Math.round(v)));
    if (v === st.strength) { return; }
    st.strength = v;
    if (built || queue.length < 3) { opacityDirty = true; }   // the build sets it otherwise
    previewDirty = true;
  }

  self.mouseDown = function (x, y) {
    if (UI.boxHit(L, 0, x, y)) { UI.editSlider(0, st.strength, function (v) { setStrength(v); return st.strength; }); return true; }
    if (UI.sliderHit(L, 0, x, y)) { dragging = true; setStrength(UI.sliderValue(L, x)); return true; }
    if (prot.objs.length && UI.inside(x, y, clearBtn)) {
      if (prot.clear()) { maskDirty = true; previewDirty = true; }
      return true;
    }
    var hit = UI.previewHit(L, x, y);
    if (hit) { prot.click(hit.px, hit.py); return true; }
    return false;
  };
  self.mouseMove = function (x) { if (dragging) { setStrength(UI.sliderValue(L, x)); } };
  self.mouseUp = function () { dragging = false; };

  self.key = function (k) {
    if (k === "C") { if (prot.clear()) { maskDirty = true; previewDirty = true; } }
    else if (k === "Left" || k === "Right") { setStrength(st.strength + (k === "Right" ? 5 : -5)); }
    else { return false; }
    return true;
  };

  self.draw = function (g) {
    if (previewDirty) { rebuildPreview(); }
    UI.drawPreview(g, L, previewImg);
    UI.note(g, L, prot.note(ctx.savedSelection ?
      "Using your selection. Click your subject in the preview to keep it out of the effect." :
      "Click your subject in the preview to keep it out of the effect (background only)."), false);
    UI.drawSlider(g, L, 0, "Strength", st.strength);
    if (prot.objs.length) { UI.drawButton(g, clearBtn, false, UI.inside(ctx.mouse.x, ctx.mouse.y, clearBtn)); }
  };

  return self;
}});

// ===========================================================================
// Tool: Subject Boost
// Subject boost: a little exposure, clarity and texture on
// the subjects you click (Object Selection). One layer masked to the subjects,
// built for the current Strength (0-100, 50 = the reference look, 100 = twice the reference look).
// Dec 10: it was built once at twice the reference look with Strength as opacity, but the
// exposure and the 2x clarity clip at bright/dark edges before the opacity halves
// them, so 50 wasn't the reference look (a group photo: 14 % of pixels > 3 levels off,
// top 1 % 16+). Now opacity follows the slider while it moves (Strength / built
// Strength) and on release the layer is rebuilt for the new Strength, into a hidden
// spare that then swaps with the shown one (no flash).
// ===========================================================================

SUITE_TOOLS.push({ id: "pop", name: "Subject Boost", make: function (ctx) {
  var DEFAULTS = { strength: 50 };   // 0-100 = opacity (Dec 8; was 0-200)
  var LOOK = { exposure: 0.0825, clarityAmount: 40, textureAmount: 30 };   // see subject-pop.js
  var STRENGTH_MAX = 200, K = STRENGTH_MAX / 100, SLIDER_MAX = 100;
  function looks(strength) { return strength * K / 100; }   // Strength -> times the reference look

  var doc = ctx.doc, W = ctx.W, H = ctx.H, pw = ctx.pw, ph = ctx.ph, L = ctx.L;
  var LONG = Math.max(W, H);
  var RADII = { clarity: Math.max(4, Math.round(LONG / 80)),
                texture: Math.max(1, Math.round(LONG / 1500 * 10) / 10) };

  // sRGB -> linear, for the exposure in the window preview.
  var TO_LIN = new Float32Array(256);
  for (var i0 = 0; i0 < 256; i0++) {
    var c0 = i0 / 255;
    TO_LIN[i0] = c0 <= 0.04045 ? c0 / 12.92 : Math.pow((c0 + 0.055) / 1.055, 2.4);
  }
  function toSrgb(l) {
    l = l < 0 ? 0 : (l > 1 ? 1 : l);
    return 255 * (l <= 0.0031308 ? l * 12.92 : 1.055 * Math.pow(l, 1 / 2.4) - 0.055);
  }

  // Clarity detail at preview size: luminance minus its blur (texture's radius is
  // under a preview pixel, so the preview leaves it out).
  function detailInJS(p) {
    var n = pw * ph, lum = new Float32Array(n), blur = new Float32Array(n), i;
    for (i = 0; i < n; i++) { lum[i] = 0.299 * p[i * 4] + 0.587 * p[i * 4 + 1] + 0.114 * p[i * 4 + 2]; }
    blur.set(lum);
    var r = Math.max(1, Math.round(RADII.clarity / ctx.scale * 0.9));
    boxBlur(blur, pw, ph, r); boxBlur(blur, pw, ph, r); boxBlur(blur, pw, ph, r);
    for (i = 0; i < n; i++) { lum[i] -= blur[i]; }
    return lum;
  }

  var st = { strength: DEFAULTS.strength, showMask: false };
  var img = null, proxy = null, detailProxy = null;
  var result = null, spare = null;
  var builtFor = 0;          // Strength the shown layer was built for (0: not built)
  var queue = [];            // pending build steps: {run, hold}
  var built = false, maskDirty = false, opacityDirty = false;
  var subj = makeProtection(ctx, "Subject picker", { soft: true, words: {
    added: "Subject added. Click it again to remove it.",
    removed: "Subject removed.",
    cleared: "Subjects cleared.",
    finding: "Finding the subject...",
    count: function (n) { return n + " subject" + (n > 1 ? "s" : ""); }
  }});
  var dragging = false, previewDirty = true;
  var showing = true, layerShown = false;   // Preview checkbox; what the layer shows now
  var previewBuf = new ArrayBuffer(pw * ph * 4);
  var previewImg = { x: 0, y: 0, width: pw, height: ph, data: previewBuf };
  var self = { version: 0 };

  // Build (or rebuild from a new input) the effect layer, one edit per step; the
  // layer stays hidden until the last one, and the selection is set aside while
  // the filters run (they would clip to it; the layer mask carries it instead).
  function buildFor() { return st.strength > 0 ? st.strength : DEFAULTS.strength; }
  function layerOpacity() { return builtFor ? Math.min(100, 100 * st.strength / builtFor) : 0; }
  // The effect for Strength `strength` on layer `l()` (a getter: the layer may be
  // created by the first step), filters with the selection set aside.
  function filterSteps(l, strength) {
    var sel = !!ctx.savedSelection, k = looks(strength);
    return [
      { run: function () { l().setPixels(img); } },
      { run: function () { if (sel) { doc.selection.deselect(); } }, hold: true },
      { run: function () { l().applyCameraRawFilter({ exposure: LOOK.exposure * k }); }, hold: true },
      { run: function () {
        l().applyFilter("patchy.filters.unsharp_mask",
                        { radius: RADII.clarity, amount: Math.round(LOOK.clarityAmount * k), threshold: 0 });
      }, hold: true },
      { run: function () {
        l().applyFilter("patchy.filters.unsharp_mask",
                        { radius: RADII.texture, amount: Math.round(LOOK.textureAmount * k), threshold: 0 });
      }, hold: sel },
      { run: function () { if (sel) { doc.selection.setMask(ctx.savedSelection); } } }
    ];
  }
  function buildSteps() {
    var b = buildFor();
    return [
      { run: function () { if (!result) { result = ctx.newLayer(self, "Subject Boost (preview)"); } else { result.visible = false; } layerShown = false; } }
    ].concat(filterSteps(function () { return result; }, b), [
      { run: function () { builtFor = b; result.opacity = layerOpacity(); opacityDirty = false; } },
      { run: function () { pushMask(result); } },
      { run: function () { result.visible = showing; layerShown = showing; built = true; self.version++; } }
    ]);
  }
  // Rebuilt for a new Strength: into the hidden spare, then the two swap.
  function rebuildDue() { return built && !queue.length && st.strength > 0 && builtFor !== st.strength; }
  function rebuildSteps() {
    var b = st.strength;
    return [
      { run: function () { if (!spare) { spare = ctx.newLayer(self, "Subject Boost (preview)"); } } }
    ].concat(filterSteps(function () { return spare; }, b), [
      { run: function () { pushMask(spare); spare.opacity = Math.min(100, 100 * st.strength / b); } },
      { run: function () {
        var old = result;
        old.visible = false;
        spare.visible = layerShown;
        result = spare; spare = old;
        builtFor = b;
        opacityDirty = true;   // if the slider moved meanwhile
        maskDirty = true;      // if a subject was clicked meanwhile
        self.version++;
      } }
    ]);
  }

  // The subjects' union (times the selection) as the layer mask; only their
  // bounding box is sent, the rest is black.
  function pushMask(layer) {
    var objs = subj.objs;
    maskDirty = false;
    self.version++;
    if (!objs.length) {
      layer.setLayerMask({ x: 0, y: 0, width: 1, height: 1, data: new Uint8Array(1).buffer, defaultColor: 0 });
      return;
    }
    var x0 = Infinity, y0 = Infinity, x1 = -Infinity, y1 = -Infinity, k;
    for (k = 0; k < objs.length; k++) {
      x0 = Math.min(x0, objs[k].x); y0 = Math.min(y0, objs[k].y);
      x1 = Math.max(x1, objs[k].x + objs[k].w); y1 = Math.max(y1, objs[k].y + objs[k].h);
    }
    var bw = x1 - x0, bh = y1 - y0, mask = new Uint8Array(bw * bh);
    for (k = 0; k < objs.length; k++) {
      var o = objs[k];
      for (var by = 0; by < o.h; by++) {
        var ro = (o.y - y0 + by) * bw + (o.x - x0), so = by * o.w;
        if (objs.length === 1) { mask.set(o.data.subarray(so, so + o.w), ro); continue; }
        for (var bx = 0; bx < o.w; bx++) {
          var v = o.data[so + bx];
          if (v > mask[ro + bx]) { mask[ro + bx] = v; }
        }
      }
    }
    var sf = ctx.selFull;
    if (sf) {
      for (var y = 0; y < bh; y++) {
        var mo = y * bw, fo = (y0 + y) * W + x0;
        for (var x = 0; x < bw; x++) {
          if (mask[mo + x]) { mask[mo + x] = mask[mo + x] * sf[fo + x] / 255; }
        }
      }
    }
    layer.setLayerMask({ x: x0, y: y0, width: bw, height: bh, data: mask.buffer, defaultColor: 0 });
  }

  function rebuildPreview() {
    var out = new Uint8ClampedArray(previewBuf), sel = ctx.selProxy, sp = subj.proxy;
    var t = showing ? st.strength * K / 100 : 0;   // in reference looks
    var gain = Math.pow(2, LOOK.exposure * t), amt = LOOK.clarityAmount / 100 * t;
    var expLut = new Uint8ClampedArray(256);
    for (var v = 0; v < 256; v++) { expLut[v] = toSrgb(TO_LIN[v] * gain) + 0.5; }
    for (var p = 0; p < pw * ph; p++) {
      var z = p * 4, m = sp[p] / 255 * (sel ? sel[p] / 255 : 1), add = detailProxy[p] * amt;
      for (var c = 0; c < 3; c++) {
        var b = proxy[z + c];
        out[z + c] = b + (expLut[b] + add - b) * m;
      }
      if (st.showMask && sp[p]) {     // tint the subjects blue
        var pt = sp[p] / 255 * 0.45;
        out[z] = out[z] * (1 - pt) + 60 * pt;
        out[z + 1] = out[z + 1] * (1 - pt) + 140 * pt;
        out[z + 2] = out[z + 2] * (1 - pt) + 255 * pt;
      }
      out[z + 3] = 255;
    }
    previewDirty = false;
  }

  // A new input (a tool above changed): the effect is rebuilt from it; the picked
  // subjects stay (Object Selection ran on the photo, which hasn't moved).
  self.prepare = function (input) {
    img = input.img;
    proxy = input.proxy;
    detailProxy = detailInJS(proxy);
    subj.setSource(input.full);
    built = false;
    queue = buildSteps();
    previewDirty = true;
  };

  self.step = function () {
    if (queue.length) {
      var s = queue.shift();
      s.run();
      return s.hold ? 2 : 1;
    }
    if (opacityDirty) { result.opacity = layerOpacity(); opacityDirty = false; self.version++; return 1; }
    if (dragging) { return 0; }
    if (subj.due()) { subj.run(); maskDirty = true; previewDirty = true; return 1; }
    if (maskDirty) { pushMask(result); return 1; }
    if (rebuildDue() && subj.objs.length) { queue = rebuildSteps(); return self.step(); }
    if (visibilityDue()) { result.visible = showing; layerShown = showing; return 1; }
    return 0;
  };

  function visibilityDue() { return built && !queue.length && layerShown !== showing; }
  self.setPreview = function (on) { if (on !== showing) { showing = on; previewDirty = true; } };

  self.pending = function () {
    return queue.length > 0 || opacityDirty || maskDirty || !!subj.pending || visibilityDue() ||
           (rebuildDue() && subj.objs.length > 0);
  };
  self.dragging = function () { return dragging; };
  self.layers = function () { var out = result ? [result] : []; if (spare) { out.push(spare); } return out; };
  self.summary = function () {
    var n = subj.objs.length;
    return n ? "Strength " + st.strength + ", " + n + " subject" + (n > 1 ? "s" : "") : "No subject";
  };
  self.isNoop = function () { return st.strength === 0 || !subj.objs.length; };

  self.finish = function (keep) {
    if (spare) { try { spare.remove(); } catch (e) {} spare = null; }
    if (!result) { return null; }
    if (keep && !self.isNoop()) {
      result.name = "Subject Boost";
      result.visible = true;
      console.log("Subject Boost applied: " + self.summary() + ".");
      return result;
    }
    try { result.remove(); } catch (e) {}
    result = null;
    return null;
  };

  // --- Panel ------------------------------------------------------------------
  var clearBtn, maskCheck;
  function placeControls() {
    clearBtn = { x: L.x0 + L.PAD + 150, y: L.rowY + L.ROW + 1, w: 110, h: 26, label: "Clear subjects" };
    maskCheck = UI.checkRect(L, 1, L.x0 + L.PAD);
  }
  placeControls();

  // Window resized (ctx.pw/ph/scale/selProxy and L already new): the preview's
  // detail and the subjects' proxy mask are redone at the new size; the layer and
  // its mask (full size) are untouched.
  self.resize = function (newProxy) {
    pw = ctx.pw; ph = ctx.ph;
    proxy = newProxy;
    if (proxy) { detailProxy = detailInJS(proxy); }
    previewBuf = new ArrayBuffer(pw * ph * 4);
    previewImg = { x: 0, y: 0, width: pw, height: ph, data: previewBuf };
    subj.resize();
    placeControls();
    previewDirty = true;
  };

  // Opacity is instant on the main image, so it follows the slider every frame.
  function setStrength(v) {
    v = Math.max(0, Math.min(SLIDER_MAX, Math.round(v)));
    if (v === st.strength) { return; }
    st.strength = v;
    if (built || queue.length < 3) { opacityDirty = true; }   // the build sets it otherwise
    previewDirty = true;
  }
  function sliderStrength(x) { return clamp01((x - L.trackX) / L.trackW) * SLIDER_MAX; }
  function clearSubjects() { if (subj.clear()) { maskDirty = true; previewDirty = true; } }

  self.mouseDown = function (x, y) {
    if (UI.boxHit(L, 0, x, y)) { UI.editSlider(0, st.strength, function (v) { setStrength(v); return st.strength; }); return true; }
    if (UI.sliderHit(L, 0, x, y)) { dragging = true; setStrength(sliderStrength(x)); return true; }
    if (UI.inside(x, y, maskCheck)) { st.showMask = !st.showMask; previewDirty = true; return true; }
    if (subj.objs.length && UI.inside(x, y, clearBtn)) { clearSubjects(); return true; }
    var hit = UI.previewHit(L, x, y);
    if (hit) { subj.click(hit.px, hit.py); return true; }
    return false;
  };
  self.mouseMove = function (x) { if (dragging) { setStrength(sliderStrength(x)); } };
  self.mouseUp = function () { dragging = false; };

  self.key = function (k) {
    if (k === "C") { clearSubjects(); }
    else if (k === "M") { st.showMask = !st.showMask; previewDirty = true; }
    else if (k === "Left" || k === "Right") { setStrength(st.strength + (k === "Right" ? 5 : -5)); }
    else { return false; }
    return true;
  };

  self.draw = function (g) {
    if (previewDirty) { rebuildPreview(); }
    UI.drawPreview(g, L, previewImg);
    UI.note(g, L, subj.note("Click each subject: a person's face or hair picks the whole person."), false);
    UI.drawSlider(g, L, 0, "Strength", st.strength, { max: SLIDER_MAX, tick: 50 });   // 50 = the reference look
    UI.drawCheck(g, maskCheck, "Show mask (M)", st.showMask);
    if (subj.objs.length) { UI.drawButton(g, clearBtn, false, UI.inside(ctx.mouse.x, ctx.mouse.y, clearBtn)); }
  };

  return self;
}});

// ===========================================================================
// Tool: Hair Detail
// Click the hair of each person: Object Selection (throwaway doc) finds the person,
// the hair inside it is found by its distance from the clicked color (one point, a
// straight-line falloff, as Patchy's Color Range does) and by texture (measured on the
// FULL-size input). Mike's suite modeled the clicked area's colors (their mean and
// spread); Patchy Suite Core compares with the clicked color alone. Unsharp Mask texture + clarity and the develop filter
// shine on a masked layer. A 1:1 detail inset (helper layer) sits in the preview's
// bottom-right corner; hold the mouse on it to compare. The selection is ignored.
// ===========================================================================

SUITE_TOOLS.push({ id: "hair", name: "Hair Detail", make: function (ctx) {
  var zoomAt;   // declared further down; named here first so Qt does not warn that they are used before their declaration
  var DEFAULTS = { texture: 50, clarity: 25, shine: 20, tolerance: 50 };
  var WORK_MAX = 1000;            // longest side of the analysis copy, in pixels
  var TEXTURE_AMOUNT = 150;       // Unsharp Mask amount at 100, %
  var CLARITY_AMOUNT = 50;
  var SHINE_AT_FULL = { contrast: 25, highlights: 30, shadows: -10 };   // the develop filter

  var doc = ctx.doc, W = ctx.W, H = ctx.H, pw = ctx.pw, ph = ctx.ph, L = ctx.L;
  var LONG = Math.max(W, H);
  var RADII = { texture: Math.max(1, Math.round(LONG / 2000 * 10) / 10),
                clarity: Math.max(6, Math.round(LONG / 150)) };
  var ws = Math.max(1, LONG / WORK_MAX);
  var ww = Math.max(1, Math.round(W / ws)), wh = Math.max(1, Math.round(H / ws)), wn = ww * wh;

  // --- Helpers (private copies) ---------------------------------------------------
  function smooth(e0, e1, x) {
    if (x <= e0) { return 0; }
    if (x >= e1) { return 1; }
    var t = (x - e0) / (e1 - e0);
    return t * t * (3 - 2 * t);
  }

  // Bilinear upsample of a pw x ph Uint8 mask to W x H (see texture-hair.js).
  function upsampleMask(m, mw, mh, OW, OH) {
    var out = new Uint8Array(OW * OH), sx = OW / mw, sy = OH / mh, wide = [], diffs = [];
    function wideRow(py) {
      if (wide[py]) { return wide[py]; }
      var r = new Uint8Array(OW), base = py * mw;
      var first = Math.min(OW, Math.floor(0.5 * sx)), last = Math.floor((mw - 0.5) * sx);
      r.fill(m[base], 0, first);
      r.fill(m[base + mw - 1], last, OW);
      for (var px = 0; px < mw - 1; px++) {
        var a = m[base + px], b = m[base + px + 1];
        var xa = Math.floor((px + 0.5) * sx), xb = Math.floor((px + 1.5) * sx);
        if (a === b) { r.fill(a, xa, xb); }
        else { for (var x = xa; x < xb; x++) { r[x] = a + (b - a) * (x - xa) / (xb - xa); } }
      }
      wide[py] = r;
      return r;
    }
    function diffRanges(py) {
      if (diffs[py]) { return diffs[py]; }
      var list = [], a = py * mw, b = (py + 1) * mw, open = -1, end = -1;
      for (var px = 0; px < mw; px++) {
        if (m[a + px] !== m[b + px]) {
          var x0 = Math.max(0, Math.floor((px - 0.5) * sx)), x1 = Math.min(OW, Math.ceil((px + 1.5) * sx));
          if (open >= 0 && x0 <= end) { end = Math.max(end, x1); }
          else { if (open >= 0) { list.push(open, end); } open = x0; end = x1; }
        }
      }
      if (open >= 0) { list.push(open, end); }
      diffs[py] = list;
      return list;
    }
    for (var y = 0; y < OH; y++) {
      var fy = (y + 0.5) / sy - 0.5;
      var p0 = Math.max(0, Math.min(mh - 1, Math.floor(fy)));
      var t = clamp01(fy - p0);
      var A = wideRow(p0), row = y * OW;
      out.set(A, row);
      if (p0 >= mh - 1 || t <= 0) { continue; }
      var B = wideRow(p0 + 1), ranges = diffRanges(p0);
      for (var k = 0; k < ranges.length; k += 2) {
        for (var x = ranges[k]; x < ranges[k + 1]; x++) { out[row + x] = A[x] + (B[x] - A[x]) * t; }
      }
    }
    return out;
  }

  // radii: {texture, clarity} in pixels of the layer being filtered.
  function applyFix(layer, s) {
    if (s.clarity > 0) {
      layer.applyFilter("patchy.filters.unsharp_mask",
                        { radius: RADII.clarity, amount: Math.round(CLARITY_AMOUNT * s.clarity / 100), threshold: 0 });
    }
    if (s.texture > 0) {
      layer.applyFilter("patchy.filters.unsharp_mask",
                        { radius: RADII.texture, amount: Math.round(TEXTURE_AMOUNT * s.texture / 100), threshold: 1 });
    }
    if (s.shine > 0) {
      var cr = {}, k = s.shine / 100;
      for (var key in SHINE_AT_FULL) { cr[key] = Math.round(SHINE_AT_FULL[key] * k * 100) / 100; }
      layer.applyCameraRawFilter(cr);
    }
  }

  // --- Features of the analysis copy (RGB, color trust, texture) --------------------
  function computeFeatures(full) {
    var work = (ww === W && wh === H) ? new Uint8ClampedArray(full) : downsample(full, W, H, ww, wh);
    var f = { rgb: work, w: new Float32Array(wn), T: new Float32Array(wn) };
    var i;
    for (i = 0; i < wn; i++) {
      var yy = (0.299 * work[i * 4] + 0.587 * work[i * 4 + 1] + 0.114 * work[i * 4 + 2]) / 255;
      f.w[i] = smooth(0.03, 0.12, yy);   // near black, color says little: the color test fades out
    }
    // Texture: relative local contrast of the FULL-size pixels per cell (4x4 grid
    // spanning at least 6 px). Hair 0.2-0.8, skin ~0.05 even when colors match.
    var span = Math.max(6, ws), G = 4, stp = span / G, offs = new Float32Array(G);
    for (i = 0; i < G; i++) { offs[i] = (i + 0.5) * stp - span / 2; }
    var rows = new Int32Array(G), cols = new Int32Array(G);
    for (var wy = 0; wy < wh; wy++) {
      var cyF = (wy + 0.5) * ws;
      for (var a = 0; a < G; a++) { rows[a] = Math.max(0, Math.min(H - 1, Math.floor(cyF + offs[a]))) * W; }
      for (var wx = 0; wx < ww; wx++) {
        var cxF = (wx + 0.5) * ws, s1 = 0, s2 = 0;
        for (var bx = 0; bx < G; bx++) { cols[bx] = Math.max(0, Math.min(W - 1, Math.floor(cxF + offs[bx]))); }
        for (bx = 0; bx < G; bx++) {
          for (a = 0; a < G; a++) {
            var q = (rows[a] + cols[bx]) * 4;
            var v = 0.299 * full[q] + 0.587 * full[q + 1] + 0.114 * full[q + 2];
            s1 += v; s2 += v * v;
          }
        }
        var mu = s1 / (G * G);
        f.T[wy * ww + wx] = Math.sqrt(Math.max(0, s2 / (G * G) - mu * mu)) / (mu + 8);
      }
    }
    boxBlur(f.T, ww, wh, Math.max(2, Math.round(Math.min(ww, wh) / 300)));
    return f;
  }

  // Hair around (cx, cy) in analysis pixels; person: Float32 0..1 or null; tol 0..1.
  // Returns {x, y, w, h, data} (analysis pixels) or null.
  // Each pixel is scored on its own: its straight-line RGB distance from the clicked
  // pixel's color (full up to half the Fuzziness, none at the Fuzziness, linear in
  // between) and its texture against fixed limits (hair 0.2-0.8, skin about 0.05).
  // The click's neighborhood only seeds the region; it is never averaged or measured.
  function detectHair(feat, person, cx, cy, tol) {
    var i, x, y;
    var rgb = feat.rgb, cw = feat.w, T = feat.T;
    var rs = Math.max(3, Math.round(Math.min(ww, wh) * 0.012));
    var x0 = Math.max(0, cx - rs), x1 = Math.min(ww - 1, cx + rs);
    var y0 = Math.max(0, cy - rs), y1 = Math.min(wh - 1, cy + rs);
    var ci = (cy * ww + cx) * 4, rr = rgb[ci], rg = rgb[ci + 1], rb = rgb[ci + 2];
    var fuzz = 60 + 160 * tol, half = fuzz / 2;
    var t0 = 0.08 - 0.04 * tol, t1 = 0.18 - 0.06 * tol;
    var score = new Float32Array(wn);
    for (i = 0; i < wn; i++) {
      var p = person ? person[i] : 1;
      if (p <= 0.02) { continue; }
      var dr = rgb[i * 4] - rr, dg = rgb[i * 4 + 1] - rg, db = rgb[i * 4 + 2] - rb;
      var d = Math.sqrt(dr * dr + dg * dg + db * db);
      var near = d <= half ? 1 : (d >= fuzz ? 0 : (fuzz - d) / half);
      var s = cw[i] * near + (1 - cw[i]);
      s *= 0.05 + 0.95 * smooth(t0, t1, T[i]);
      score[i] = s * p;
    }

    var hi = 0.5, lo = 0.3 - 0.12 * tol;
    var region = new Uint8Array(wn), stack = new Int32Array(wn), sp = 0, cnt = 0;
    for (y = y0; y <= y1; y++) {
      for (x = x0; x <= x1; x++) {
        i = y * ww + x;
        if (score[i] >= hi && !region[i]) { region[i] = 1; stack[sp++] = i; }
      }
    }
    if (sp < 2) { return null; }
    var bx0 = ww, by0 = wh, bx1 = -1, by1 = -1;
    while (sp > 0) {
      i = stack[--sp]; cnt++;
      x = i % ww; y = (i - x) / ww;
      if (x < bx0) { bx0 = x; } if (x > bx1) { bx1 = x; }
      if (y < by0) { by0 = y; } if (y > by1) { by1 = y; }
      if (x > 0 && !region[i - 1] && score[i - 1] >= lo) { region[i - 1] = 1; stack[sp++] = i - 1; }
      if (x < ww - 1 && !region[i + 1] && score[i + 1] >= lo) { region[i + 1] = 1; stack[sp++] = i + 1; }
      if (y > 0 && !region[i - ww] && score[i - ww] >= lo) { region[i - ww] = 1; stack[sp++] = i - ww; }
      if (y < wh - 1 && !region[i + ww] && score[i + ww] >= lo) { region[i + ww] = 1; stack[sp++] = i + ww; }
    }
    if (cnt < 12) { return null; }

    var pad = 3;
    bx0 = Math.max(0, bx0 - pad); by0 = Math.max(0, by0 - pad);
    bx1 = Math.min(ww - 1, bx1 + pad); by1 = Math.min(wh - 1, by1 + pad);
    var bw = bx1 - bx0 + 1, bh = by1 - by0 + 1, m = new Float32Array(bw * bh);
    for (y = 0; y < bh; y++) {
      for (x = 0; x < bw; x++) {
        i = (by0 + y) * ww + bx0 + x;
        if (region[i]) { m[y * bw + x] = clamp01(score[i] / 0.45); }
      }
    }
    function inRegion(k) { return region[(by0 + (k - k % bw) / bw) * ww + bx0 + k % bw]; }
    // Enclosed holes: flood the outside from the box's border; the rest is a hole.
    var outside = new Uint8Array(bw * bh), j, e;
    sp = 0;
    for (x = 0; x < bw; x++) {
      for (e = 0; e < 2; e++) {
        j = (e ? bh - 1 : 0) * bw + x;
        if (!inRegion(j) && !outside[j]) { outside[j] = 1; stack[sp++] = j; }
      }
    }
    for (y = 0; y < bh; y++) {
      for (e = 0; e < 2; e++) {
        j = y * bw + (e ? bw - 1 : 0);
        if (!inRegion(j) && !outside[j]) { outside[j] = 1; stack[sp++] = j; }
      }
    }
    while (sp > 0) {
      j = stack[--sp];
      x = j % bw; y = (j - x) / bw;
      if (x > 0 && !outside[j - 1] && !inRegion(j - 1)) { outside[j - 1] = 1; stack[sp++] = j - 1; }
      if (x < bw - 1 && !outside[j + 1] && !inRegion(j + 1)) { outside[j + 1] = 1; stack[sp++] = j + 1; }
      if (y > 0 && !outside[j - bw] && !inRegion(j - bw)) { outside[j - bw] = 1; stack[sp++] = j - bw; }
      if (y < bh - 1 && !outside[j + bw] && !inRegion(j + bw)) { outside[j + bw] = 1; stack[sp++] = j + bw; }
    }
    // Only small holes (at most 10 % of the hair) are filled.
    var maxHole = Math.max(30, Math.round(cnt * 0.1)), comp = new Int32Array(bw * bh);
    for (var j0 = 0; j0 < bw * bh; j0++) {
      if (outside[j0] || inRegion(j0)) { continue; }
      var cn = 0;
      outside[j0] = 2; stack[0] = j0; sp = 1;
      while (sp > 0) {
        j = stack[--sp]; comp[cn++] = j;
        x = j % bw; y = (j - x) / bw;
        if (x > 0 && !outside[j - 1] && !inRegion(j - 1)) { outside[j - 1] = 2; stack[sp++] = j - 1; }
        if (x < bw - 1 && !outside[j + 1] && !inRegion(j + 1)) { outside[j + 1] = 2; stack[sp++] = j + 1; }
        if (y > 0 && !outside[j - bw] && !inRegion(j - bw)) { outside[j - bw] = 2; stack[sp++] = j - bw; }
        if (y < bh - 1 && !outside[j + bw] && !inRegion(j + bw)) { outside[j + bw] = 2; stack[sp++] = j + bw; }
      }
      if (cn <= maxHole) { for (var c = 0; c < cn; c++) { m[comp[c]] = 0.9; } }
    }
    boxBlur(m, bw, bh, 1);
    var out = new Uint8Array(bw * bh);
    for (i = 0; i < out.length; i++) {
      var v = clamp01(m[i] * 1.6 - 0.15);
      if (person) { v *= person[(by0 + Math.floor(i / bw)) * ww + bx0 + (i % bw)]; }
      out[i] = Math.round(v * 255);
    }
    return { x: bx0, y: by0, w: bw, h: bh, data: out, pixels: cnt };
  }

  // --- State ------------------------------------------------------------------------
  var st = { texture: DEFAULTS.texture, clarity: DEFAULTS.clarity, shine: DEFAULTS.shine,
             tolerance: DEFAULTS.tolerance, showHair: true, detail: true };
  var img = null, full = null, proxy = null, feat = null;
  var heads = [];     // {cx, cy (analysis px), pid, det}
  var persons = [];   // {data: Float32Array wn} from Object Selection (kept across rebuilds)
  var union = new Uint8Array(wn);
  var noObjectSelect = !doc.selection.automaticSelectionAvailable;
  var msg = noObjectSelect ? "Object Selection is unavailable: the hair is found by color alone." : "";
  var result = null, helper = null;
  var maskDirty = false, canvasDirty = false, zoomDirty = false, canvasNoted = false, lastZoom = 0;
  var aside = null;   // selection set aside: a job to run, then "restore"
  var click = null, clickWait = 0, press = null;
  var dragging = null, comparing = false, previewDirty = true;
  var showing = true, layerShown = false;
  var previewBuf = new ArrayBuffer(pw * ph * 4);
  var previewImg = { x: 0, y: 0, width: pw, height: ph, data: previewBuf };
  var self = { version: 0 };

  function rebuildUnion() {
    union.fill(0);
    for (var k = 0; k < heads.length; k++) {
      var t = heads[k].det;
      for (var y = 0; y < t.h; y++) {
        var o = (t.y + y) * ww + t.x, s = y * t.w;
        for (var x = 0; x < t.w; x++) { if (t.data[s + x] > union[o + x]) { union[o + x] = t.data[s + x]; } }
      }
    }
  }

  function headsChanged() {
    rebuildUnion();
    previewDirty = true; zoomDirty = true; maskDirty = true;
  }

  function runDetection(h) {
    h.det = detectHair(feat, h.pid >= 0 ? persons[h.pid].data : null, h.cx, h.cy, st.tolerance / 100);
    return h.det;
  }

  function redetectAll() {
    var lost = 0;
    for (var k = 0; k < heads.length; k++) {
      var prev = heads[k].det;
      if (!runDetection(heads[k])) { heads[k].det = prev; lost++; }
    }
    msg = lost ? lost + " hair area(s) found nothing at this Tolerance; kept their last result." : "";
    headsChanged();
  }

  // --- Object Selection in a throwaway document (crash rule #1) ----------------------
  var pickImg = null, pickScale = 1, pickW = 0, pickH = 0;
  function personAt(lx, ly) {
    if (!pickImg) {
      pickScale = Math.max(1, LONG / 2048);
      pickW = Math.max(1, Math.round(W / pickScale)); pickH = Math.max(1, Math.round(H / pickScale));
      var pb = new Uint8Array(pickW * pickH * 4), xs = new Int32Array(pickW);
      for (var x = 0; x < pickW; x++) { xs[x] = Math.min(W - 1, Math.floor((x + 0.5) * W / pickW)) * 4; }
      for (var y = 0; y < pickH; y++) {
        var row = Math.min(H - 1, Math.floor((y + 0.5) * H / pickH)) * W * 4, o = y * pickW * 4;
        for (x = 0; x < pickW; x++, o += 4) {
          var q = row + xs[x];
          pb[o] = full[q]; pb[o + 1] = full[q + 1]; pb[o + 2] = full[q + 2]; pb[o + 3] = 255;
        }
      }
      pickImg = { x: 0, y: 0, width: pickW, height: pickH, data: pb.buffer };
    }
    var tmp = pickerDocFor(pickImg, "Hair Detail picker", doc);   // kept open in the background
    tmp.selection.objectSelect({ point: { x: lx / pickScale, y: ly / pickScale } });
    var blk = tmp.selection.exists ? tmp.selection.getMask() : null;
    if (!blk) { return null; }
    var bd = new Uint8Array(blk.data), out = new Float32Array(wn), any = false;
    for (var wy = 0; wy < wh; wy++) {
      var by = Math.floor((wy + 0.5) * ws / pickScale) - blk.y;
      if (by < 0 || by >= blk.height) { continue; }
      for (var wx = 0; wx < ww; wx++) {
        var bx = Math.floor((wx + 0.5) * ws / pickScale) - blk.x;
        if (bx < 0 || bx >= blk.width) { continue; }
        var v = bd[by * blk.width + bx];
        if (v) { out[wy * ww + wx] = v / 255; any = true; }
      }
    }
    if (!any) { return null; }
    boxBlur(out, ww, wh, Math.max(1, Math.round(Math.min(ww, wh) / 400)));
    for (var i = 0; i < wn; i++) { out[i] = clamp01(out[i] * 1.5); }
    return { data: out };
  }

  // A click on the preview (pw x ph pixels). Returns true if it switched documents.
  function addAt(px, py) {
    var cx = Math.min(ww - 1, Math.floor((px + 0.5) * ww / pw));
    var cy = Math.min(wh - 1, Math.floor((py + 0.5) * wh / ph));
    var pid = -1, k, switched = false;
    for (k = 0; k < persons.length; k++) { if (persons[k].data[cy * ww + cx] > 0.5) { pid = k; break; } }
    if (pid < 0 && !noObjectSelect) {
      var per = null;
      switched = true;
      try { per = personAt((cx + 0.5) * ws, (cy + 0.5) * ws); }
      catch (e) { msg = "Object Selection failed (" + e + "); finding the hair by color alone."; }
      if (per) { persons.push(per); pid = persons.length - 1; }
    }
    var h = { cx: cx, cy: cy, pid: pid, det: null };
    if (!runDetection(h)) {
      msg = "No hair found there. Click right on the hair or raise Tolerance.";
      return switched;
    }
    heads.push(h);
    zoomAt = { x: (cx + 0.5) * ws, y: (cy + 0.5) * ws };
    msg = "Hair " + heads.length + " added.";
    headsChanged();
    canvasDirty = true;
    return switched;
  }

  function headAt(px, py) {
    var cx = Math.floor((px + 0.5) * ww / pw), cy = Math.floor((py + 0.5) * wh / ph);
    for (var k = heads.length - 1; k >= 0; k--) {
      var t = heads[k].det, dx = cx - t.x, dy = cy - t.y;
      if (dx >= 0 && dy >= 0 && dx < t.w && dy < t.h && t.data[dy * t.w + dx] > 100) { return k; }
    }
    return -1;
  }

  function clearHeads() {
    if (!heads.length) { return; }
    heads = [];
    msg = "Cleared.";
    headsChanged();
  }

  // --- Layer edits ----------------------------------------------------------------------
  function pushMask() {
    if (!heads.length) {
      result.setLayerMask({ x: 0, y: 0, width: 1, height: 1, data: new Uint8Array(1).buffer, defaultColor: 0 });
    } else {
      var m = (ww === W && wh === H) ? new Uint8Array(union) : upsampleMask(union, ww, wh, W, H);
      result.setLayerMask({ x: 0, y: 0, width: W, height: H, data: m.buffer, defaultColor: 0 });
    }
    maskDirty = false;
    self.version++;
  }

  function updateCanvas() {
    result.setPixels(img);
    applyFix(result, st);
    if (layerShown !== showing) { result.visible = showing; layerShown = showing; }
    canvasDirty = false;
    canvasNoted = false;
    self.version++;
  }

  // --- Detail inset: a 1:1 crop of the input, filtered on the helper layer ----------
  var ZW = 0, ZH = 0, zs = 1, insetR = null;
  var zoomAt = null, zoom = null;
  function placeInset() {   // at make time and after a resize (the inset follows pw x ph)
    ZW = Math.max(80, Math.min(240, Math.floor(pw * 0.42)));
    ZH = Math.max(60, Math.min(190, Math.floor(ph * 0.45)));
    zs = Math.max(1, Math.min(3, Math.floor(Math.min(ZW / W, ZH / H))));
    insetR = { x: L.previewX + pw - ZW, y: L.previewY + ph - ZH, w: ZW, h: ZH };
  }
  placeInset();

  function rebuildZoom() {
    zoomDirty = false;
    lastZoom = Date.now();
    if (!zoomAt) { zoom = null; return; }
    var cw = Math.min(W, Math.floor(ZW / zs)), ch = Math.min(H, Math.floor(ZH / zs));
    var rx = Math.max(0, Math.min(W - cw, Math.round(zoomAt.x - cw / 2)));
    var ry = Math.max(0, Math.min(H - ch, Math.round(zoomAt.y - ch / 2)));
    var pad = Math.ceil(RADII.clarity * 2) + 2;
    var qx = Math.max(0, rx - pad), qy = Math.max(0, ry - pad);
    var qw = Math.min(W, rx + cw + pad) - qx, qh = Math.min(H, ry + ch + pad) - qy;
    var crop = new Uint8Array(qw * qh * 4);
    for (var y = 0; y < qh; y++) { crop.set(full.subarray(((qy + y) * W + qx) * 4, ((qy + y) * W + qx + qw) * 4), y * qw * 4); }
    var cropSrc = new Uint8Array(crop);
    helper.setPixels({ x: 0, y: 0, width: qw, height: qh, data: crop.buffer });
    applyFix(helper, st);
    var fixedPad = new Uint8Array(helper.getPixels().data);
    var zw = cw * zs, zh = ch * zs, n = zw * zh;
    var zsrc = new Uint8ClampedArray(n * 4), zfix = new Uint8ClampedArray(n * 4), zmask = new Uint8Array(n);
    for (y = 0; y < zh; y++) {
      var ly = ry + Math.floor(y / zs);
      var fy = (ly + 0.5) / ws - 0.5, wy0 = Math.max(0, Math.min(wh - 1, Math.floor(fy))), wy1 = Math.min(wh - 1, wy0 + 1);
      var ty = clamp01(fy - wy0);
      for (var x = 0; x < zw; x++) {
        var lx = rx + Math.floor(x / zs);
        var q = ((ly - qy) * qw + (lx - qx)) * 4, o = (y * zw + x) * 4;
        zsrc[o] = cropSrc[q]; zsrc[o + 1] = cropSrc[q + 1]; zsrc[o + 2] = cropSrc[q + 2]; zsrc[o + 3] = 255;
        zfix[o] = fixedPad[q]; zfix[o + 1] = fixedPad[q + 1]; zfix[o + 2] = fixedPad[q + 2]; zfix[o + 3] = 255;
        var fx = (lx + 0.5) / ws - 0.5, wx0 = Math.max(0, Math.min(ww - 1, Math.floor(fx))), wx1 = Math.min(ww - 1, wx0 + 1);
        var tx = clamp01(fx - wx0);
        var a = union[wy0 * ww + wx0] + (union[wy0 * ww + wx1] - union[wy0 * ww + wx0]) * tx;
        var b = union[wy1 * ww + wx0] + (union[wy1 * ww + wx1] - union[wy1 * ww + wx0]) * tx;
        zmask[y * zw + x] = a + (b - a) * ty;
      }
    }
    var buf = new ArrayBuffer(n * 4);
    zoom = { zw: zw, zh: zh, src: zsrc, fixed: zfix, mask: zmask, buf: buf, rx: rx, ry: ry, cw: cw, ch: ch,
             img: { x: 0, y: 0, width: zw, height: zh, data: buf } };
    composeZoom();
  }

  function composeZoom() {
    if (!zoom) { return; }
    var out = new Uint8ClampedArray(zoom.buf), n = zoom.zw * zoom.zh, show = showing && !comparing;
    for (var p = 0; p < n; p++) {
      var z = p * 4, m = show ? zoom.mask[p] / 255 : 0;
      out[z] = zoom.src[z] + (zoom.fixed[z] - zoom.src[z]) * m;
      out[z + 1] = zoom.src[z + 1] + (zoom.fixed[z + 1] - zoom.src[z + 1]) * m;
      out[z + 2] = zoom.src[z + 2] + (zoom.fixed[z + 2] - zoom.src[z + 2]) * m;
      out[z + 3] = 255;
    }
  }

  // --- Preview: the input with the found hair tinted ------------------------------------
  function rebuildPreview() {
    var out = new Uint8ClampedArray(previewBuf);
    out.set(proxy);
    if (st.showHair && heads.length) {
      for (var py = 0; py < ph; py++) {
        var wy = Math.min(wh - 1, Math.floor((py + 0.5) * wh / ph));
        for (var px = 0; px < pw; px++) {
          var v = union[wy * ww + Math.min(ww - 1, Math.floor((px + 0.5) * ww / pw))];
          if (!v) { continue; }
          var z = (py * pw + px) * 4, a = v / 255 * 0.55;
          out[z] = out[z] * (1 - a) + 255 * a;
          out[z + 1] = out[z + 1] * (1 - a) + 70 * a;
          out[z + 2] = out[z + 2] * (1 - a) + 200 * a;
        }
      }
    }
    previewDirty = false;
  }

  // --- Tool interface ------------------------------------------------------------------
  self.prepare = function (input) {
    img = input.img;
    full = input.full;
    proxy = input.proxy;
    pickImg = null;
    feat = computeFeatures(full);
    if (heads.length) { redetectAll(); }   // a rebuild: same clicks, same persons, new pixels
    canvasDirty = true;
    maskDirty = true;
    zoomDirty = true;
    previewDirty = true;
  };

  // Filters clip to a selection, and this tool ignores it: run the job with the
  // selection set aside (deselect, job, restore: three steps that hold the queue).
  function filterJob(job) {
    if (ctx.savedSelection) { doc.selection.deselect(); aside = job; return 2; }
    job();
    return 1;
  }

  function visibilityDue() { return !!result && !canvasDirty && layerShown !== showing; }
  function canvasDue() { return canvasDirty && heads.length > 0 && showing && !!result; }

  self.step = function () {
    if (aside) {
      if (aside === "restore") { doc.selection.setMask(ctx.savedSelection); aside = null; return 1; }
      var job = aside;
      aside = "restore";
      job();
      return 2;
    }
    if (!result && heads.length) { result = ctx.newLayer(self, "Hair Detail (preview)"); layerShown = false; return 1; }
    if (!helper && zoomAt) {
      helper = doc.addLayer("Hair Detail (helper)");
      helper.visible = false;
      doc.activeLayer = ctx.src;
      return 1;
    }
    if (dragging) {   // only the small detail view follows a drag (every 150 ms)
      if (zoomDirty && helper && Date.now() - lastZoom > 150) { return filterJob(rebuildZoom); }
      return 0;
    }
    if (click && clickWait++ >= 1) {   // "Finding the hair..." was drawn last frame
      var c = click;
      click = null;
      if (addAt(c.px, c.py)) { ctx.quiet(2); }   // document switch: let Patchy redraw first
      return 1;
    }
    if (click) { return 0; }
    if (maskDirty && result) { pushMask(); return 1; }
    if (zoomDirty && helper) { return filterJob(rebuildZoom); }
    if (canvasDue()) {
      if (!canvasNoted) { canvasNoted = true; return 0; }   // "Updating..." shows one frame first
      return filterJob(updateCanvas);
    }
    if (visibilityDue()) { result.visible = showing; layerShown = showing; self.version++; return 1; }
    return 0;
  };

  self.setPreview = function (on) {
    if (on === showing) { return; }
    showing = on;
    composeZoom();
    previewDirty = true;
  };

  self.pending = function () {
    return !!aside || !!click || (heads.length > 0 && !result) || (maskDirty && !!result) ||
           (canvasDirty && heads.length > 0 && !!result) || visibilityDue();
  };
  self.dragging = function () { return !!dragging; };
  self.layers = function () { return result ? [result] : []; };
  self.summary = function () {
    if (!heads.length) { return "Click the hair"; }
    return heads.length + " area" + (heads.length > 1 ? "s" : "") + ", texture " + st.texture +
           ", clarity " + st.clarity + ", shine " + st.shine;
  };
  self.isNoop = function () { return !heads.length || (!st.texture && !st.clarity && !st.shine); };

  self.finish = function (keep) {
    if (helper) { try { helper.remove(); } catch (e) {} helper = null; }
    if (!result) { return null; }
    if (keep && !self.isNoop()) {
      result.name = "Hair Detail";
      result.visible = true;
      console.log("Hair Detail applied to " + heads.length + " area(s): texture " + st.texture +
                  ", clarity " + st.clarity + ", shine " + st.shine + ", tolerance " + st.tolerance + ".");
      return result;
    }
    try { result.remove(); } catch (e2) {}
    result = null;
    return null;
  };

  // --- Panel: two compact sliders per row ------------------------------------------------
  var X0, RIGHT, HALF, hairCheck, detailCheck, clearBtn;
  var SLIDERS = [{ key: "texture", label: "Texture" }, { key: "clarity", label: "Clarity" },
                 { key: "shine", label: "Shine" }, { key: "tolerance", label: "Tolerance" }];
  function sliderGeom(i) {
    var col = i % 2, row = (i - col) / 2, x = X0 + col * HALF;   // slider rows (sldDraw)
    return { x0: x, x1: col ? RIGHT : x + HALF - 20, y: L.rowY + row * L.ROW };
  }
  function placeControls() {   // at make time and after a resize (L holds the new layout)
    X0 = L.sx0; RIGHT = L.x1; HALF = Math.floor((RIGHT - X0) / 2);
    hairCheck = UI.checkRect(L, 2, X0); detailCheck = UI.checkRect(L, 2, X0 + 140);
    clearBtn = { x: X0 + 290, y: L.rowY + 2 * L.ROW + 1, w: 96, h: 26, label: "Clear all" };
  }
  placeControls();

  // The window was resized: new preview size and layout. JS only; the hair masks live at
  // the analysis size (ww x wh) and the layer is untouched. The detail inset is rebuilt
  // by a later step() (it is filtered on the helper) only if its size changed.
  self.resize = function (newProxy) {
    var opw = pw, oph = ph;
    pw = ctx.pw; ph = ctx.ph;
    proxy = newProxy;
    previewBuf = new ArrayBuffer(pw * ph * 4);
    previewImg = { x: 0, y: 0, width: pw, height: ph, data: previewBuf };
    var oZW = ZW, oZH = ZH, ozs = zs;
    placeInset();
    placeControls();
    if (ZW !== oZW || ZH !== oZH || zs !== ozs) {
      if (zoomAt) { zoom = null; zoomDirty = true; }
    }
    function rescale(p) {
      if (!p) { return; }
      p.px = Math.max(0, Math.min(pw - 1, Math.floor((p.px + 0.5) * pw / opw)));
      p.py = Math.max(0, Math.min(ph - 1, Math.floor((p.py + 0.5) * ph / oph)));
    }
    rescale(press); rescale(click);
    previewDirty = true;
  };

  function setValue(key, v) {
    v = Math.max(0, Math.min(100, Math.round(v)));
    if (v === st[key]) { return; }
    st[key] = v;
    if (key !== "tolerance") { zoomDirty = true; canvasDirty = true; canvasNoted = false; }
  }

  function toggleShowHair() { st.showHair = !st.showHair; previewDirty = true; }

  self.mouseDown = function (x, y) {
    for (var i = 0; i < SLIDERS.length; i++) {
      var s = sliderGeom(i), sk = SLIDERS[i].key;
      if (sldBoxHit(x, y, s.y, s.x0, s.x1)) {
        sldStart("th-" + sk, st[sk], function (v) { setValue(sk, v); return st[sk]; });
        return true;
      }
      if (sldHit(x, y, s.y, s.x0, s.x1)) {
        dragging = sk;
        setValue(dragging, sldValueAt(x, s.x0, s.x1, 0, 100));
        return true;
      }
    }
    if (UI.inside(x, y, hairCheck)) { toggleShowHair(); return true; }
    if (UI.inside(x, y, detailCheck)) { st.detail = !st.detail; return true; }
    if (heads.length && UI.inside(x, y, clearBtn)) { clearHeads(); return true; }
    if (st.detail && zoom && UI.inside(x, y, insetR)) { comparing = true; composeZoom(); return true; }
    var hit = UI.previewHit(L, x, y);
    if (hit) { if (!click) { press = hit; } return true; }
    return false;
  };

  self.mouseMove = function (x) {
    if (!dragging) { return; }
    for (var i = 0; i < SLIDERS.length; i++) {
      if (SLIDERS[i].key === dragging) { var s = sliderGeom(i); setValue(dragging, sldValueAt(x, s.x0, s.x1, 0, 100)); }
    }
  };

  self.mouseUp = function () {
    if (dragging === "tolerance" && heads.length) { redetectAll(); }
    dragging = null;
    if (comparing) { comparing = false; composeZoom(); }
    if (press) {
      var p = press;
      press = null;
      var k = headAt(p.px, p.py);
      if (k >= 0) {
        heads.splice(k, 1);
        msg = "Removed." + (heads.length ? "" : " Click the hair to add it.");
        headsChanged();
      } else { click = p; clickWait = 0; }
    }
  };

  // H show hair, D detail view, C clear all, Left/Right Texture.
  self.key = function (k) {
    if (k === "H") { toggleShowHair(); }
    else if (k === "D") { st.detail = !st.detail; }
    else if (k === "C") { clearHeads(); }
    else if (k === "Left" || k === "Right") { setValue("texture", st.texture + (k === "Right" ? 5 : -5)); }
    else { return false; }
    return true;
  };

  self.draw = function (g) {
    if (previewDirty) { rebuildPreview(); }
    UI.drawPreview(g, L, previewImg);
    if (zoom && st.detail) {
      var zx = L.previewX + zoom.rx / W * pw, zy = L.previewY + zoom.ry / H * ph;
      g.strokeRect(zx, zy, Math.max(2, zoom.cw / W * pw), Math.max(2, zoom.ch / H * ph), "#ffd24a", 1);
      g.fillRect(insetR.x, insetR.y, ZW, ZH, "#1b1e22");
      g.drawImage(zoom.img, insetR.x + Math.round((ZW - zoom.zw) / 2), insetR.y + Math.round((ZH - zoom.zh) / 2));
      g.strokeRect(insetR.x - 1, insetR.y - 1, ZW + 2, ZH + 2, "#ffd24a", 1);
      g.text(insetR.x + 5, insetR.y + ZH - 6, comparing ? "Before" : (zs * 100) + "% (hold: before)", "#e0e4e8", 8);
    }
    var busy = click ? "Finding the hair..." : canvasDue() && !dragging ? "Updating the image..." : "";
    UI.note(g, L, busy ? busy :
      msg ? msg + (heads.length ? "  (" + heads.length + " marked; click one to remove it)" : "") :
      "Click the hair of each person. Click marked hair to remove it.", false);
    for (var i = 0; i < SLIDERS.length; i++) {
      var s = sliderGeom(i);
      sldDraw(g, "th-" + SLIDERS[i].key, SLIDERS[i].label, s.y, s.x0, s.x1, st[SLIDERS[i].key], 0, 100);
    }
    UI.drawCheck(g, hairCheck, "Show hair (H)", st.showHair);
    UI.drawCheck(g, detailCheck, "Detail view (D)", st.detail);
    if (heads.length) { UI.drawButton(g, clearBtn, false, UI.inside(ctx.mouse.x, ctx.mouse.y, clearBtn)); }
  };

  return self;
}});

// ===========================================================================
// Tool: Whiten Teeth
// Click the teeth of each mouth; the teeth are found by color at full size in an area
// around the click. The develop filter on a masked copy of the input. Patchy Suite
// Core takes a click only (Mike's suite also took a dragged box around the mouth), and
// tests redness and saturation against the clicked tooth color, so pale skin around
// the mouth is left alone.
// Ignores the user's selection (set aside around the filters), as the original does.
// ===========================================================================

SUITE_TOOLS.push({ id: "teeth", name: "Whiten Teeth", make: function (ctx) {
  var st;   // declared further down; named here first so Qt does not warn that they are used before their declaration
  var DEFAULTS = { whiten: 60, brighten: 30, tolerance: 50 };
  // Develop filter settings at 100; lower slider values scale them down.
  var WHITEN_AT_FULL = { saturation: -70, vibrance: -20, temperature: -18 };
  var BRIGHTEN_AT_FULL = { exposure: 0.45, shadows: 30, highlights: -15 };

  var doc = ctx.doc, W = ctx.W, H = ctx.H, pw = ctx.pw, ph = ctx.ph, L = ctx.L;
  var LONG = Math.max(W, H);

  function teethSmooth(e0, e1, x) {
    if (x <= e0) { return 0; }
    if (x >= e1) { return 1; }
    var t = (x - e0) / (e1 - e0);
    return t * t * (3 - 2 * t);
  }

  function fixSettings(whiten, brighten) {
    var s = whiten / 100, b = brighten / 100, out = {}, k;
    for (k in WHITEN_AT_FULL) { out[k] = Math.round(WHITEN_AT_FULL[k] * s * 100) / 100; }
    for (k in BRIGHTEN_AT_FULL) { out[k] = Math.round(BRIGHTEN_AT_FULL[k] * b * 100) / 100; }
    return out;
  }

  function applyFix(layer) {
    if (st.whiten > 0 || st.brighten > 0) { layer.applyCameraRawFilter(fixSettings(st.whiten, st.brighten)); }
  }

  // --- Teeth detection (same as whiten-teeth.js) ------------------------------
  // d: full RGBA, W x H. box {x, y, w, h} and seed {x0, y0, x1, y1} in doc pixels,
  // ref {x, y}: the click. The clicked color (read like an eyedropper, 3 x 3 average)
  // sets the brightness and the most redness and saturation a tooth may have; pixels
  // that are bright enough, no redder and no more saturated than that (with a margin
  // that grows with Tolerance) are flood-filled from the seed area, hopping sideways
  // over the dark gaps between teeth. Returns {x, y, w, h, data}, or null (also when the
  // click is not on something tooth-colored).
  function detectTeeth(d, box, seed, ref, tol) {
    var bx = Math.max(0, box.x), by = Math.max(0, box.y);
    var bw = Math.min(W, box.x + box.w) - bx, bh = Math.min(H, box.y + box.h) - by;
    if (bw < 3 || bh < 3) { return null; }
    var n = bw * bh, i, x, y;
    var lum = new Float32Array(n), red = new Float32Array(n), sat = new Float32Array(n), blu = new Float32Array(n);
    for (y = 0; y < bh; y++) {
      var row = ((by + y) * W + bx) * 4;
      for (x = 0; x < bw; x++) {
        var q = row + x * 4, r = d[q], g = d[q + 1], b = d[q + 2];
        var mx = Math.max(r, g, b), mn = Math.min(r, g, b);
        i = y * bw + x;
        lum[i] = (0.299 * r + 0.587 * g + 0.114 * b) / 255;
        red[i] = (r - g) / (mx + 1);
        sat[i] = (mx - mn) / (mx + 1);
        blu[i] = (b - r) / (mx + 1);
      }
    }

    var sx0 = Math.max(0, seed.x0 - bx), sy0 = Math.max(0, seed.y0 - by);
    var sx1 = Math.min(bw, seed.x1 - bx), sy1 = Math.min(bh, seed.y1 - by);
    if (sx1 <= sx0 || sy1 <= sy0) { return null; }

    // The clicked color, as an eyedropper reads it (3 x 3 average).
    var cr = 0, cg = 0, cb = 0, cn = 0;
    for (var ry = Math.max(0, ref.y - 1); ry <= Math.min(H - 1, ref.y + 1); ry++) {
      for (var rx = Math.max(0, ref.x - 1); rx <= Math.min(W - 1, ref.x + 1); rx++) {
        var rq = (ry * W + rx) * 4;
        cr += d[rq]; cg += d[rq + 1]; cb += d[rq + 2]; cn++;
      }
    }
    cr /= cn; cg /= cn; cb /= cn;
    var cmx = Math.max(cr, cg, cb), cmn = Math.min(cr, cg, cb);
    var redRef = (cr - cg) / (cmx + 1), satRef = (cmx - cmn) / (cmx + 1), bluRef = (cb - cr) / (cmx + 1);
    if (redRef >= 0.2 || bluRef >= 0.1) { return null; }   // lips, gums or skin, not a tooth
    var Lref = Math.max(0.12, (0.299 * cr + 0.587 * cg + 0.114 * cb) / 255);

    var score = new Float32Array(n);
    var b0 = Lref * (0.62 - 0.3 * tol), b1 = Lref * (0.8 - 0.3 * tol);
    // No redder and no more saturated than the clicked tooth plus a margin, and never
    // looser than the fixed limits of Mike's original.
    var r0 = Math.min(0.12 + 0.14 * tol, redRef + 0.04 + 0.08 * tol), r1 = r0 + 0.08;
    var s0 = Math.min(0.42 + 0.2 * tol, satRef + 0.08 + 0.12 * tol), s1 = s0 + 0.1;
    for (i = 0; i < n; i++) {
      score[i] = teethSmooth(b0, b1, lum[i]) * (1 - teethSmooth(r0, r1, red[i])) *
                 (1 - teethSmooth(s0, s1, sat[i])) * (1 - teethSmooth(0.04, 0.14, blu[i]));
    }

    var hi = 0.55, lo = 0.3 - 0.1 * tol;
    var region = new Uint8Array(n), stack = new Int32Array(n);
    function fill(jump) {
      region.fill(0);
      var sp = 0, cnt = 0, ry0 = bh, ry1 = -1, j, k, xx, yy, ii;
      for (yy = sy0; yy < sy1; yy++) {
        for (xx = sx0; xx < sx1; xx++) {
          ii = yy * bw + xx;
          if (score[ii] >= hi && !region[ii]) { region[ii] = 1; stack[sp++] = ii; }
        }
      }
      while (sp > 0) {
        ii = stack[--sp]; cnt++;
        xx = ii % bw; yy = (ii - xx) / bw;
        if (yy < ry0) { ry0 = yy; } if (yy > ry1) { ry1 = yy; }
        if (yy > 0 && !region[ii - bw] && score[ii - bw] >= lo) { region[ii - bw] = 1; stack[sp++] = ii - bw; }
        if (yy < bh - 1 && !region[ii + bw] && score[ii + bw] >= lo) { region[ii + bw] = 1; stack[sp++] = ii + bw; }
        for (k = 1; k <= jump + 1 && xx + k < bw; k++) {   // right, hopping a gap
          j = ii + k;
          if (score[j] >= lo) { if (!region[j]) { region[j] = 1; stack[sp++] = j; } break; }
        }
        for (k = 1; k <= jump + 1 && xx - k >= 0; k++) {   // left
          j = ii - k;
          if (score[j] >= lo) { if (!region[j]) { region[j] = 1; stack[sp++] = j; } break; }
        }
      }
      return { cnt: cnt, h: ry1 - ry0 + 1 };
    }
    var f = fill(Math.max(2, Math.round(Math.min(bw, bh) / 200)));
    if (f.cnt < 12) { return null; }
    fill(Math.max(3, Math.round(f.h * 0.25)));

    // Soft coverage, softened a little at the edges (no layer-mask Feather: crash rule #2).
    var m = new Float32Array(n);
    for (i = 0; i < n; i++) { if (region[i]) { m[i] = clamp01(score[i] / 0.6); } }
    boxBlur(m, bw, bh, Math.max(1, Math.round(Math.min(bw, bh) / 150)));

    var tx0 = bw, ty0 = bh, tx1 = -1, ty1 = -1;
    for (y = 0; y < bh; y++) {
      for (x = 0; x < bw; x++) {
        if (m[y * bw + x] > 0.02) {
          if (x < tx0) { tx0 = x; } if (x > tx1) { tx1 = x; }
          if (y < ty0) { ty0 = y; } if (y > ty1) { ty1 = y; }
        }
      }
    }
    if (tx1 < 0) { return null; }
    var tw = tx1 - tx0 + 1, th = ty1 - ty0 + 1, out = new Uint8Array(tw * th);
    for (y = 0; y < th; y++) {
      var mo = (ty0 + y) * bw + tx0, oo = y * tw;
      for (x = 0; x < tw; x++) { out[oo + x] = Math.round(m[mo + x] * 255); }
    }
    return { x: bx + tx0, y: by + ty0, w: tw, h: th, data: out };
  }

  // --- State ------------------------------------------------------------------
  var st = { whiten: DEFAULTS.whiten, brighten: DEFAULTS.brighten, tolerance: DEFAULTS.tolerance,
             showMask: false, zoom: true };
  var img = null, full = null, proxy = null, proxyImg = null;
  var mouths = [];          // {box, seed, ref, det}: detection inputs and found teeth (doc pixels)
  var active = -1;          // mouth shown in the zoom inset
  var msg = "";
  var result = null, helper = null;
  var maskDirty = false, canvasDirty = false, canvasPhase = 0, lastCanvas = 0;
  var fixedKey = "", proxyFixed = null;
  var previewDirty = true;
  var showing = true, layerShown = false;   // Preview checkbox; what the layer shows now
  var dragging = null, press = null, pick = null;
  var previewBuf = new ArrayBuffer(pw * ph * 4);
  var previewImg = { x: 0, y: 0, width: pw, height: ph, data: previewBuf };
  var proxyMask = new Uint8Array(pw * ph);
  var zoom = null;
  var ZW = 0, ZH = 0;
  function placeZoom() { ZW = Math.max(120, Math.round(pw * 0.42)); ZH = Math.max(90, Math.round(ph * 0.45)); }
  placeZoom();
  var self = { version: 0 };

  // --- Masks --------------------------------------------------------------------
  function pushMask() {
    if (!mouths.length) {
      result.setLayerMask({ x: 0, y: 0, width: 1, height: 1, data: new Uint8Array(1).buffer, defaultColor: 0 });
    } else {
      var ux0 = W, uy0 = H, ux1 = 0, uy1 = 0, k, t;
      for (k = 0; k < mouths.length; k++) {
        t = mouths[k].det;
        ux0 = Math.min(ux0, t.x); uy0 = Math.min(uy0, t.y);
        ux1 = Math.max(ux1, t.x + t.w); uy1 = Math.max(uy1, t.y + t.h);
      }
      var uw = ux1 - ux0, uh = uy1 - uy0, buf = new Uint8Array(uw * uh);
      for (k = 0; k < mouths.length; k++) {
        t = mouths[k].det;
        for (var y = 0; y < t.h; y++) {
          var o = (t.y - uy0 + y) * uw + (t.x - ux0), s = y * t.w;
          for (var x = 0; x < t.w; x++) { var v = t.data[s + x]; if (v > buf[o + x]) { buf[o + x] = v; } }
        }
      }
      result.setLayerMask({ x: ux0, y: uy0, width: uw, height: uh, data: buf.buffer, defaultColor: 0 });
    }
    maskDirty = false;
    self.version++;
  }

  function maskAt(lx, ly) {
    var best = 0;
    for (var k = 0; k < mouths.length; k++) {
      var t = mouths[k].det, dx = lx - t.x, dy = ly - t.y;
      if (dx >= 0 && dy >= 0 && dx < t.w && dy < t.h) { best = Math.max(best, t.data[dy * t.w + dx]); }
    }
    return best;
  }

  function rebuildProxyMask() {
    proxyMask.fill(0);
    for (var k = 0; k < mouths.length; k++) {
      var t = mouths[k].det;
      var px0 = Math.max(0, Math.floor(t.x / W * pw)), px1 = Math.min(pw, Math.ceil((t.x + t.w) / W * pw));
      var py0 = Math.max(0, Math.floor(t.y / H * ph)), py1 = Math.min(ph, Math.ceil((t.y + t.h) / H * ph));
      for (var py = py0; py < py1; py++) {
        var ly = Math.floor((py + 0.5) * H / ph) - t.y;
        if (ly < 0 || ly >= t.h) { continue; }
        for (var px = px0; px < px1; px++) {
          var lx = Math.floor((px + 0.5) * W / pw) - t.x;
          if (lx < 0 || lx >= t.w) { continue; }
          var v = t.data[ly * t.w + lx];
          if (v > proxyMask[py * pw + px]) { proxyMask[py * pw + px] = v; }
        }
      }
    }
  }

  // --- Zoom inset of the active mouth (over the preview corner farthest from it) --
  function rebuildZoom() {
    if (active < 0 || active >= mouths.length) { zoom = null; return; }
    var t = mouths[active].det;
    var padX = Math.max(12, Math.round(t.w * 0.35)), padY = Math.max(12, Math.round(t.h * 0.6));
    var rx = Math.max(0, t.x - padX), ry = Math.max(0, t.y - padY);
    var rw = Math.min(W, t.x + t.w + padX) - rx, rh = Math.min(H, t.y + t.h + padY) - ry;
    var s = Math.min(ZW / rw, ZH / rh, 10);
    var zw = Math.max(1, Math.floor(rw * s)), zh = Math.max(1, Math.floor(rh * s));
    var zs = new Uint8ClampedArray(zw * zh * 4), zm = new Uint8Array(zw * zh), xs = new Int32Array(zw);
    for (var x = 0; x < zw; x++) { xs[x] = rx + Math.min(rw - 1, Math.floor((x + 0.5) / s)); }
    for (var y = 0; y < zh; y++) {
      var ly = ry + Math.min(rh - 1, Math.floor((y + 0.5) / s));
      for (x = 0; x < zw; x++) {
        var q = (ly * W + xs[x]) * 4, o = (y * zw + x) * 4;
        zs[o] = full[q]; zs[o + 1] = full[q + 1]; zs[o + 2] = full[q + 2]; zs[o + 3] = 255;
        zm[y * zw + x] = maskAt(xs[x], ly);
      }
    }
    // Corner farthest from the mouth, so the inset never hides it.
    var cx = (t.x + t.w / 2) / W * pw, cy = (t.y + t.h / 2) / H * ph, M = 6;
    var left = cx > pw / 2, top = cy > ph / 2;
    var zbuf = new ArrayBuffer(zw * zh * 4);
    zoom = { zw: zw, zh: zh, src: zs, mask: zm, fixed: null, outBuf: zbuf,
             img: { x: 0, y: 0, width: zw, height: zh, data: zbuf },
             x: L.previewX + (left ? M : pw - zw - M), y: L.previewY + (top ? M : ph - zh - M) };
    fixedKey = "";   // the helper filters the new zoom image
  }

  function zoomRect() { return zoom && st.zoom ? { x: zoom.x, y: zoom.y, w: zoom.zw, h: zoom.zh } : null; }

  function compose(srcPx, fixed, mask, out, n) {
    for (var p = 0; p < n; p++) {
      var z = p * 4, m = showing && fixed ? mask[p] / 255 : 0;
      out[z] = srcPx[z] + (m ? (fixed[z] - srcPx[z]) * m : 0);
      out[z + 1] = srcPx[z + 1] + (m ? (fixed[z + 1] - srcPx[z + 1]) * m : 0);
      out[z + 2] = srcPx[z + 2] + (m ? (fixed[z + 2] - srcPx[z + 2]) * m : 0);
      if (st.showMask && mask[p]) {   // tint the teeth cyan
        var a = mask[p] / 255 * 0.55;
        out[z] = out[z] * (1 - a) + 40 * a;
        out[z + 1] = out[z + 1] * (1 - a) + 220 * a;
        out[z + 2] = out[z + 2] * (1 - a) + 255 * a;
      }
      out[z + 3] = 255;
    }
  }

  function rebuildPreview() {
    compose(proxy, proxyFixed, proxyMask, new Uint8ClampedArray(previewBuf), pw * ph);
    if (zoom) { compose(zoom.src, zoom.fixed, zoom.mask, new Uint8ClampedArray(zoom.outBuf), zoom.zw * zoom.zh); }
    previewDirty = false;
  }

  // Filtered copies of the preview and the zoom, made on the hidden helper layer
  // (the develop filter is per pixel, so this is exactly what the full-size layer gets).
  function refreshFixed() {
    if (ctx.savedSelection) { doc.selection.deselect(); }
    helper.setPixels(proxyImg);
    applyFix(helper);
    proxyFixed = new Uint8Array(helper.getPixels().data);
    if (zoom) {
      var zb = new ArrayBuffer(zoom.zw * zoom.zh * 4);
      new Uint8ClampedArray(zb).set(zoom.src);
      helper.setPixels({ x: 0, y: 0, width: zoom.zw, height: zoom.zh, data: zb });
      applyFix(helper);
      zoom.fixed = new Uint8Array(helper.getPixels().data);
    }
    if (ctx.savedSelection) { doc.selection.setMask(ctx.savedSelection); }
    fixedKey = currentKey();
    previewDirty = true;
  }
  function currentKey() { return st.whiten + "/" + st.brighten; }

  // --- Mouths -------------------------------------------------------------------
  function toDoc(px, py) { return { x: (px + 0.5) * W / pw, y: (py + 0.5) * H / ph }; }

  function addAtClick(px, py) {
    var c = toDoc(px, py);
    var half = Math.round(Math.min(900, Math.max(40, LONG * 0.06)));
    var rs = Math.round(Math.max(4, LONG * 0.006, W / pw * 1.5));
    return addMouth({ x: Math.round(c.x - half), y: Math.round(c.y - half * 0.7), w: half * 2, h: Math.round(half * 1.4) },
                    { x0: Math.round(c.x - rs), y0: Math.round(c.y - rs), x1: Math.round(c.x + rs), y1: Math.round(c.y + rs) },
                    { x: Math.min(W - 1, Math.floor(c.x)), y: Math.min(H - 1, Math.floor(c.y)) });
  }

  function addMouth(box, seed, ref) {
    var mo = { box: box, seed: seed, ref: ref, det: detectTeeth(full, box, seed, ref, st.tolerance / 100) };
    if (!mo.det) {
      msg = "No teeth found there. Click right on a tooth, or raise Tolerance.";
      return false;
    }
    mouths.push(mo);
    active = mouths.length - 1;
    msg = "Mouth " + mouths.length + " added.";
    mouthsChanged();
    return true;
  }

  function mouthAt(px, py) {
    var c = toDoc(px, py), pad = 3 * W / pw;
    for (var k = mouths.length - 1; k >= 0; k--) {
      var t = mouths[k].det;
      if (c.x >= t.x - pad && c.y >= t.y - pad && c.x < t.x + t.w + pad && c.y < t.y + t.h + pad) { return k; }
    }
    return -1;
  }

  function removeMouth(k) {
    mouths.splice(k, 1);
    if (active >= mouths.length || active === k) { active = mouths.length - 1; }
    else if (active > k) { active--; }
    msg = "Removed." + (mouths.length ? "" : " Click teeth to add a mouth.");
    mouthsChanged();
  }

  function clearMouths() {
    if (!mouths.length) { return; }
    mouths = []; active = -1;
    msg = "Cleared.";
    mouthsChanged();
  }

  // Find every mouth's teeth again from the same clicks/boxes (Tolerance or new input).
  function redetectAll() {
    var lost = 0;
    for (var k = 0; k < mouths.length; k++) {
      var det = detectTeeth(full, mouths[k].box, mouths[k].seed, mouths[k].ref, st.tolerance / 100);
      if (det) { mouths[k].det = det; } else { lost++; }
    }
    msg = lost ? lost + " mouth(s) found nothing; kept their last result." : "";
    mouthsChanged();
  }

  function mouthsChanged() {
    rebuildProxyMask();
    rebuildZoom();
    previewDirty = true;
    maskDirty = true;
  }

  // --- Tool interface -----------------------------------------------------------
  self.prepare = function (input) {
    img = input.img;
    full = input.full;
    proxy = input.proxy;
    var pb = new ArrayBuffer(pw * ph * 4);
    new Uint8ClampedArray(pb).set(proxy);
    proxyImg = { x: 0, y: 0, width: pw, height: ph, data: pb };
    if (mouths.length) { redetectAll(); } else { rebuildZoom(); }
    maskDirty = true;
    canvasDirty = true;
    fixedKey = "";
    proxyFixed = null;
    previewDirty = true;
  };

  // Main image: input + the develop filter, with the selection set aside around the filter
  // (Whiten Teeth ignores it); the steps in between hold the queue.
  function canvasStep() {
    var sel = !!ctx.savedSelection;
    if (sel && canvasPhase === 0) { doc.selection.deselect(); canvasPhase = 1; return 2; }
    if (canvasPhase < 2) {
      result.setPixels(img);
      applyFix(result);
      if (layerShown !== showing && !maskDirty) { result.visible = showing; layerShown = showing; }
      canvasDirty = false;
      lastCanvas = Date.now();
      self.version++;
      if (sel) { canvasPhase = 2; return 2; }
      canvasPhase = 0;
      return 1;
    }
    doc.selection.setMask(ctx.savedSelection);
    canvasPhase = 0;
    return 1;
  }

  function canvasDue() { return canvasDirty && mouths.length > 0; }

  self.step = function () {
    if (canvasPhase) { return canvasStep(); }
    if (!result) { result = ctx.newLayer(self, "Whiten Teeth (preview)"); return 1; }
    if (!helper) {
      helper = doc.addLayer("Whiten Teeth (helper)");
      helper.visible = false;
      doc.activeLayer = ctx.src;
      return 1;
    }
    if (dragging) {   // live while a slider is held: helper always, main image every 150 ms
      if (fixedKey !== currentKey()) { refreshFixed(); return 1; }
      if (canvasDue() && Date.now() - lastCanvas > 150) { return canvasStep(); }
      return 0;
    }
    if (pick && pick.busy++ >= 1) {   // JS only; the mask follows next step
      var pk = pick;
      pick = null;
      addAtClick(pk.x, pk.y);
      previewDirty = true;
      return 0;
    }
    if (maskDirty) { pushMask(); return 1; }
    if (canvasDue()) { return canvasStep(); }
    if (fixedKey !== currentKey()) { refreshFixed(); return 1; }
    if (visibilityDue()) { result.visible = showing; layerShown = showing; return 1; }
    return 0;
  };

  // The layer is filtered and masked but not shown as Preview wants.
  function visibilityDue() { return !!result && !canvasDirty && !maskDirty && layerShown !== showing; }

  self.setPreview = function (on) { if (on !== showing) { showing = on; previewDirty = true; } };

  self.pending = function () {
    return !result || !helper || !!pick || maskDirty || canvasDue() || canvasPhase > 0 ||
           fixedKey !== currentKey() || visibilityDue();
  };
  self.dragging = function () { return !!dragging; };
  self.layers = function () { return result ? [result] : []; };
  self.summary = function () {
    if (!mouths.length) { return "Click the teeth"; }
    return mouths.length + " mouth" + (mouths.length > 1 ? "s" : "") + ", whiten " + st.whiten + ", brighten " + st.brighten;
  };
  self.isNoop = function () { return !mouths.length || (st.whiten === 0 && st.brighten === 0); };

  self.finish = function (keep) {
    if (helper) { try { helper.remove(); } catch (e) {} helper = null; }
    if (!result) { return null; }
    if (keep && !self.isNoop()) {
      result.name = "Whiten Teeth";
      result.visible = true;
      console.log("Whiten Teeth applied to " + mouths.length + " mouth(s): whiten " + st.whiten +
                  ", brighten " + st.brighten + ", tolerance " + st.tolerance + ".");
      return result;
    }
    try { result.remove(); } catch (e2) {}
    result = null;
    return null;
  };

  // --- Panel ------------------------------------------------------------------
  var SLIDERS = [{ key: "whiten", label: "Whiten" }, { key: "brighten", label: "Brighten" },
                 { key: "tolerance", label: "Tolerance" }];
  var teethCheck, zoomCheck, clearBtn;
  function placeControls() {   // at make time and after a resize (L holds the new layout)
    teethCheck = UI.checkRect(L, 3, L.x0 + L.PAD);
    zoomCheck = UI.checkRect(L, 3, L.x0 + L.PAD + 140);
    zoomCheck.w = 110;
    clearBtn = { x: L.x0 + L.PAD + 270, y: L.rowY + 3 * L.ROW + 1, w: 96, h: 26, label: "Clear all" };
  }
  placeControls();

  // The window was resized: new preview size and layout. JS only; the teeth masks live
  // in doc pixels and the layer is untouched. The filtered preview/zoom copies come from
  // the helper, so they are made again by a later step() (fixedKey reset).
  self.resize = function (newProxy) {
    var opw = pw, oph = ph;
    pw = ctx.pw; ph = ctx.ph;
    proxy = newProxy;
    var pb = new ArrayBuffer(pw * ph * 4);
    new Uint8ClampedArray(pb).set(proxy);
    proxyImg = { x: 0, y: 0, width: pw, height: ph, data: pb };
    previewBuf = new ArrayBuffer(pw * ph * 4);
    previewImg = { x: 0, y: 0, width: pw, height: ph, data: previewBuf };
    proxyMask = new Uint8Array(pw * ph);
    proxyFixed = null;
    placeZoom();
    placeControls();
    rebuildProxyMask();
    if (full) { rebuildZoom(); }   // new size and corner; sets fixedKey = ""
    fixedKey = "";
    function sx(v) { return Math.max(0, Math.min(pw - 1, Math.floor((v + 0.5) * pw / opw))); }
    function sy(v) { return Math.max(0, Math.min(ph - 1, Math.floor((v + 0.5) * ph / oph))); }
    if (press) { press.x0 = sx(press.x0); press.y0 = sy(press.y0); }
    if (pick) { pick.x = sx(pick.x); pick.y = sy(pick.y); }
    previewDirty = true;
  };

  function setValue(key, v) {
    v = Math.max(0, Math.min(100, Math.round(v)));
    if (v === st[key]) { return; }
    st[key] = v;
    if (key !== "tolerance") { canvasDirty = true; previewDirty = true; }
  }

  function toggleZoom() { st.zoom = !st.zoom; previewDirty = true; }

  self.mouseDown = function (x, y) {
    for (var i = 0; i < SLIDERS.length; i++) {
      if (UI.boxHit(L, i, x, y)) {
        var bk = SLIDERS[i].key;
        UI.editSlider(i, st[bk], function (v) { setValue(bk, v); return st[bk]; });
        return true;
      }
      if (UI.sliderHit(L, i, x, y)) { dragging = SLIDERS[i].key; setValue(dragging, UI.sliderValue(L, x)); return true; }
    }
    if (UI.inside(x, y, teethCheck)) { st.showMask = !st.showMask; previewDirty = true; return true; }
    if (UI.inside(x, y, zoomCheck)) { toggleZoom(); return true; }
    if (mouths.length && UI.inside(x, y, clearBtn)) { clearMouths(); return true; }
    var zr = zoomRect();
    if (zr && UI.inside(x, y, zr)) { toggleZoom(); return true; }   // click the inset to hide it
    var hit = UI.previewHit(L, x, y);
    if (hit && !pick) { press = { x0: hit.px, y0: hit.py }; return true; }
    return false;
  };

  self.mouseMove = function (x, y) {
    if (dragging) { setValue(dragging, UI.sliderValue(L, x)); }
  };

  self.mouseUp = function () {
    if (dragging === "tolerance" && mouths.length) { redetectAll(); }
    dragging = null;
    if (press) {   // a click where the button went down (Core has no dragged box)
      var k = mouthAt(press.x0, press.y0);
      if (k >= 0) { removeMouth(k); }
      else { pick = { x: press.x0, y: press.y0, busy: 0 }; }
      press = null;
    }
  };

  // T show teeth, Z zoom inset, C clear all, N next mouth in the zoom,
  // Backspace/Delete remove the zoomed mouth, Left/Right Whiten, Down/Up Brighten.
  self.key = function (k) {
    if (k === "T") { st.showMask = !st.showMask; previewDirty = true; }
    else if (k === "Z") { toggleZoom(); }
    else if (k === "C") { clearMouths(); }
    else if ((k === "Backspace" || k === "Delete") && active >= 0) { removeMouth(active); }
    else if (k === "N" && mouths.length > 1) { active = (active + 1) % mouths.length; rebuildZoom(); previewDirty = true; }
    else if (k === "Left" || k === "Right") { setValue("whiten", st.whiten + (k === "Right" ? 5 : -5)); }
    else if (k === "Up" || k === "Down") { setValue("brighten", st.brighten + (k === "Up" ? 5 : -5)); }
    else { return false; }
    return true;
  };

  self.draw = function (g) {
    if (previewDirty) { rebuildPreview(); }
    UI.drawPreview(g, L, previewImg);
    for (var k = 0; k < mouths.length; k++) {
      var t = mouths[k].det;
      var bx = L.previewX + t.x / W * pw, by = L.previewY + t.y / H * ph;
      var bw = Math.max(2, t.w / W * pw), bh = Math.max(2, t.h / H * ph);
      g.strokeRect(bx - 3, by - 3, bw + 6, bh + 6, k === active ? "#ffd24a" : "#4a90e2", k === active ? 2 : 1);
    }
    var zr = zoomRect();
    if (zr) {
      g.fillRect(zr.x - 2, zr.y - 2, zr.w + 4, zr.h + 4, "#1b1e22");
      g.drawImage(zoom.img, zr.x, zr.y);
      g.strokeRect(zr.x - 2, zr.y - 2, zr.w + 4, zr.h + 4, "#ffd24a", 1);
      g.text(zr.x + 4, zr.y + zr.h - 5, "Mouth " + (active + 1) + " of " + mouths.length +
             (mouths.length > 1 ? "  (N: next)" : "") + "  Z: hide", "#e0e4e8", 8);
    }
    var note = pick ? "Finding the teeth..." :
      msg ? msg + (mouths.length ? "  (" + mouths.length + " marked; click one to remove it)" : "") :
      mouths.length ? mouths.length + " marked. Click another mouth to add it, or a marked one to remove it." :
      "Click the teeth of each person.";
    UI.note(g, L, note, false);
    for (var i = 0; i < SLIDERS.length; i++) { UI.drawSlider(g, L, i, SLIDERS[i].label, st[SLIDERS[i].key]); }
    UI.drawCheck(g, teethCheck, "Show teeth (T)", st.showMask);
    UI.drawCheck(g, zoomCheck, "Zoom (Z)", st.zoom);
    if (mouths.length) { UI.drawButton(g, clearBtn, false, UI.inside(ctx.mouse.x, ctx.mouse.y, clearBtn)); }
  };

  return self;
}});

// ===========================================================================
// Shell: window, tool list, input chaining, edit queue, OK / Cancel
// ===========================================================================

var suiteDoc = app.activeDocument;
var suiteSrc = suiteDoc ? suiteDoc.activeLayer : undefined;
// No layer selected (a freshly opened photo can come up that way): use the only
// top-level pixel layer, if there is just one. Not made active here (no document
// edits in top-level code); the suite makes it active as it builds its layers.
if (suiteDoc && !suiteSrc) {
  var suitePixel = suiteDoc.layers.filter(function (l) {
    return !l.isGroup && !l.isText && !l.isShape && !l.isSmartObject;
  });
  if (suitePixel.length === 1) { suiteSrc = suitePixel[0]; }
}

function suiteIndexOf(list, layer) {
  for (var i = 0; i < list.length; i++) { if (list[i].id === layer.id) { return i; } }
  return -1;
}

if (patchy.ui.unattended) {
  // --run-script and other unattended runs: the tools need their window, so nothing is applied.
  console.log("Patchy Suite Core works in its own window; an unattended run applies nothing.");
} else if (!suiteDoc) {
  app.alert("Open a document first.");
} else if (!suiteSrc || suiteSrc.isGroup || suiteSrc.isText || suiteSrc.isShape) {
  app.alert("Select the photo's pixel layer in the Layers panel first.");
} else if (suiteSrc.isSmartObject) {
  app.alert("This is a Smart Object. Rasterize it first (Layer > Rasterize), then run Patchy Suite Core again.");
} else if (suiteIndexOf(suiteDoc.layers, suiteSrc) < 0) {
  app.alert("Move the photo layer out of its group first (the suite stacks its layers right above it).");
} else {
  suiteMain(suiteDoc, suiteSrc);
}

function suiteMain(doc, src) {
  var entries, fin, leftDown, win, MERGE_WRITE_WEIGHT;   // declared further down; named here first so Qt does not warn that they are used before their declaration
  var W = doc.width, H = doc.height;
  var settings = suiteLoadSettings();
  var SIDE_W = 190, PAD = 16, ROW = 32, CONTROL_ROWS = 4;
  var ITEM_Y = PAD + 34, ITEM_H = 50;
  // Below the preview: the value box above the first slider (30), the control rows,
  // the status note (20) and the buttons (28 + PAD).
  var BELOW = 30 + ROW * CONTROL_ROWS + 20 + 28 + PAD;
  var MIN_W = SIDE_W + 520 + PAD * 2, MIN_H = ITEM_Y + SUITE_TOOLS.length * ITEM_H + 60;

  // First open (no saved size): a 640 px preview, kept on screen (title bar, menu bar
  // and Dock take ~140 px).
  var screen = null;
  try { screen = app.displayInfo()[0]; } catch (e) { /* no screen info */ }
  var WW = settings.w, WH = settings.h;
  if (!WW || !WH) {
    var s0 = Math.max(1, W / 640, H / 448), pw0 = Math.round(W / s0), ph0 = Math.round(H / s0);
    WW = SIDE_W + Math.max(pw0, 520) + PAD * 2;
    WH = PAD + ph0 + BELOW;
  }
  WW = Math.max(MIN_W, WW); WH = Math.max(MIN_H, WH);
  if (screen && screen.width > 0 && screen.height > 0) {
    WW = Math.min(WW, Math.max(MIN_W, screen.width - 40));
    WH = Math.min(WH, Math.max(MIN_H, screen.height - 140));
  }

  // Layout for a window of ww x wh, written into L in place (the tools hold L): the
  // tool list on the left; on the right the preview, as large as fits and centered
  // above the controls, which sit at the bottom.
  var L = { x0: SIDE_W, PAD: PAD, ROW: ROW };
  var pw = 0, ph = 0, scale = 1;
  var okBtn = { w: 90, h: 28, label: "OK" }, cancelBtn = { w: 90, h: 28, label: "Cancel" };
  var previewCheck = { w: 110, h: 18 }, mergeCheck = { w: 120, h: 18 };
  var btnY = 0;
  function layout(ww, wh) {
    WW = ww; WH = wh;
    var areaW = Math.max(64, WW - SIDE_W - PAD * 2), areaH = Math.max(64, WH - PAD - BELOW);
    scale = Math.max(1, W / areaW, H / areaH);
    pw = Math.max(1, Math.round(W / scale)); ph = Math.max(1, Math.round(H / scale));
    L.pw = pw; L.ph = ph;
    L.previewX = SIDE_W + PAD + Math.round((areaW - pw) / 2);
    L.previewY = PAD + Math.round((areaH - ph) / 2);
    L.rowY = WH - BELOW + 30;   // room for the first slider's value box
    L.sx0 = SIDE_W + PAD; L.x1 = WW - PAD;      // a slider row spans these
    var trk = sldTrack(L.sx0, L.x1);
    L.trackX = trk.x; L.trackW = trk.w;
    btnY = WH - 28 - PAD;
    okBtn.x = WW - PAD - okBtn.w; okBtn.y = btnY;
    cancelBtn.x = okBtn.x - cancelBtn.w - 10; cancelBtn.y = btnY;
    previewCheck.x = SIDE_W + PAD; previewCheck.y = btnY + 5;
    mergeCheck.x = SIDE_W + PAD + 120; mergeCheck.y = btnY + 5;
  }
  layout(WW, WH);

  // A selection limits every tool (each one keeps it or carries it in a layer mask).
  var savedSelection = doc.selection.exists ? doc.selection.getMask() : null;
  var selFull = savedSelection ? selectionMaskForDoc(doc) : null;

  var quietFrames = 0;
  var ctx = {
    doc: doc, src: src, W: W, H: H, pw: pw, ph: ph, scale: scale, L: L,   // pw/ph/scale/L/selProxy change on resize
    savedSelection: savedSelection, selFull: selFull,
    selProxy: selFull ? downsampleMask(selFull, W, H, pw, ph) : null,
    mouse: { x: -1, y: -1 },
    quiet: function (n) { quietFrames = Math.max(quietFrames, n); },
    // A new hidden layer right above the result layers of the tools higher in the
    // list and this tool's own layers so far (or the photo layer), with no mask,
    // Normal, 100 %. One edit step. Call it from step(), after prepare() made the
    // tool known (entries[k].tool is set before prepare runs).
    newLayer: function (tool, name) {
      var anchor = src;
      for (var i = 0; i < entries.length; i++) {
        var ls = entries[i].tool ? entries[i].tool.layers() : [];
        if (ls.length) { anchor = ls[ls.length - 1]; }
        if (entries[i].tool === tool) { break; }
      }
      var l = anchor.duplicate();
      l.visible = false;
      l.removeLayerMask();
      l.blendMode = "normal";
      l.opacity = 100;
      l.name = name;
      doc.activeLayer = src;
      return l;
    }
  };

  // One entry per registered tool, in list (= stacking) order.
  var entries = [];
  for (var t = 0; t < SUITE_TOOLS.length; t++) {
    entries.push({ def: SUITE_TOOLS[t], tool: null, sig: null });
  }

  var state = { active: 0, frames: 0, done: false, finishing: false, holder: null, note: "",
                preview: true,     // Preview checkbox: the current tool's effect on/off
                merge: true };     // Merge layers checkbox
  var mergeJob = null;     // flattening the results into the photo layer (OK with Merge)

  // Merging writes the composite into the photo layer, which is exact only when the
  // photo layer shows as is and nothing visible lies below it.
  var mergeBlocker = (function () {
    if (src.getLayerMask()) { return "the photo layer has a mask"; }
    if (src.blendMode !== "normal" || src.opacity < 100) { return "the photo layer is not Normal at 100 %"; }
    var list = doc.layers, si = suiteIndexOf(list, src);
    for (var i = 0; i < si; i++) { if (list[i].visible) { return "there are visible layers below the photo"; } }
    return "";
  })();
  if (mergeBlocker) { state.merge = false; }
  var job = null;          // reading a tool's input (see startInput)
  var hiddenByUs = [];     // layers the input job has hidden, to put back on Cancel

  // Signature of what a tool's input was made from: the versions of the opened
  // tools higher in the list. A tool whose signature changed is stale.
  function signature(k) {
    var s = [];
    for (var i = 0; i < k; i++) { if (entries[i].tool) { s.push(entries[i].def.id + ":" + entries[i].tool.version); } }
    return s.join(",");
  }
  function isStale(k) { return !!entries[k].tool && entries[k].sig !== signature(k); }

  // --- Input: the composite of the photo and the tools higher in the list -------
  // Every visible layer above the photo that is not one of those tools' results is
  // hidden for the read (one per frame), then shown again.
  function startInput(k) {
    var keep = {};
    for (var i = 0; i < k; i++) {
      if (!entries[i].tool) { continue; }
      var ls = entries[i].tool.layers();
      for (var j = 0; j < ls.length; j++) { keep[ls[j].id] = true; }
    }
    var list = doc.layers, si = suiteIndexOf(list, src), hide = [];
    for (i = si + 1; i < list.length; i++) {
      if (list[i].visible && !keep[list[i].id]) { hide.push(list[i]); }
    }
    job = { k: k, hide: hide, i: 0, phase: "announce" };
    state.note = "Preparing " + entries[k].def.name + "...";
  }

  // One step of the input job; returns true if it edited the document.
  function runInput() {
    var e = entries[job.k];
    if (job.phase === "announce") { job.phase = "hide"; return false; }   // the note gets drawn first
    if (job.phase === "hide") {
      if (job.i < job.hide.length) {
        job.hide[job.i].visible = false;
        hiddenByUs.push(job.hide[job.i]);
        job.i++;
        return true;
      }
      job.phase = "read";
      return false;
    }
    if (job.phase === "read") {
      var data = doc.getCompositePixels();
      var full = new Uint8Array(data.data);
      job.input = { img: { x: 0, y: 0, width: W, height: H, data: data.data }, full: full,
                    proxy: downsample(full, W, H, pw, ph) };
      job.sig = signature(job.k);
      job.phase = "restore";
      job.i = 0;
      return false;
    }
    if (job.i < job.hide.length) {   // restore
      job.hide[job.i].visible = true;
      hiddenByUs.splice(suiteIndexOf(hiddenByUs, job.hide[job.i]), 1);
      job.i++;
      return true;
    }
    if (!e.tool) { e.tool = e.def.make(ctx); }
    e.tool.prepare(job.input);
    e.full = job.input.full;   // kept for a new preview size (resize)
    e.sig = job.sig;
    job = null;
    state.note = "";
    return false;
  }

  // The first tool (up to `upTo`) that needs its input read: never opened (only the
  // one asked for) or stale. Tools are rebuilt top-down so each sees fresh input.
  function needsInput(upTo) {
    for (var k = 0; k <= upTo; k++) {
      // OK does not open a tool that was only being looked at.
      if (!entries[k].tool ? (k === state.active && !state.finishing) : isStale(k)) { return k; }
    }
    return -1;
  }

  function runStep(tool) {
    var r = tool.step();
    if (r) { state.holder = r === 2 ? tool : null; quietFrames = Math.max(quietFrames, 1); }
    return r;
  }

  // At most one document edit per frame, chosen in priority order.
  function work() {
    if (mergeJob) { if (runMerge()) { quietFrames = 1; } return; }
    if (fin) { finishNext(); quietFrames = 1; return; }
    if (state.holder) { runStep(state.holder); return; }
    var active = entries[state.active].tool;
    if (active && active.dragging() && !isStale(state.active)) { runStep(active); return; }
    if (job) { if (runInput()) { quietFrames = 1; } return; }
    var k = needsInput(state.finishing ? entries.length - 1 : state.active);
    if (k >= 0) {
      // Finish the edits of the tools above it first, or its input would go stale at once.
      for (var j = 0; j < k; j++) {
        var above = entries[j].tool;
        if (above && above.pending()) { runStep(above); return; }
      }
      startInput(k);
      return;
    }
    if (active && runStep(active)) { return; }
    for (var i = 0; i < entries.length; i++) {
      var tl = entries[i].tool;
      if (tl && tl !== active && tl.pending() && !isStale(i) && runStep(tl)) { return; }
    }
    if (state.finishing) { finalize(); }
  }

  // --- OK / Cancel ---------------------------------------------------------------
  function restoreHidden() {
    for (var i = 0; i < hiddenByUs.length; i++) { try { hiddenByUs[i].visible = true; } catch (e) {} }
    hiddenByUs = [];
  }

  // Everything is built and fresh: name the layers and drop no-ops, one tool per
  // frame (finishNext), then merge or close.
  var fin = null;          // {i, kept, names}: finishing the tools after OK
  function finalize() {
    for (var i = 0; i < entries.length; i++) {
      if (entries[i].tool && entries[i].tool.pending()) { return; }
    }
    fin = { i: 0, kept: [], names: [] };
  }

  function finishNext() {
    while (fin.i < entries.length && !entries[fin.i].tool) { fin.i++; }
    if (fin.i < entries.length) {
      var l = entries[fin.i].tool.finish(true);   // a layer, an array of layers, or null
      if (l && !l.length && l.length !== 0) { l = [l]; }
      if (l && l.length) { fin.kept = fin.kept.concat(l); fin.names.push(entries[fin.i].def.name); }
      fin.i++;
      return;
    }
    var kept = fin.kept, names = fin.names;
    fin = null;
    console.log("Patchy Suite Core applied: " + (names.length ? names.join(", ") : "nothing") +
                (state.merge && kept.length ? " (merged into " + src.name + ")" : "") + ".");
    if (state.merge && kept.length) {
      startMerge(kept);
      return;
    }
    closeOut(kept.length ? kept[kept.length - 1] : src);
  }

  function closeOut(activeLayer) {
    state.done = true;
    closePickerDoc(doc);
    if (savedSelection) { doc.selection.setMask(savedSelection); }
    doc.activeLayer = activeLayer;
    patchy.ui.setStatusMessage("");
    win.close();
  }

  // Merge: hide the other layers above the photo, write the composite into the photo
  // layer, remove the tool layers, show the others again. One edit per frame.
  function startMerge(kept) {
    var keep = {};
    for (var i = 0; i < kept.length; i++) { keep[kept[i].id] = true; }
    var list = doc.layers, si = suiteIndexOf(list, src), hide = [];
    for (i = si + 1; i < list.length; i++) {
      if (list[i].visible && !keep[list[i].id]) { hide.push(list[i]); }
    }
    mergeJob = { kept: kept, hide: hide, i: 0, phase: "hide", done: 0 };
  }

  function runMerge() {
    var m = mergeJob;
    if (m.phase === "hide") {
      if (m.i < m.hide.length) { m.hide[m.i].visible = false; hiddenByUs.push(m.hide[m.i]); m.i++; m.done++; return true; }
      m.phase = "write";
      return false;   // the "Combining..." line gets drawn before the slow write
    }
    if (m.phase === "write") {
      var data = doc.getCompositePixels();
      src.setPixels({ x: 0, y: 0, width: W, height: H, data: data.data });
      m.phase = "remove"; m.i = 0; m.done += MERGE_WRITE_WEIGHT;
      return true;
    }
    if (m.phase === "remove") {
      if (m.i < m.kept.length) { try { m.kept[m.i].remove(); } catch (e) {} m.i++; m.done++; return true; }
      m.phase = "restore"; m.i = 0;
      return false;
    }
    if (m.i < m.hide.length) {
      m.hide[m.i].visible = true;
      hiddenByUs.splice(suiteIndexOf(hiddenByUs, m.hide[m.i]), 1);
      m.i++; m.done++;
      return true;
    }
    mergeJob = null;
    closeOut(src);
    return false;
  }

  // Cancel, Escape and the window's X: the photo goes back to how it was before the
  // run, with no History step and no modified mark (app.discardChanges). The helper
  // document is closed first. If something could not be rolled back, the tools remove
  // their own layers as before.
  function discardEverything() {
    state.done = true;
    closePickerDoc(doc);
    var clean = false;
    try { clean = app.discardChanges(); } catch (e) { clean = false; }
    if (!clean) {
      restoreHidden();
      for (var i = entries.length - 1; i >= 0; i--) {
        if (entries[i].tool) { try { entries[i].tool.finish(false); } catch (e2) {} }
      }
      try { if (savedSelection) { doc.selection.setMask(savedSelection); } } catch (e3) {}
      try { doc.activeLayer = src; } catch (e4) {}
    }
    patchy.ui.setStatusMessage("");
  }

  function cancel() {
    if (state.done || mergeJob || fin) { return; }   // layers are being finished / merged: let it end
    discardEverything();
    win.close();
  }

  function ok() {
    if (state.finishing) { return; }
    var any = false;
    for (var i = 0; i < entries.length; i++) { if (entries[i].tool) { any = true; } }
    if (!any) { cancel(); return; }
    setPreview(true);
    state.finishing = true;
    state.note = "";
  }

  // --- Progress while OK runs ----------------------------------------------------
  // Shares of the bar: updating/finishing the tools, naming them, merging. The merge
  // write (read the composite + write the photo layer) is most of the merge's time.
  var MERGE_WRITE_WEIGHT = 6;

  function applyStatus() {
    var n = 0, ready = 0, label = "Finishing up...";
    for (var i = 0; i < entries.length; i++) {
      var t = entries[i].tool;
      if (!t) { continue; }
      n++;
      var busy = isStale(i) || t.pending() || (job && job.k === i);
      if (!busy) { ready++; }
      else if (label === "Finishing up...") {
        label = (job && job.k === i) || isStale(i) ?
          "Updating " + entries[i].def.name + " (the tools above it changed)..." :
          "Finishing " + entries[i].def.name + "...";
      }
    }
    var settle = state.merge ? 0.55 : 0.85, naming = state.merge ? 0.05 : 0.15;
    if (mergeJob) {
      var m = mergeJob, total = m.hide.length * 2 + MERGE_WRITE_WEIGHT + m.kept.length;
      label = m.phase === "write" ? "Combining everything into \"" + src.name + "\" (this takes a moment)..." :
              m.phase === "hide" ? "Merging: setting other layers aside..." :
              m.phase === "remove" ? "Merging: removing the adjustment layers..." :
              "Merging: putting other layers back...";
      return { label: label, p: settle + naming + (1 - settle - naming) * m.done / Math.max(1, total) };
    }
    if (fin) {
      return { label: "Naming the layers...", p: settle + naming * fin.i / entries.length };
    }
    return { label: label, p: settle * ready / Math.max(1, n) };
  }

  var lastStatus = "";
  function drawApplying(g) {
    var st = applyStatus();
    if (st.label !== lastStatus) { patchy.ui.setStatusMessage("Patchy Suite Core: " + st.label); lastStatus = st.label; }
    var x0 = SIDE_W, w = WW - SIDE_W, cy = L.previewY + ph / 2;
    g.fillRect(x0, 0, w, btnY - 12, "#1f2328");
    g.text(x0 + w / 2 - 95, cy - 40, "Applying adjustments", "#e0e4e8", 14);
    g.text(Math.max(x0 + PAD, x0 + w / 2 - st.label.length * 3.4), cy - 8, st.label, "#9aa4ae", 10);
    var bw = Math.min(420, w - PAD * 4), bx = x0 + (w - bw) / 2, p = Math.max(0, Math.min(1, st.p));
    g.fillRect(bx, cy + 10, bw, 8, "#3a4048");
    g.fillRect(bx, cy + 10, bw * p, 8, "#4a90e2");
    g.text(x0 + w / 2 - 12, cy + 40, Math.round(p * 100) + " %", "#9aa4ae", 10);
    g.text(Math.max(x0 + PAD, x0 + w / 2 - 150), cy + 64,
           mergeJob ? "Almost done. The window closes by itself." : "Esc cancels and keeps your photo as it was.",
           "#6a737d", 9);
  }

  function select(k) {
    if (k < 0 || k >= entries.length || k === state.active || state.finishing) { return; }
    var a = entries[state.active].tool;
    if (a && a.dragging()) { a.mouseUp(); }
    setPreview(true);   // a tool you leave goes back on (the tools below build on it)
    state.active = k;
  }

  // Turn the current tool's effect on or off, on the image and in the window.
  function setPreview(on) {
    state.preview = on;
    var t = entries[state.active].tool;
    if (t) { t.setPreview(on); }
  }

  // --- Window ----------------------------------------------------------------
  // Resizable; Patchy reopens it where it was last closed. The very first time it
  // opens at the right edge of the main screen (scripts can't see Patchy's own window).
  var winOpts = { width: WW, height: WH, title: "Patchy Suite Core", resizable: true, rememberPosition: true };
  if (screen && screen.width > 0) {
    winOpts.x = screen.x + Math.max(0, screen.width - WW - 20);
    winOpts.y = screen.y + 60;
  }
  var win = patchy.ui.createCanvas(winOpts);
  // The window's X (or any close the script did not ask for) cancels: nothing the run
  // made stays behind. OK and Cancel set state.done before they close the window.
  win.onClose = function () {
    if (!state.done) { discardEverything(); }
  };

  // --- Resize --------------------------------------------------------------------
  // The new size is applied once it has settled (no resize event for RESIZE_SETTLE ms)
  // and nothing is half done (an input read, a held queue, a drag, OK): then the
  // layout changes, and every opened tool gets its input at the new preview size, one
  // tool per frame, the current one first. The document is not touched meanwhile.
  var RESIZE_SETTLE = 250;
  var pendingSize = null, resizeQueue = [];
  win.onResize = function (w, h) { pendingSize = { w: w, h: h, at: Date.now() }; };

  function canResize() {
    if (resizeQueue.length || job || state.holder || mergeJob || fin || state.finishing || leftDown || sldEditing()) { return false; }
    for (var i = 0; i < entries.length; i++) {
      if (entries[i].tool && entries[i].tool.dragging()) { return false; }
    }
    return true;
  }

  function applyResize() {
    var w = Math.max(64, pendingSize.w), h = Math.max(64, pendingSize.h);
    pendingSize = null;
    if (w === WW && h === WH) { return; }
    var oldPw = pw, oldPh = ph;
    layout(w, h);
    settings.w = w; settings.h = h;
    suiteSaveSettings(settings);
    ctx.scale = scale;
    if (pw === oldPw && ph === oldPh) {   // only the controls moved
      for (var k = 0; k < entries.length; k++) {
        if (entries[k].tool && entries[k].full) { resizeQueue.push(k); }
      }
    } else {
      ctx.pw = pw; ctx.ph = ph;
      ctx.selProxy = selFull ? downsampleMask(selFull, W, H, pw, ph) : null;
      resizeQueue = [];
      if (entries[state.active].tool && entries[state.active].full) { resizeQueue.push(state.active); }
      for (k = 0; k < entries.length; k++) {
        if (k !== state.active && entries[k].tool && entries[k].full) { resizeQueue.push(k); }
      }
    }
    if (resizeQueue.length) { resizeNext(); }   // the current tool in this frame
  }

  function resizeNext() {
    var k = resizeQueue.shift(), e = entries[k];
    e.tool.resize(downsample(e.full, W, H, pw, ph));
  }

  function inResizeQueue(k) {
    for (var i = 0; i < resizeQueue.length; i++) { if (resizeQueue[i] === k) { return true; } }
    return false;
  }

  // The mouse wheel goes to the current tool (the LUT list scrolls with it).
  win.onWheel = function (x, y, dx, dy) {
    if (state.done || state.finishing || !toolReady()) { return; }
    var t = entries[state.active].tool;
    if (t.wheel) { t.wheel(x, y, dy); }
  };

  function itemRect(k) { return { x: 8, y: ITEM_Y + k * ITEM_H, w: SIDE_W - 16, h: ITEM_H - 6 }; }

  function toolReady() {
    var e = entries[state.active];
    return !!e.tool && !isStale(state.active) && !(job && job.k === state.active) && !inResizeQueue(state.active);
  }

  // A quick second click arrives as a double-click, whose press Patchy's canvas may
  // drop or deliver twice: toggles then lost every other click (user report, Dec 7).
  // So each left click is handled exactly once: a second press soon after one with no
  // release between is ignored (a release lost to a slow edit must not block clicks
  // for good, hence the time limit), and a release with no press seen first is
  // handled as the click.
  var leftDown = false, lastDownAt = 0;

  win.onMouseDown = function (x, y, button) {
    if (button === 2 || button === 4 || state.done) { return; }
    if (leftDown && Date.now() - lastDownAt < 400) { return; }
    leftDown = true;
    lastDownAt = Date.now();
    handleDown(x, y);
  };

  function handleDown(x, y) {
    sldCommit();   // a click anywhere applies a value being typed
    for (var k = 0; k < entries.length; k++) {
      if (UI.inside(x, y, itemRect(k))) { select(k); return; }
    }
    if (UI.inside(x, y, okBtn)) { ok(); return; }
    if (UI.inside(x, y, cancelBtn)) { cancel(); return; }
    if (UI.inside(x, y, previewCheck)) { if (!state.finishing) { setPreview(!state.preview); } return; }
    if (UI.inside(x, y, mergeCheck)) {
      if (mergeBlocker) { state.note = "Can't merge: " + mergeBlocker + "."; }
      else if (!state.finishing) { state.merge = !state.merge; }
      return;
    }
    if (state.frames < 2 || state.finishing || !toolReady()) { return; }
    entries[state.active].tool.mouseDown(x, y);
  }

  win.onMouseMove = function (x, y) {
    ctx.mouse.x = x; ctx.mouse.y = y;
    var t = entries[state.active].tool;
    if (t && !state.done) { t.mouseMove(x, y); }
  };

  win.onMouseUp = function (x, y, button) {
    if (button === 2 || button === 4 || state.done) { return; }
    if (!leftDown) { handleDown(x, y); }   // its press never came
    leftDown = false;
    if (state.done) { return; }
    var t = entries[state.active].tool;
    if (t) { t.mouseUp(); }
  };

  // Tab / 1-9 switch tools, Return OK, Escape Cancel; the rest go to the tool.
  // Patchy names keys as Qt does ("Esc", "Del"); the tools use "Escape" and "Delete".
  function keyName(key) { return key === "Esc" ? "Escape" : (key === "Del" ? "Delete" : key); }
  win.onKeyUp = function (key) { sldKeyUp(keyName(key)); };   // Delete/Backspace: see sldKeyUp
  win.onKeyDown = function (key) {
    key = keyName(key);
    if (state.done) { return; }
    if (sldKey(key)) { return; }   // a slider's value box is being edited
    if (key === "Escape") { cancel(); return; }
    if (key === "Return" || key === "Enter") { ok(); return; }
    if (key === "P") { if (!state.finishing) { setPreview(!state.preview); } return; }
    if (key === "Tab") { select((state.active + 1) % entries.length); return; }
    if (key === "Backtab") { select((state.active + entries.length - 1) % entries.length); return; }
    var n = parseInt(key, 10);
    if (n >= 1 && n <= entries.length && String(n) === key) { select(n - 1); return; }
    if (toolReady() && !state.finishing) { entries[state.active].tool.key(key); }
  };

  function statusOf(k) {
    var e = entries[k];
    if (job && job.k === k) { return "Preparing..."; }
    if (!e.tool) { return "Not used"; }
    if (isStale(k)) { return "Will update"; }
    if (e.tool.isNoop()) { return "Off (nothing to apply)"; }
    return e.tool.summary();
  }

  function drawSidebar(g) {
    g.fillRect(0, 0, SIDE_W, WH, "#1d2025");
    g.text(PAD, PAD + 14, "Adjustments", "#e0e4e8", 11);
    for (var k = 0; k < entries.length; k++) {
      var r = itemRect(k), on = k === state.active, hov = UI.inside(ctx.mouse.x, ctx.mouse.y, r);
      if (on || hov) { g.fillRect(r.x, r.y, r.w, r.h, on ? "#2f3a48" : "#262b31"); }
      if (on) { g.fillRect(r.x, r.y, 3, r.h, "#4a90e2"); }
      var used = !!entries[k].tool && !entries[k].tool.isNoop();
      g.circle(r.x + 14, r.y + 15, 4, used ? "#4a90e2" : "#4a525c", true);
      g.text(r.x + 26, r.y + 19, (k + 1) + "  " + entries[k].def.name, "#e0e4e8", 10);
      var s = statusOf(k);
      if (s.length > 30) { s = s.substring(0, 29) + "..."; }
      g.text(r.x + 26, r.y + 36, s, "#8a949e", 8);
    }
    g.text(PAD, WH - PAD - 20, "Tab: next tool", "#6a737d", 8);
    g.text(PAD, WH - PAD - 6, "Lower tools see the ones above.", "#6a737d", 8);
  }

  win.onFrame = function () {
    if (state.done) { return; }
    // Frames 0-1 only draw (the window must be up before the first edit).
    if (pendingSize && Date.now() - pendingSize.at >= RESIZE_SETTLE && canResize()) { applyResize(); }
    if (resizeQueue.length) { resizeNext(); }   // JS only; the queue waits for it
    else if (state.frames++ >= 2) {
      if (quietFrames > 0) { quietFrames--; }
      else { work(); }
    }
    if (state.done) { return; }

    var g = win.graphics;
    g.clear("#24282e");
    drawSidebar(g);
    if (state.finishing) {
      drawApplying(g);
    } else if (toolReady()) {
      entries[state.active].tool.draw(g);
    } else {
      g.fillRect(L.previewX, L.previewY, pw, ph, "#2b3036");
      g.text(L.previewX + pw / 2 - 60, L.previewY + ph / 2, "Preparing preview...", "#9aa4ae", 10);
    }
    UI.drawCheck(g, previewCheck, "Preview (P)", state.preview);
    UI.drawCheck(g, mergeCheck, mergeBlocker ? "Merge (n/a)" : "Merge layers", state.merge);
    if (state.note && !state.finishing) { g.text(SIDE_W + PAD, btnY - 5, state.note, "#9aa4ae", 9); }
    UI.drawButton(g, cancelBtn, false, UI.inside(ctx.mouse.x, ctx.mouse.y, cancelBtn));
    UI.drawButton(g, okBtn, true, UI.inside(ctx.mouse.x, ctx.mouse.y, okBtn));
  };
}
