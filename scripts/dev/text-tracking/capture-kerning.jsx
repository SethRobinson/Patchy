#target photoshop
// How Photoshop draws manual kerning (docs/text-render-calibration-kerning.md): Arial 100 px, Sharp, one
// setting per document: point, box and vertical text. `runs` gives [from, to, {style}] over the base
// style; `kern` is the manual number in 1/1000 em. With FIXTURE set it makes the committed
// test-fixtures/psd/photoshop-text-kerning.psd instead: one document with a layer per case.
// Creates and closes only its own documents. The runner (capture-tracking-just.ps1
// -Jsx capture-kerning.jsx) prepends `var OUT = "<folder>/";`.
app.displayDialogs = DialogModes.NO;
var P = OUT;
var originalRulerUnits = app.preferences.rulerUnits;
var originalTypeUnits = app.preferences.typeUnits;
app.preferences.rulerUnits = Units.PIXELS;
app.preferences.typeUnits = TypeUnits.PIXELS;
var manifest = [];
var log = [];
function tid(s) { return stringIDToTypeID(s); }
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
  if (typeof v === "string") {
    var s = "";
    for (var i = 0; i < v.length; i++) {
      var c = v.charCodeAt(i);
      if (c === 34 || c === 92) s += "\\" + v.charAt(i);
      else if (c < 32 || c > 126) s += "\\u" + ("0000" + c.toString(16)).slice(-4);
      else s += v.charAt(i);
    }
    return '"' + s + '"';
  }
  if (v instanceof Array) { var a = []; for (var k = 0; k < v.length; k++) a.push(j(v[k])); return "[" + a.join(",") + "]"; }
  var o = []; for (var n in v) o.push('"' + n + '":' + j(v[n])); return "{" + o.join(",") + "}";
}
function layerRef(doc) {
  var ref = new ActionReference();
  ref.putIdentifier(charIDToTypeID("Lyr "), doc.activeLayer.id);
  return ref;
}
function copyInto(target, source) {
  // A descriptor is copied through its stream: the getters hand out live objects.
  target.fromStream(source.toStream());
  return target;
}
function styleWith(base, change) {
  var ts = copyInto(new ActionDescriptor(), base);
  if (change.auto !== undefined) ts.putEnumerated(tid("autoKern"), tid("autoKern"), tid(change.auto));
  if (change.tracking !== undefined) ts.putInteger(tid("tracking"), change.tracking);
  if (change.hscale !== undefined) ts.putDouble(tid("horizontalScale"), change.hscale);
  if (change.vscale !== undefined) ts.putDouble(tid("verticalScale"), change.vscale);
  if (change.script !== undefined) ts.putEnumerated(tid("baseline"), tid("baseline"), tid(change.script));
  if (change.caps !== undefined) ts.putEnumerated(tid("fontCaps"), tid("fontCaps"), tid(change.caps));
  if (change.fauxBold !== undefined) ts.putBoolean(tid("syntheticBold"), change.fauxBold);
  if (change.size !== undefined) {
    ts.putUnitDouble(tid("size"), tid("pixelsUnit"), change.size);
    if (ts.hasKey(tid("impliedFontSize"))) ts.putUnitDouble(tid("impliedFontSize"), tid("pixelsUnit"), change.size);
  }
  if (change.rotated) ts.putEnumerated(tid("baselineDirection"), tid("baselineDirection"), tid("rotated"));
  if (change.color) {
    var c = new ActionDescriptor();
    c.putDouble(charIDToTypeID("Rd  "), change.color[0]);
    c.putDouble(charIDToTypeID("Grn "), change.color[1]);
    c.putDouble(charIDToTypeID("Bl  "), change.color[2]);
    ts.putObject(charIDToTypeID("Clr "), charIDToTypeID("RGBC"), c);
  }
  return ts;
}
function setRuns(doc, length, runs) {
  var key = executeActionGet(layerRef(doc)).getObjectValue(tid("textKey"));
  var base = key.getList(tid("textStyleRange")).getObjectValue(0).getObjectValue(tid("textStyle"));
  var list = new ActionList();
  for (var i = 0; i < runs.length; i++) {
    var r = new ActionDescriptor();
    r.putInteger(tid("from"), runs[i][0]);
    r.putInteger(tid("to"), i === runs.length - 1 ? length + 1 : runs[i][1]);
    r.putObject(tid("textStyle"), tid("textStyle"), styleWith(base, runs[i][2]));
    list.putObject(tid("textStyleRange"), r);
  }
  key.putList(tid("textStyleRange"), list);
  // The manual number is not a textStyle key: kerningRange [from, to) holds the kern after each of its
  // letters, and sets their kerning to manual.
  var kerns = new ActionList();
  for (var k = 0; k < runs.length; k++) {
    if (runs[k][2].kern === undefined) continue;
    var kr = new ActionDescriptor();
    kr.putInteger(tid("from"), runs[k][0]);
    kr.putInteger(tid("to"), runs[k][1]);
    kr.putInteger(tid("kerning"), runs[k][2].kern);
    kerns.putObject(tid("kerningRange"), kr);
  }
  if (kerns.count > 0) key.putList(tid("kerningRange"), kerns);
  var set = new ActionDescriptor();
  var ref = new ActionReference();
  ref.putEnumerated(tid("textLayer"), tid("ordinal"), tid("targetEnum"));
  set.putReference(tid("null"), ref);
  set.putObject(tid("to"), tid("textLayer"), key);
  executeAction(tid("set"), set, DialogModes.NO);
}
function readRuns(doc) {
  var key = executeActionGet(layerRef(doc)).getObjectValue(tid("textKey"));
  var list = key.getList(tid("textStyleRange"));
  var out = [];
  for (var i = 0; i < list.count; i++) {
    var r = list.getObjectValue(i);
    var ts = r.getObjectValue(tid("textStyle"));
    out.push([r.getInteger(tid("from")), r.getInteger(tid("to")),
              ts.hasKey(tid("autoKern")) ? typeIDToStringID(ts.getEnumerationValue(tid("autoKern"))) : "",
              ts.hasKey(tid("tracking")) ? ts.getInteger(tid("tracking")) : null]);
  }
  return out;
}
function readKerns(doc) {
  var key = executeActionGet(layerRef(doc)).getObjectValue(tid("textKey"));
  var list = key.getList(tid("kerningRange"));
  var out = [];
  for (var i = 0; i < list.count; i++) {
    var r = list.getObjectValue(i);
    out.push([r.getInteger(tid("from")), r.getInteger(tid("to")), r.getInteger(tid("kerning"))]);
  }
  return out;
}
function capture(c) {
  var w = c.width || 1000, h = c.height || 260;
  var doc = app.documents.add(w, h, 72, c.name, NewDocumentMode.RGB, DocumentFill.WHITE);
  try {
    var layer = doc.artLayers.add();
    layer.kind = LayerKind.TEXT;
    var ti = layer.textItem;
    if (c.box) { ti.kind = TextType.PARAGRAPHTEXT; ti.width = c.box[2]; ti.height = c.box[3]; }
    ti.font = c.font || "ArialMT";
    ti.size = c.size || 100;
    ti.antiAliasMethod = AntiAlias.SHARP;
    var black = new SolidColor();
    black.rgb.red = 0; black.rgb.green = 0; black.rgb.blue = 0;
    ti.color = black;
    ti.contents = c.text;
    if (c.vertical) ti.direction = Direction.VERTICAL;
    ti.justification = c.justify || Justification.LEFT;
    ti.position = c.box ? [c.box[0], c.box[1]] : (c.at || [100, 140]);
    if (c.runs) setRuns(doc, c.text.length, c.runs);
    var b = layer.bounds;
    var info = {name: c.name, text: c.text, justify: c.justifyName || "left", font: c.font || "ArialMT", size: c.size || 100,
                vertical: !!c.vertical, set: c.runs || [], read: readRuns(doc), kerns: readKerns(doc),
                bounds: [b[0].value, b[1].value, b[2].value, b[3].value]};
    if (c.box) info.box = c.box;
    manifest.push(j(info));
    var opts = new PhotoshopSaveOptions();
    opts.layers = true;
    opts.embedColorProfile = false;
    doc.saveAs(new File(P + c.name + ".psd"), opts, true, Extension.LOWERCASE);
    var png = new PNGSaveOptions();
    doc.saveAs(new File(P + c.name + ".png"), png, true, Extension.LOWERCASE);
  } catch (e) {
    log.push(c.name + " FAILED: " + e + " line " + e.line);
  }
  doc.close(SaveOptions.DONOTSAVECHANGES);
  $.sleep(300);  // pace document creation (docs/photoshop-com.md)
}
var JUSTIFY = {left: Justification.LEFT, center: Justification.CENTER, right: Justification.RIGHT,
               justify: Justification.LEFTJUSTIFIED, justifyAll: Justification.FULLYJUSTIFIED};
