# Captures test-fixtures/psd/photoshop-text-surrogates.psd: type layers whose text has characters
# outside the basic plane, which Photoshop stores as two UTF-16 units: an emoji followed by letters
# with their own face, size, color and manual kerning, emoji made of several characters (skin tone,
# joined family, flag), a rare ideograph, and two paragraphs with their own alignment. Photoshop
# over COM, one task-owned document; capture.log records the text and its ranges as Photoshop reads
# them back (range ends count UTF-16 units).
#   powershell -Command "& scripts\dev\txt2\ps-capture-surrogates.ps1 -OutDir <dir>"
param([Parameter(Mandatory = $true)][string]$OutDir)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force $OutDir | Out-Null
$outJs = $OutDir -replace '\\', '/'
$app = New-Object -ComObject Photoshop.Application
$jsx = @"
app.displayDialogs = DialogModes.NO;
try { app.preferences.rulerUnits = Units.PIXELS; } catch (e) {}
try { app.preferences.typeUnits = TypeUnits.PIXELS; } catch (e) {}
var OUT = "$outJs";
var log = ['version ' + app.version];
function tid(s) { return stringIDToTypeID(s); }
function openNames() { var n = []; for (var i = 0; i < app.documents.length; i++) { n.push(app.documents[i].name); } return n.join(' | '); }
function hex(s) { var o = []; for (var i = 0; i < s.length; i++) { o.push(('000' + s.charCodeAt(i).toString(16)).slice(-4)); } return o.join(' '); }
log.push('open before: ' + openNames());
var doc = app.documents.add(420, 300, 72, 'text-surrogates', NewDocumentMode.RGB, DocumentFill.WHITE);
function addLayer(label, text, x, y) {
  var L = doc.artLayers.add(); L.kind = LayerKind.TEXT; L.name = label;
  var t = L.textItem; t.kind = TextType.POINTTEXT;
  t.font = 'ArialMT'; t.size = 32; t.contents = text;
  t.position = [x, y];
  doc.activeLayer = L;
  return L;
}
function layerRef() { var ref = new ActionReference(); ref.putEnumerated(tid('textLayer'), tid('ordinal'), tid('targetEnum')); return ref; }
function textKey() { var ref = new ActionReference(); ref.putEnumerated(charIDToTypeID('Lyr '), charIDToTypeID('Ordn'), charIDToTypeID('Trgt')); return executeActionGet(ref).getObjectValue(tid('textKey')); }
// Gives the units from..to of the active layer their own style (the rest keeps its own).
function styleRange(from, to, fill) {
  var d = textKey();
  var old = d.getList(tid('textStyleRange'));
  var list = new ActionList();
  for (var i = 0; i < old.count; i++) {
    var r = old.getObjectValue(i);
    var a = r.getInteger(tid('from')), b = r.getInteger(tid('to'));
    var cuts = [[a, Math.min(b, from), false], [Math.max(a, from), Math.min(b, to), true], [Math.max(a, to), b, false]];
    for (var c = 0; c < cuts.length; c++) {
      if (cuts[c][1] <= cuts[c][0]) { continue; }
      var style = r.getObjectValue(tid('textStyle'));
      if (cuts[c][2]) { fill(style); }
      var piece = new ActionDescriptor();
      piece.putInteger(tid('from'), cuts[c][0]); piece.putInteger(tid('to'), cuts[c][1]);
      piece.putObject(tid('textStyle'), tid('textStyle'), style);
      list.putObject(tid('textStyleRange'), piece);
    }
  }
  var text = new ActionDescriptor(); text.putList(tid('textStyleRange'), list);
  var desc = new ActionDescriptor(); desc.putReference(tid('null'), layerRef());
  desc.putObject(tid('to'), tid('textLayer'), text);
  executeAction(tid('set'), desc, DialogModes.NO);
}
function rgb(r, g, b) { var c = new ActionDescriptor(); c.putDouble(tid('red'), r); c.putDouble(tid('grain'), g); c.putDouble(tid('blue'), b); return c; }
function accent(style) {
  style.putString(tid('fontPostScriptName'), 'Arial-BoldMT');
  style.putString(tid('fontName'), 'Arial'); style.putString(tid('fontStyleName'), 'Bold');
  style.putUnitDouble(tid('size'), tid('pixelsUnit'), 44);
  style.putUnitDouble(tid('impliedFontSize'), tid('pixelsUnit'), 44);
  style.putObject(tid('color'), tid('RGBColor'), rgb(200, 30, 40));
}
// The manual number lives beside the styles: the gap after each letter from..to.
function kern(from, to, number) {
  var r = new ActionDescriptor(); r.putInteger(tid('from'), from); r.putInteger(tid('to'), to); r.putInteger(tid('kerning'), number);
  var list = new ActionList(); list.putObject(tid('kerningRange'), r);
  var text = textKey(); text.putList(tid('kerningRange'), list);
  var desc = new ActionDescriptor(); desc.putReference(tid('null'), layerRef());
  desc.putObject(tid('to'), tid('textLayer'), text);
  executeAction(tid('set'), desc, DialogModes.NO);
}
// Gives the paragraphs from..to of the active layer another alignment.
function alignRange(from, to, align) {
  var text = textKey(), old = text.getList(tid('paragraphStyleRange')), list = new ActionList();
  for (var i = 0; i < old.count; i++) {
    var r = old.getObjectValue(i);
    if (r.getInteger(tid('from')) >= from && r.getInteger(tid('to')) <= to) {
      var style = r.getObjectValue(tid('paragraphStyle'));
      style.putEnumerated(tid('align'), tid('alignmentType'), tid(align));
      r.putObject(tid('paragraphStyle'), tid('paragraphStyle'), style);
    }
    list.putObject(tid('paragraphStyleRange'), r);
  }
  text.putList(tid('paragraphStyleRange'), list);
  var desc = new ActionDescriptor(); desc.putReference(tid('null'), layerRef());
  desc.putObject(tid('to'), tid('textLayer'), text);
  executeAction(tid('set'), desc, DialogModes.NO);
}
function describe(L) {
  doc.activeLayer = L;
  var d = textKey();
  var out = L.name + ': text=' + hex(d.getString(tid('textKey')));
  var ranges = d.getList(tid('textStyleRange'));
  for (var r = 0; r < ranges.count; r++) {
    var o = ranges.getObjectValue(r), ts = o.getObjectValue(tid('textStyle'));
    out += '\n  ' + o.getInteger(tid('from')) + '..' + o.getInteger(tid('to')) + ' ' + (ts.hasKey(tid('fontPostScriptName')) ? ts.getString(tid('fontPostScriptName')) : '-') +
      ' size=' + (ts.hasKey(tid('size')) ? ts.getUnitDoubleValue(tid('size')) : '-');
  }
  var kerns = d.hasKey(tid('kerningRange')) ? d.getList(tid('kerningRange')) : new ActionList();
  for (var k = 0; k < kerns.count; k++) {
    var g = kerns.getObjectValue(k);
    out += '\n  kerning ' + g.getInteger(tid('from')) + '..' + g.getInteger(tid('to')) + ' ' + g.getInteger(tid('kerning'));
  }
  var paragraphs = d.getList(tid('paragraphStyleRange'));
  for (var p = 0; p < paragraphs.count; p++) {
    var q = paragraphs.getObjectValue(p), ps = q.getObjectValue(tid('paragraphStyle'));
    out += '\n  paragraph ' + q.getInteger(tid('from')) + '..' + q.getInteger(tid('to')) + ' ' + (ts && ps.hasKey(tid('align')) ? typeIDToStringID(ps.getEnumerationValue(tid('align'))) : '-');
  }
  return out;
}
var layers = [];
// U+1F628: its second half ends in the byte of an opening bracket, U+1F629's in a closing one.
var runs = addLayer('runs', 'Hi \ud83d\ude28 red AV', 20, 50);
styleRange(6, 9, accent);
kern(10, 11, 300);
layers.push(runs);
var joined = addLayer('joined', 'a\ud83d\udc4d\ud83c\udffdb\ud83d\udc69\u200d\ud83d\udc69\u200d\ud83d\udc67c\ud83c\uddef\ud83c\uddf5 end', 20, 110);
styleRange(20, 23, accent);
layers.push(joined);
var rare = addLayer('rare', '\ud842\udfb7\u91ce\u5bb6 end', 20, 170);
styleRange(5, 8, accent);
layers.push(rare);
var lines = addLayer('lines', '\ud83d\ude29 one\rtwo', 200, 230);
alignRange(7, 11, 'right');
layers.push(lines);
for (var i = 0; i < layers.length; i++) { log.push(describe(layers[i])); }
// What Photoshop makes of half a pair (not saved in the fixture).
var half = addLayer('half', 'x\ud83dy', 20, 280);
log.push(describe(half));
half.remove();
var o = new PhotoshopSaveOptions(); o.layers = true; o.embedColorProfile = false;
doc.saveAs(new File(OUT + '/photoshop-text-surrogates.psd'), o, true, Extension.LOWERCASE);
doc.close(SaveOptions.DONOTSAVECHANGES);
log.push('open after: ' + openNames());
log.join('\n');
"@
$result = $app.DoJavaScript($jsx)
$result | Set-Content -Encoding UTF8 (Join-Path $OutDir 'capture.log')
$result
