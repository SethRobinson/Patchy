#target photoshop
// Where Photoshop puts centred and right-aligned lines that start or end in spaces
// (docs/text-render-calibration.md, "Spaces at a line's ends"): Arial 48 px, Sharp, upright and
// slanted point text, box text, wrapped box lines, tracked spaces. Every layer has its three
// lines on rows far enough apart to measure each line's ink on its own. Creates and closes only its own
// documents. The runner (capture-tracking-just.ps1 -Jsx capture-trailing-space.jsx) prepends
// `var OUT = "<folder>/";`.
app.displayDialogs = DialogModes.NO;
var P = OUT;
var originalRulerUnits = app.preferences.rulerUnits;
var originalTypeUnits = app.preferences.typeUnits;
app.preferences.rulerUnits = Units.PIXELS;
app.preferences.typeUnits = TypeUnits.PIXELS;
var manifest = [];
var log = [];
function openDocuments() {
  var names = [];
  for (var i = 0; i < app.documents.length; i++) names.push(app.documents[i].name);
  return names.join(", ");
}
var before = openDocuments();
function j(v) {
  if (v === null || v === undefined) return "null";
  if (typeof v === "number") return "" + v;
  if (typeof v === "boolean") return v ? "true" : "false";
  if (typeof v === "string") return '"' + v.replace(/\\/g, "\\\\").replace(/"/g, '\\"').replace(/\r/g, "\\r").replace(/\u0003/g, "\\u0003") + '"';
  if (v instanceof Array) { var a = []; for (var i = 0; i < v.length; i++) a.push(j(v[i])); return "[" + a.join(",") + "]"; }
  var o = []; for (var k in v) o.push('"' + k + '":' + j(v[k])); return "{" + o.join(",") + "}";
}
function slant(degrees) {
  // Edit > Transform > Skew of the active layer about its centre.
  var d = new ActionDescriptor();
  var r = new ActionReference();
  r.putEnumerated(charIDToTypeID("Lyr "), charIDToTypeID("Ordn"), charIDToTypeID("Trgt"));
  d.putReference(charIDToTypeID("null"), r);
  d.putEnumerated(charIDToTypeID("FTcs"), charIDToTypeID("QCSt"), charIDToTypeID("Qcsa"));
  var s = new ActionDescriptor();
  s.putUnitDouble(charIDToTypeID("Hrzn"), charIDToTypeID("#Ang"), degrees);
  s.putUnitDouble(charIDToTypeID("Vrtc"), charIDToTypeID("#Ang"), 0);
  d.putObject(charIDToTypeID("Skew"), charIDToTypeID("Pnt "), s);
  executeAction(charIDToTypeID("Trnf"), d, DialogModes.NO);
}
function capture(c) {
  var doc = app.documents.add(500, 260, 72, c.name, NewDocumentMode.RGB, DocumentFill.WHITE);
  try {
    var layer = doc.artLayers.add();
    layer.kind = LayerKind.TEXT;
    var ti = layer.textItem;
    if (c.box) {
      ti.kind = TextType.PARAGRAPHTEXT;
      ti.width = c.box[2];
      ti.height = c.box[3];
    }
    ti.font = "ArialMT";
    ti.size = 48;
    ti.antiAliasMethod = AntiAlias.SHARP;
    var black = new SolidColor();
    black.rgb.red = 0; black.rgb.green = 0; black.rgb.blue = 0;
    ti.color = black;
    ti.contents = c.text;
    ti.justification = c.justify;
    ti.tracking = c.tracking || 0;
    ti.useAutoLeading = false;
    ti.leading = 64;
    ti.position = c.box ? [c.box[0], c.box[1]] : [250, 70];
    if (c.slant) slant(c.slant);
    var b = layer.bounds;
    var info = {name: c.name, text: c.text, justify: c.justifyName, tracking: c.tracking || 0, slant: c.slant || 0,
                layerBounds: [b[0].value, b[1].value, b[2].value, b[3].value]};
    if (c.box) info.box = c.box;
    manifest.push(j(info));
    var opts = new PhotoshopSaveOptions();
    opts.layers = true;
    opts.embedColorProfile = false;
    doc.saveAs(new File(P + c.name + ".psd"), opts, true, Extension.LOWERCASE);
  } catch (e) {
    log.push(c.name + " FAILED: " + e);
  }
  doc.close(SaveOptions.DONOTSAVECHANGES);
  $.sleep(300);  // pace document creation (docs/photoshop-com.md)
}
var justs = [["center", Justification.CENTER], ["right", Justification.RIGHT]];
// The reference lines carry no outer space; the others differ from them only by it.
var texts = [
  ["none", "HHHHHH\rHEH\rHEH"],
  ["trail1", "HHHHHH\rHEH \rHEH"],
  ["trail3", "HHHHHH\rHEH   \rHEH   "],
  ["lead3", "HHHHHH\r   HEH\rHEH"],
  ["both", "HHHHHH\r   HEH   \r   HEH "],
  ["widest", "HEH\rHHHHHH   \rHEH"]
];
var cases = [];
for (var ji = 0; ji < justs.length; ji++) {
  for (var t = 0; t < texts.length; t++) {
    var tail = justs[ji][0] + "_" + texts[t][0];
    cases.push({name: "point_" + tail, text: texts[t][1], justify: justs[ji][1], justifyName: justs[ji][0]});
    cases.push({name: "slant_" + tail, text: texts[t][1], justify: justs[ji][1], justifyName: justs[ji][0], slant: -15});
    cases.push({name: "box_" + tail, text: texts[t][1], justify: justs[ji][1], justifyName: justs[ji][0],
                box: [50, 30, 400, 215]});
  }
  // Tracked spaces, and box lines that wrap at a run of spaces.
  cases.push({name: "point_" + justs[ji][0] + "_track200", text: "HHHHHH\rHEH   \rHEH", tracking: 200,
              justify: justs[ji][1], justifyName: justs[ji][0]});
  cases.push({name: "box_" + justs[ji][0] + "_track200", text: "HHHHHH\rHEH   \rHEH", tracking: 200,
              justify: justs[ji][1], justifyName: justs[ji][0], box: [30, 30, 440, 215]});
  cases.push({name: "box_" + justs[ji][0] + "_wrap", text: "HHHHHH   HEHEHEH   HEH", justify: justs[ji][1],
              justifyName: justs[ji][0], box: [50, 30, 300, 215]});
}
// Justify Last modes, soft returns (U+0003 in Photoshop's text), and other spaces at a line's end.
var lasts = [["justcenter", Justification.CENTERJUSTIFIED], ["justright", Justification.RIGHTJUSTIFIED]];
for (var li = 0; li < lasts.length; li++) {
  cases.push({name: "box_" + lasts[li][0] + "_trail3", text: "HHHHHH\rHEH   \rHEH", justify: lasts[li][1],
              justifyName: lasts[li][0], box: [50, 30, 400, 215]});
}
var ends = [["soft", "HHHHHH\u0003HEH   \u0003HEH"], ["nbsp", "HHHHHH\rHEH\u00a0\u00a0\u00a0\rHEH"],
            ["ideographic", "HHHHHH\rHEH\u3000\rHEH"]];
for (var ei = 0; ei < ends.length; ei++) {
  cases.push({name: "point_center_" + ends[ei][0], text: ends[ei][1], justify: Justification.CENTER, justifyName: "center"});
  cases.push({name: "box_center_" + ends[ei][0], text: ends[ei][1], justify: Justification.CENTER, justifyName: "center",
              box: [50, 30, 400, 215]});
}
// The first line, which holds the layer's anchor, ending in tracked spaces.
for (var fi = 0; fi < justs.length; fi++) {
  cases.push({name: "point_" + justs[fi][0] + "_firsttrack200", text: "HEH   \rHHHHHH", tracking: 200,
              justify: justs[fi][1], justifyName: justs[fi][0]});
}
for (var i = 0; i < cases.length; i++) capture(cases[i]);
app.preferences.rulerUnits = originalRulerUnits;
app.preferences.typeUnits = originalTypeUnits;
var mf = new File(P + "manifest.jsonl"); mf.encoding = "UTF-8"; mf.open("w"); mf.write(manifest.join("\n") + "\n"); mf.close();
var lg = new File(P + "capture-log.txt"); lg.encoding = "UTF-8"; lg.open("w"); lg.write(log.join("\n") + "\n"); lg.close();
"done " + manifest.length + " cases, " + log.length + " log lines; open before [" + before + "] after [" + openDocuments() + "]";