var CASES = [
 {name:"metrics", text:"HAVH"},
 {name:"manual0_all", text:"HAVH", runs:[[0,4,{kern:0}]]},
 {name:"manual_m74_A", text:"HAVH", runs:[[0,1,{}],[1,2,{kern:-74}],[2,4,{}]]},
 {name:"manual_m200_A", text:"HAVH", runs:[[0,1,{}],[1,2,{kern:-200}],[2,4,{}]]},
 {name:"manual_p200_A", text:"HAVH", runs:[[0,1,{}],[1,2,{kern:200}],[2,4,{}]]},
 {name:"manual_p200_V", text:"HAVH", runs:[[0,2,{}],[2,3,{kern:200}],[3,4,{}]]},
 {name:"manual0_A", text:"HAVH", runs:[[0,1,{}],[1,2,{kern:0}],[2,4,{}]]},
 {name:"manual0_V", text:"HAVH", runs:[[0,2,{}],[2,3,{kern:0}],[3,4,{}]]},
 {name:"prevpair_metrics", text:"TAVAT"},
 {name:"prevpair_m0_A", text:"TAVAT", runs:[[0,1,{}],[1,2,{kern:0}],[2,5,{}]]},
 {name:"prevpair_m0_all", text:"TAVAT", runs:[[0,5,{kern:0}]]},
 {name:"color_split", text:"TAVAT", runs:[[0,1,{}],[1,2,{color:[255,0,0]}],[2,5,{}]]},
 {name:"uniform_p100", text:"HAVH", runs:[[0,4,{kern:100}]]},
 {name:"uniform_p100_track100", text:"HAVH", runs:[[0,4,{kern:100,tracking:100}]]},
 {name:"uniform_p100_hscale200", text:"HAVH", runs:[[0,4,{kern:100,hscale:200}]]},
 {name:"uniform_p100_vscale200", text:"HAVH", runs:[[0,4,{kern:100,vscale:200}]]},
 {name:"uniform_p100_sub", text:"HAVH", runs:[[0,4,{kern:100,script:"subScript"}]]},
 {name:"uniform_p0_sub", text:"HAVH", runs:[[0,4,{kern:0,script:"subScript"}]]},
 {name:"uniform_p100_fauxbold", text:"HAVH", runs:[[0,4,{kern:100,fauxBold:true}]]},
 {name:"uniform_p0_fauxbold", text:"HAVH", runs:[[0,4,{kern:0,fauxBold:true}]]},
 {name:"size_mix", text:"HAVH", runs:[[0,1,{}],[1,2,{kern:200}],[2,4,{size:50}]]},
 {name:"size_mix2", text:"HAVH", runs:[[0,1,{}],[1,2,{kern:200,size:50}],[2,4,{}]]},
 {name:"center_last500", text:"HAVH", justifyName:"center", at:[500,140], runs:[[0,3,{}],[3,4,{kern:500}]]},
 {name:"center_metrics", text:"HAVH", justifyName:"center", at:[500,140]},
 {name:"right_last500", text:"HAVH", justifyName:"right", at:[700,140], runs:[[0,3,{}],[3,4,{kern:500}]]},
 {name:"right_metrics", text:"HAVH", justifyName:"right", at:[700,140]},
 {name:"center_A200", text:"HAVH", justifyName:"center", at:[500,140], runs:[[0,1,{}],[1,2,{kern:200}],[2,4,{}]]},
 {name:"center_all500", text:"HAVH", justifyName:"center", at:[500,140], runs:[[0,4,{kern:500}]]},
 {name:"space_kern", text:"HA VH", runs:[[0,2,{}],[2,3,{kern:300}],[3,5,{}]]},
 {name:"space_kern_A", text:"HA VH", runs:[[0,1,{}],[1,2,{kern:300}],[2,5,{}]]},
 {name:"v_up_metrics", text:"HAVH", vertical:true, at:[130,60], width:260, height:700},
 {name:"v_up_m0", text:"HAVH", vertical:true, at:[130,60], width:260, height:700, runs:[[0,4,{kern:0}]]},
 {name:"v_up_p200_A", text:"HAVH", vertical:true, at:[130,60], width:260, height:700, runs:[[0,1,{}],[1,2,{kern:200}],[2,4,{}]]},
 {name:"v_up_m200_A", text:"HAVH", vertical:true, at:[130,60], width:260, height:700, runs:[[0,1,{}],[1,2,{kern:-200}],[2,4,{}]]},
 {name:"v_up_p200_last_center", text:"HAVH", vertical:true, justifyName:"center", at:[130,350], width:260, height:700, runs:[[0,3,{}],[3,4,{kern:200}]]},
 {name:"v_up_center", text:"HAVH", vertical:true, justifyName:"center", at:[130,350], width:260, height:700},
 {name:"v_rot_metrics", text:"HAVH", vertical:true, at:[130,60], width:260, height:700, runs:[[0,4,{rotated:true}]]},
 {name:"v_rot_m0", text:"HAVH", vertical:true, at:[130,60], width:260, height:700, runs:[[0,4,{rotated:true,kern:0}]]},
 {name:"v_rot_p200_A", text:"HAVH", vertical:true, at:[130,60], width:260, height:700, runs:[[0,1,{rotated:true}],[1,2,{rotated:true,kern:200}],[2,4,{rotated:true}]]},
 {name:"v_up_p200_A_t100", text:"HAVH", vertical:true, at:[130,60], width:260, height:800, runs:[[0,4,{tracking:100}]] },
 {name:"v_up_p200_A_v200", text:"HAVH", vertical:true, at:[130,60], width:260, height:1100, runs:[[0,1,{vscale:200}],[1,2,{kern:200,vscale:200}],[2,4,{vscale:200}]]},
 {name:"b_left", text:"HAVH AVAH HAVH", box:[60,40,440,260], width:600, height:340, size:60},
 {name:"b_left_p200_A", text:"HAVH AVAH HAVH", box:[60,40,440,260], width:600, height:340, size:60, runs:[[0,1,{}],[1,2,{kern:200}],[2,14,{}]]},
 {name:"b_right_lastH", text:"HAVH AVAH HAVH", box:[60,40,440,260], width:600, height:340, size:60, justifyName:"right", runs:[[0,8,{}],[8,9,{kern:500}],[9,14,{}]]},
 {name:"b_right", text:"HAVH AVAH HAVH", box:[60,40,440,260], width:600, height:340, size:60, justifyName:"right"},
 {name:"b_right_last", text:"HAVH AVAH HAVH", box:[60,40,440,260], width:600, height:340, size:60, justifyName:"right", runs:[[0,13,{}],[13,14,{kern:500}]]},
 {name:"b_center_last", text:"HAVH AVAH HAVH", box:[60,40,440,260], width:600, height:340, size:60, justifyName:"center", runs:[[0,13,{}],[13,14,{kern:500}]]},
 {name:"b_center", text:"HAVH AVAH HAVH", box:[60,40,440,260], width:600, height:340, size:60, justifyName:"center"},
 {name:"b_just", text:"HAVH AVAH HAVH", box:[60,40,440,260], width:600, height:340, size:60, justifyName:"justify"},
 {name:"b_just_p200", text:"HAVH AVAH HAVH", box:[60,40,440,260], width:600, height:340, size:60, justifyName:"justify", runs:[[0,1,{}],[1,2,{kern:200}],[2,14,{}]]},
 {name:"b_just_lastH", text:"HAVH AVAH HAVH", box:[60,40,440,260], width:600, height:340, size:60, justifyName:"justify", runs:[[0,8,{}],[8,9,{kern:500}],[9,14,{}]]},
 {name:"b_justall_last", text:"HAVH AVAH HAVH", box:[60,40,440,260], width:600, height:340, size:60, justifyName:"justifyAll", runs:[[0,13,{}],[13,14,{kern:500}]]},
 {name:"b_wrap_all200", text:"HAVH AVAH HAVH", box:[60,40,440,260], width:600, height:340, size:60, runs:[[0,14,{kern:200}]]},
 {name:"b_wrap_fit", text:"HAVH AVAH HAVH", box:[60,40,365,260], width:600, height:340, size:60},
 {name:"b_wrap_fit_last", text:"HAVH AVAH HAVH", box:[60,40,365,260], width:600, height:340, size:60, runs:[[0,8,{}],[8,9,{kern:500}],[9,14,{}]]},
 {name:"caps_m100", text:"havh", runs:[[0,1,{caps:"smallCaps"}],[1,2,{caps:"smallCaps",kern:100}],[2,4,{caps:"smallCaps"}]]},
 {name:"caps_metrics", text:"havh", runs:[[0,4,{caps:"smallCaps"}]]},
 {name:"lig_metrics", text:"Hfi fl", font:"Calibri"},
 {name:"lig_m0", text:"Hfi fl", font:"Calibri", runs:[[0,6,{kern:0}]]},
 {name:"lig_p100", text:"Hfi fl", font:"Calibri", runs:[[0,1,{}],[1,2,{kern:100}],[2,6,{}]]}
];
var FIXTURE_CASES = [
 {name:"metrics", text:"HAVH"},
 {name:"none", text:"HAVH", runs:[[0,4,{kern:0}]]},
 {name:"A-200", text:"HAVH", runs:[[0,1,{}],[1,2,{kern:-200}],[2,4,{}]]},
 {name:"A+200", text:"HAVH", runs:[[0,1,{}],[1,2,{kern:200}],[2,4,{}]]},
 {name:"V+200", text:"HAVH", runs:[[0,2,{}],[2,3,{kern:200}],[3,4,{}]]},
 {name:"all+100 tracked", text:"HAVH", runs:[[0,4,{kern:100,tracking:100}]]},
 {name:"all+100 wide", text:"HAVH", runs:[[0,4,{kern:100,hscale:200}]]},
 {name:"all+100 subscript", text:"HAVH", runs:[[0,4,{kern:100,script:"subScript"}]]},
 {name:"A+200 half size", text:"HAVH", runs:[[0,1,{}],[1,2,{kern:200,size:30}],[2,4,{}]]},
 {name:"center", text:"HAVH", justifyName:"center"},
 {name:"center last+500", text:"HAVH", justifyName:"center", runs:[[0,3,{}],[3,4,{kern:500}]]},
 {name:"vertical", text:"HAVH", vertical:true},
 {name:"vertical A+200", text:"HAVH", vertical:true, runs:[[0,1,{}],[1,2,{kern:200}],[2,4,{}]]}
];
function typeInto(doc, c, size, at) {
  var layer = doc.artLayers.add();
  layer.kind = LayerKind.TEXT;
  layer.name = c.name;
  var ti = layer.textItem;
  ti.font = "ArialMT";
  ti.size = size;
  ti.antiAliasMethod = AntiAlias.SHARP;
  var black = new SolidColor();
  black.rgb.red = 0; black.rgb.green = 0; black.rgb.blue = 0;
  ti.color = black;
  ti.contents = c.text;
  if (c.vertical) ti.direction = Direction.VERTICAL;
  ti.justification = JUSTIFY[c.justifyName || "left"];
  ti.position = at;
  if (c.runs) setRuns(doc, c.text.length, c.runs);
  layer.name = c.name;
}
if (typeof FIXTURE !== "undefined") {
  var fixture = app.documents.add(520, 1010, 72, "kerning", NewDocumentMode.RGB, DocumentFill.TRANSPARENT);
  try {
    for (var f = 0; f < FIXTURE_CASES.length; f++) {
      var fc = FIXTURE_CASES[f];
      typeInto(fixture, fc, 60, fc.vertical ? [f === 11 ? 350 : 450, 40] : [fc.justifyName ? 200 : 20, 70 + f * 85]);
      manifest.push(j({name: fc.name, read: readRuns(fixture), kerns: readKerns(fixture)}));
    }
    var fixtureOptions = new PhotoshopSaveOptions();
    fixtureOptions.layers = true;
    fixtureOptions.embedColorProfile = false;
    fixture.saveAs(new File(P + "photoshop-text-kerning.psd"), fixtureOptions, true, Extension.LOWERCASE);
  } catch (e) {
    log.push("fixture FAILED: " + e + " line " + e.line);
  }
  fixture.close(SaveOptions.DONOTSAVECHANGES);
} else {
  for (var i = 0; i < CASES.length; i++) {
    CASES[i].justify = JUSTIFY[CASES[i].justifyName || "left"];
    capture(CASES[i]);
  }
}
app.preferences.rulerUnits = originalRulerUnits;
app.preferences.typeUnits = originalTypeUnits;
var mf = new File(P + "manifest.jsonl"); mf.encoding = "UTF-8"; mf.open("w"); mf.write(manifest.join("\n") + "\n"); mf.close();
var lg = new File(P + "capture-log.txt"); lg.encoding = "UTF-8"; lg.open("w"); lg.write(log.join("\n") + "\n"); lg.close();
"done " + manifest.length + " cases, " + log.length + " log lines; open before [" + before + "] after [" + openDocuments() + "]";
