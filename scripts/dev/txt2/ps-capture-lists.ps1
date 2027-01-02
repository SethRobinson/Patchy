# Bullet and number list captures (GitHub issue 899, docs/txt2-lists.md): one throwaway document per
# case, its lists set through Action Manager, saved as PSD and as a PNG render at 100 percent.
# capture-<part>.log records what Photoshop reads back per paragraph.
#   pwsh -File scripts\dev\txt2\ps-capture-lists.ps1 -OutDir <dir> -Part 1|2|3|4 [-Only <name part>]
# Part 1 is the list styles, levels and numbering, part 2 the looks, indents, alignment and directions,
# part 3 the other styles and what shares one text position, part 4 a page with two lists, a warped one
# and point and vertical text with lines of different lengths.
# Opens and closes only its own documents.
param([Parameter(Mandatory = $true)][string]$OutDir, [string]$Only = '', [ValidateSet(1, 2, 3, 4)][int]$Part = 1)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force $OutDir | Out-Null
$outJs = $OutDir -replace '\\', '/'
$app = New-Object -ComObject Photoshop.Application
$jsx = @"
app.displayDialogs = DialogModes.NO;
var oldRuler = app.preferences.rulerUnits, oldType = app.preferences.typeUnits;
app.preferences.rulerUnits = Units.PIXELS; app.preferences.typeUnits = TypeUnits.PIXELS;
var OUT = "$outJs", ONLY = "$Only";
var log = [];
function tid(s) { return stringIDToTypeID(s); }
function cid(s) { return charIDToTypeID(s); }
function keyName(t) { var s = ''; try { s = typeIDToStringID(t); } catch (e) {} if (s === '') { try { s = typeIDToCharID(t); } catch (e2) { s = String(t); } } return s; }
function savePsd(doc, name) {
  var o = new PhotoshopSaveOptions(); o.layers = true; o.embedColorProfile = true;
  doc.saveAs(new File(OUT + '/' + name + '.psd'), o, true, Extension.LOWERCASE);
  doc.saveAs(new File(OUT + '/' + name + '.png'), new PNGSaveOptions(), true, Extension.LOWERCASE);
}
function textLayer(doc, text, opt) {
  var L = doc.artLayers.add(); L.kind = LayerKind.TEXT;
  var t = L.textItem;
  if (opt.point) { t.kind = TextType.POINTTEXT; t.position = opt.position || [60, 80]; }
  else { t.kind = TextType.PARAGRAPHTEXT; t.position = opt.position || [40, 40]; t.width = opt.width || 420; t.height = opt.height || 420; }
  t.font = opt.font || 'ArialMT'; t.size = opt.size || 24; t.contents = text;
  if (opt.vertical) { t.direction = Direction.VERTICAL; }
  return L;
}
function textKey(doc) {
  var ref = new ActionReference(); ref.putIdentifier(cid('Lyr '), doc.activeLayer.id);
  return executeActionGet(ref).getObjectValue(tid('textKey'));
}
function layerRef() { var r = new ActionReference(); r.putEnumerated(tid('textLayer'), tid('ordinal'), tid('targetEnum')); return r; }
function setKey(key) { var d = new ActionDescriptor(); d.putReference(tid('null'), layerRef()); d.putObject(tid('to'), tid('textLayer'), key); executeAction(tid('set'), d, DialogModes.NO); }
function listObject(style) {
  var ls = new ActionDescriptor();
  ls.putEnumerated(tid('listStylePredefinedTag'), tid('listStylePredefinedTag'), tid(style[0]));
  ls.putEnumerated(tid('bulletListStyleTag'), tid('bulletListStyleTag'), tid(style[1]));
  return ls;
}
var BULLET = ['predefinedBulletListStyleTag', 'predefinedBulletListStyleTag'];
var NUMERIC = ['predefinedNumericListStyleTag', 'listStylePredefinedTagNone'];
var UPPER = ['predefinedUppercaseAlphaListStyleTag', 'listStylePredefinedTagNone'];
var LOWER = ['predefinedLowercaseAlphaListStyleTag', 'listStylePredefinedTagNone'];
var UROMAN = ['predefinedUppercaseRomanNumListStyleTag', 'listStylePredefinedTagNone'];
var LROMAN = ['predefinedLowercaseRomanNumListStyleTag', 'listStylePredefinedTagNone'];
var DASH = ['predefinedBulletListStyleTag', 'kPredefinedDashBulletListStyleTag'];
var CIRCLE = ['predefinedBulletListStyleTag', 'kPredefinedEmptyCircleBulletListStyleTag'];
var SQUARE = ['predefinedBulletListStyleTag', 'kPredefinedFilledSquareBulletListStyleTag'];
var ZERO1 = ['predefinedSingleZeroPrefixNumericListStyleTag', 'listStylePredefinedTagNone'];
var ZERO2 = ['predefinedDoubleZeroPrefixNumericListStyleTag', 'listStylePredefinedTagNone'];
var NONE = ['listStylePredefinedTagNone', 'listStylePredefinedTagNone'];
// paras: one {style, tier, and px paragraph settings} per paragraph, null leaves it alone.
function applyParagraphs(doc, text, paras, runs) {
  var key = textKey(doc), starts = [], from = 0, parts = text.split('\r');
  var base = key.getList(tid('paragraphStyleRange')).getObjectValue(0).getObjectValue(tid('paragraphStyle'));
  var ranges = new ActionList();
  for (var i = 0; i < parts.length; ++i) {
    var to = from + parts[i].length + 1, p = paras[i] || {};
    var ps = new ActionDescriptor();
    ps.putBoolean(tid('textEveryLineComposer'), false);
    if (p.align) { ps.putEnumerated(tid('align'), tid('alignmentType'), tid(p.align)); }
    if (p.dir) { ps.putEnumerated(tid('directionType'), tid('directionType'), tid(p.dir)); }
    var keys = ['firstLineIndent', 'startIndent', 'endIndent', 'spaceBefore', 'spaceAfter'];
    for (var k = 0; k < keys.length; ++k) { if (p[keys[k]] !== undefined) { ps.putUnitDouble(tid(keys[k]), tid('pixelsUnit'), p[keys[k]]); } }
    if (p.style) { ps.putObject(tid('listStyle'), tid('listStyleDetails'), listObject(p.style)); ps.putInteger(tid('listTier'), p.tier || 0); }
    var r = new ActionDescriptor(); r.putInteger(tid('from'), from); r.putInteger(tid('to'), to); r.putObject(tid('paragraphStyle'), tid('paragraphStyle'), ps);
    ranges.putObject(tid('paragraphStyleRange'), r); from = to;
  }
  var out = new ActionDescriptor();
  out.putString(tid('textKey'), text);
  out.putList(tid('paragraphStyleRange'), ranges);
  if (runs) {
    var first = key.getList(tid('textStyleRange')).getObjectValue(0).getObjectValue(tid('textStyle'));
    var list = new ActionList();
    for (var n = 0; n < runs.length; ++n) {
      var st = new ActionDescriptor();
      st.putString(tid('fontPostScriptName'), runs[n].font || 'ArialMT');
      st.putUnitDouble(tid('size'), tid('pixelsUnit'), runs[n].size || 24);
      if (runs[n].leading) { st.putBoolean(tid('autoLeading'), false); st.putUnitDouble(tid('leading'), tid('pixelsUnit'), runs[n].leading); }
      if (runs[n].fauxBold) { st.putBoolean(tid('syntheticBold'), true); }
      if (runs[n].underline) { st.putEnumerated(tid('underline'), tid('underline'), tid('underlineOnLeftInVertical')); }
      if (runs[n].tracking) { st.putInteger(tid('tracking'), runs[n].tracking); }
      if (runs[n].baselineShift) { st.putUnitDouble(tid('baselineShift'), tid('pixelsUnit'), runs[n].baselineShift); }
      if (runs[n].hscale) { st.putDouble(tid('horizontalScale'), runs[n].hscale); }
      if (runs[n].caps) { st.putEnumerated(tid('fontCaps'), tid('fontCaps'), tid(runs[n].caps)); }
      var col = runs[n].color || [0, 0, 0], c = new ActionDescriptor();
      c.putDouble(tid('red'), col[0]); c.putDouble(tid('grain'), col[1]); c.putDouble(tid('blue'), col[2]);
      st.putObject(tid('color'), tid('RGBColor'), c);
      var sr = new ActionDescriptor(); sr.putInteger(tid('from'), runs[n].from); sr.putInteger(tid('to'), runs[n].to); sr.putObject(tid('textStyle'), tid('textStyle'), st);
      list.putObject(tid('textStyleRange'), sr);
    }
    out.putList(tid('textStyleRange'), list);
  }
  setKey(out);
}
function describe(doc) {
  var list = textKey(doc).getList(tid('paragraphStyleRange')), out = [];
  for (var i = 0; i < list.count; ++i) {
    var r = list.getObjectValue(i), ps = r.getObjectValue(tid('paragraphStyle')), s = r.getInteger(tid('from')) + '-' + r.getInteger(tid('to'));
    try { var ls = ps.getObjectValue(tid('listStyle')); var bits = [];
      for (var k = 0; k < ls.count; ++k) { var id = ls.getKey(k), ty = ls.getType(id); bits.push(keyName(id) + '=' + (ty === DescValueType.ENUMERATEDTYPE ? keyName(ls.getEnumerationValue(id)) : ty)); }
      s += ' {' + bits.join(' ') + '}'; } catch (e) { s += ' list=?'; }
    try { s += ' tier=' + ps.getInteger(tid('listTier')); } catch (e) {}
    var keys = ['firstLineIndent', 'startIndent', 'endIndent'];
    for (var q = 0; q < keys.length; ++q) { try { s += ' ' + keys[q] + '=' + ps.getUnitDoubleValue(tid(keys[q])); } catch (e) {} }
    out.push(s);
  }
  return out.join(' | ');
}
function capture(name, text, paras, opt, runs) {
  if (ONLY !== '' && name.indexOf(ONLY) < 0) { return; }
  opt = opt || {};
  var d = app.documents.add(opt.docWidth || 500, opt.docHeight || 500, opt.ppi || 72, 'patchy-lists', NewDocumentMode.RGB, DocumentFill.WHITE);
  try {
    textLayer(d, text, opt);
    applyParagraphs(d, text, paras, runs);
    log.push(name + ': ' + describe(d));
  } catch (e) { log.push(name + ' threw ' + e + ' line ' + e.line); }
  savePsd(d, name);
  d.close(SaveOptions.DONOTSAVECHANGES);
  `$.sleep(250);
}
function all(n, p) { var out = []; for (var i = 0; i < n; ++i) { out.push(p); } return out; }
var THREE = 'First entry\rSecond entry\rThird entry';
var LONG = 'A long entry whose words run past the end of the line and wrap twice in this box\rSecond entry of the list, long enough to wrap as well in here';
var N0 = {style: NUMERIC, tier: 0}, N1 = {style: NUMERIC, tier: 1}, N2 = {style: NUMERIC, tier: 2}, B0 = {style: BULLET, tier: 0}, B1 = {style: BULLET, tier: 1};
var P = {style: NONE, tier: 0};
"@
$jsx1 = @"
capture('none', THREE, []);
var styles = [['bullet', BULLET], ['numeric', NUMERIC], ['upper', UPPER], ['lower', LOWER], ['uroman', UROMAN], ['lroman', LROMAN]];
for (var i = 0; i < styles.length; ++i) {
  for (var t = 0; t < 3; ++t) { capture('style_' + styles[i][0] + '_t' + t, THREE, all(3, {style: styles[i][1], tier: t})); }
}
capture('wrap_bullet', LONG, all(2, {style: BULLET}));
capture('wrap_numeric', LONG, all(2, {style: NUMERIC}));
capture('wrap_softbreak', 'First line\u0003second line\rSecond entry', all(2, {style: NUMERIC}));
var nine = []; for (var n = 1; n <= 12; ++n) { nine.push('Entry ' + n); }
capture('twelve_numeric', nine.join('\r'), all(12, {style: NUMERIC}));
var many = []; for (var m = 1; m <= 30; ++m) { many.push('Entry ' + m); }
capture('thirty_lower', many.join('\r'), all(30, {style: LOWER}), {docHeight: 1100, height: 1000});
capture('thirty_uroman', many.join('\r'), all(30, {style: UROMAN}), {docHeight: 1100, height: 1000});
capture('nested_numeric', 'One\rTwo\rTwo A\rTwo B\rDeep\rDeep\rTwo C\rThree\rThree A\rFour', [N0, N0, N1, N1, N2, N2, N1, N0, N1, N0]);
capture('mixed_bullet_inside', 'One\rTwo\rbullet\rbullet\rThree\rFour', [N0, N0, B1, B1, N0, N0]);
capture('mixed_bullet_same_tier', 'One\rTwo\rbullet\rThree\rFour', [N0, N0, B0, N0, N0]);
capture('gap_plain', 'One\rTwo\rPlain paragraph\rThree\rFour', [N0, N0, P, N0, N0]);
capture('gap_empty', 'One\rTwo\r\rThree\rFour', [N0, N0, N0, N0, N0]);
capture('gap_empty_plain', 'One\rTwo\r\rThree\rFour', [N0, N0, P, N0, N0]);
capture('two_styles', 'One\rTwo\rA\rB\rOne\rTwo', [N0, N0, {style: UPPER}, {style: UPPER}, N0, N0]);
capture('start_tier1', 'One\rTwo\rThree', [N1, N1, N0]);
"@
$jsx2 = @"
var RED = [220, 30, 30], BLUE = [20, 60, 220];
capture('runs_first_big', 'Big first then small\rplain entry', all(2, N0), {}, [{from: 0, to: 3, size: 48, color: RED, font: 'Georgia-Bold'}, {from: 3, to: 33}]);
capture('runs_last_big', 'small then Big\rplain entry', all(2, N0), {}, [{from: 0, to: 11}, {from: 11, to: 14, size: 48, color: RED}, {from: 14, to: 27}]);
capture('runs_second_para', 'plain entry\rBlue Georgia\rplain', all(3, B0), {}, [{from: 0, to: 12}, {from: 12, to: 25, size: 36, color: BLUE, font: 'Georgia'}, {from: 25, to: 31}]);
capture('runs_mark_only', 'plain entry\rplain', all(2, N0), {}, [{from: 0, to: 11}, {from: 11, to: 12, size: 48, color: RED}, {from: 12, to: 18}]);
capture('runs_styles', 'Underlined\rTracked\rShifted\rScaled\rCapitals', all(5, N0), {}, [{from: 0, to: 11, underline: true}, {from: 11, to: 19, tracking: 200}, {from: 19, to: 27, baselineShift: 12}, {from: 27, to: 34, hscale: 200}, {from: 34, to: 43, caps: 'allCaps'}]);
capture('runs_styles_alpha', 'Underlined\rTracked\rShifted\rScaled\rCapitals', all(5, {style: LOWER}), {}, [{from: 0, to: 11, underline: true}, {from: 11, to: 19, tracking: 200}, {from: 19, to: 27, baselineShift: 12}, {from: 27, to: 34, hscale: 200}, {from: 34, to: 43, caps: 'allCaps'}]);
var faces = [['georgia', 'Georgia'], ['times', 'TimesNewRomanPSMT'], ['courier', 'CourierNewPSMT'], ['impact', 'Impact'], ['yugothic', 'YuGothic-Regular']];
for (var f = 0; f < faces.length; ++f) {
  var fr = [{from: 0, to: 37, font: faces[f][1]}];
  capture('font_bullet_' + faces[f][0], THREE, [B0, B1, {style: BULLET, tier: 2}], {font: faces[f][1]}, fr);
  capture('font_numeric_' + faces[f][0], THREE, [N0, N1, N2], {font: faces[f][1]}, fr);
}
var sizes = [12, 36, 48, 72];
for (var z = 0; z < sizes.length; ++z) {
  capture('size_bullet_' + sizes[z], THREE, [B0, B1, {style: BULLET, tier: 2}], {size: sizes[z]}, [{from: 0, to: 37, size: sizes[z]}]);
  capture('size_numeric_' + sizes[z], THREE, all(3, N0), {size: sizes[z]}, [{from: 0, to: 37, size: sizes[z]}]);
}
capture('ppi_300', THREE, all(3, N0), {ppi: 300}, [{from: 0, to: 37, size: 24}]);
function wi(o, e) { var r = {}; for (var k in o) { r[k] = o[k]; } for (var k2 in e) { r[k2] = e[k2]; } return r; }
capture('indent_start', LONG, all(2, wi(N0, {startIndent: 40})));
capture('indent_first', LONG, all(2, wi(N0, {firstLineIndent: 40})));
capture('indent_hanging', LONG, all(2, wi(N0, {startIndent: 60, firstLineIndent: -30})));
capture('indent_hanging_big', LONG, all(2, wi(N0, {startIndent: 120, firstLineIndent: -100})));
capture('indent_end', LONG, all(2, wi(N0, {endIndent: 60})));
capture('indent_start_tier1', LONG, all(2, wi(N1, {startIndent: 40})));
capture('space_before', THREE, all(3, wi(B0, {spaceBefore: 10, spaceAfter: 5})));
var aligns = ['center', 'right', 'justifyLeft', 'justifyCenter', 'justifyAll'];
for (var a = 0; a < aligns.length; ++a) { capture('align_' + aligns[a], LONG, all(2, wi(N0, {align: aligns[a]}))); }
var HEB = '\u05D0\u05D1\u05D2 \u05D3\u05D4\u05D5\r\u05D6\u05D7\u05D8 \u05D9\u05DB\u05DC';
capture('rtl_numeric', HEB, all(2, wi(N0, {dir: 'dirRightToLeft'})));
capture('rtl_numeric_right', HEB, all(2, wi(N0, {dir: 'dirRightToLeft', align: 'left'})));
capture('rtl_bullet', HEB, all(2, wi(B0, {dir: 'dirRightToLeft'})));
capture('rtl_latin', THREE, all(3, wi(N0, {dir: 'dirRightToLeft'})));
capture('vertical_numeric', THREE, all(3, N0), {vertical: true});
capture('vertical_bullet', THREE, all(3, B0), {vertical: true});
capture('point_bullet', THREE, all(3, B0), {point: true});
capture('point_numeric', THREE, [N0, N1, N2], {point: true});
capture('point_center', THREE, all(3, wi(N0, {align: 'center'})), {point: true, position: [250, 80]});
capture('point_right', THREE, all(3, wi(N0, {align: 'right'})), {point: true, position: [400, 80]});
capture('empty_entries', 'One\r\r', all(3, N0));
"@
$jsx3 = @"
var more = [['uroman', UROMAN], ['lroman', LROMAN], ['dash', DASH], ['circle', CIRCLE], ['square', SQUARE], ['zero1', ZERO1], ['zero2', ZERO2], ['bullet', BULLET], ['numeric', NUMERIC], ['upper', UPPER], ['lower', LOWER]];
function st(s, t) { return {style: s, tier: t}; }
for (var i = 0; i < more.length; ++i) { var deep = []; for (var v = 0; v < 11; ++v) { deep.push(st(more[i][1], v < 10 ? v : 0)); } capture('tiers_' + more[i][0], 'L0\rL1\rL2\rL3\rL4\rL5\rL6\rL7\rL8\rL9\rL0', deep, {docWidth: 620, width: 560}); }
var twelve = []; for (var n = 1; n <= 12; ++n) { twelve.push('Entry ' + n); }
capture('group_after_plain', twelve.join('\r') + '\rPlain\rLast', all(12, N0).concat([P, N0]));
capture('group_sublists', 'One\rSub\rSub\rSub\rTwo\rSub\rThree', [st(LROMAN, 0), N1, N1, N1, st(LROMAN, 0), N1, st(LROMAN, 0)]);
capture('group_wide_sublist', 'One\r' + twelve.join('\r') + '\rTwo\rSub\rThree', [st(UPPER, 0)].concat(all(12, st(UPPER, 1))).concat([st(UPPER, 0), st(UPPER, 1), st(UPPER, 0)]));
capture('number_in_bullets', 'One\rSub\rSub\rTwo\rSub\rThree', [B0, N1, N1, B0, N1, B0]);
capture('tier2_after_tier0', 'One\rDeep\rTwo\rDeep', [N0, N2, N0, N2]);
capture('tier2_wide', 'One\rMid\rDeep', [st(NUMERIC, 0), st(NUMERIC, 1), st(NUMERIC, 2)], {size: 48}, [{from: 0, to: 13, size: 48}]);
capture('tier1_alone_48', THREE, all(3, N1), {size: 48}, [{from: 0, to: 37, size: 48}]);
capture('tier1_alone_12', THREE, all(3, N1), {size: 12}, [{from: 0, to: 37, size: 12}]);
capture('tracked', THREE, all(3, N0), {}, [{from: 0, to: 37, tracking: 500}]);
capture('thirty_uroman_named', many30(), all(30, st(UROMAN, 0)), {docHeight: 1100, height: 1000});
function many30() { var m = []; for (var k = 1; k <= 30; ++k) { m.push('Entry ' + k); } return m.join('\r'); }
capture('vertical_wrap', LONG, all(2, N0), {vertical: true, width: 420, height: 300});
capture('box_narrow', THREE, all(3, N0), {width: 90});
capture('mixed_fonts_group', 'Arial\rGeorgia\rCourier', all(3, N0), {}, [{from: 0, to: 6}, {from: 6, to: 14, font: 'Georgia', size: 30}, {from: 14, to: 22, font: 'CourierNewPSMT', size: 40}]);
"@
$jsx4 = @"
var DARK = [35, 40, 55], BLUEGREEN = [0, 110, 130];
if (ONLY === '' || 'page'.indexOf(ONLY) >= 0) {
  var d = app.documents.add(1000, 560, 72, 'patchy-lists', NewDocumentMode.RGB, DocumentFill.WHITE);
  try {
    var left = 'Tent with the spare pegs and the long guy ropes\rStove\rGas canister\rLighter and matches\rSleeping bags, one for each of us\rMap of the valley';
    textLayer(d, left, {position: [60, 60], width: 400, height: 440, size: 30}).name = 'Packing list';
    applyParagraphs(d, left, [B0, B0, B1, B1, B0, B0], [{from: 0, to: left.length + 1, size: 30, color: DARK}]);
    log.push('page left: ' + describe(d));
    var right = 'Mark the route on the map before you leave the house\rPack the car\rHeavy things first\rFood on top\rFill the tank\rCall the hut and say when you arrive';
    textLayer(d, right, {position: [540, 60], width: 400, height: 440, size: 30}).name = 'Steps';
    applyParagraphs(d, right, [N0, N0, N1, N1, N0, N0], [{from: 0, to: right.length + 1, size: 30, color: BLUEGREEN, font: 'Georgia'}]);
    log.push('page right: ' + describe(d));
  } catch (e) { log.push('page threw ' + e + ' line ' + e.line); }
  savePsd(d, 'page'); d.close(SaveOptions.DONOTSAVECHANGES);
}
var UNEVEN = 'First\rThe second entry is longer\rThird one';
function w4(o, e) { var r = {}; for (var k in o) { r[k] = o[k]; } for (var k2 in e) { r[k2] = e[k2]; } return r; }
capture('point_uneven_left', UNEVEN, all(3, N0), {point: true});
capture('point_uneven_center', UNEVEN, all(3, w4(N0, {align: 'center'})), {point: true, position: [250, 80]});
capture('point_uneven_right', UNEVEN, all(3, w4(N0, {align: 'right'})), {point: true, position: [450, 80]});
capture('vertical_point', UNEVEN, all(3, N0), {point: true, vertical: true, position: [250, 40]});
capture('vertical_point_center', UNEVEN, all(3, w4(N0, {align: 'center'})), {point: true, vertical: true, position: [250, 250], docHeight: 700});
capture('vertical_levels', 'One\rSub\rTwo', [N0, N1, N0], {vertical: true});
if (ONLY === '' || 'warp_point'.indexOf(ONLY) >= 0) {
  var wd = app.documents.add(500, 500, 72, 'patchy-lists', NewDocumentMode.RGB, DocumentFill.WHITE);
  try {
    textLayer(wd, THREE, {point: true, position: [150, 200]});
    applyParagraphs(wd, THREE, all(3, N0));
    wd.activeLayer.textItem.warpStyle = WarpStyle.ARC; wd.activeLayer.textItem.warpBend = 40;
    log.push('warp_point: ' + describe(wd));
  } catch (e) { log.push('warp_point threw ' + e + ' line ' + e.line); }
  savePsd(wd, 'warp_point'); wd.close(SaveOptions.DONOTSAVECHANGES);
}
"@
$tail = @"
app.preferences.rulerUnits = oldRuler; app.preferences.typeUnits = oldType;
var f9 = new File(OUT + '/capture-$Part.log'); f9.encoding = 'UTF-8'; f9.open('w'); f9.write(log.join('\n')); f9.close();
"@
$body = @($jsx1, $jsx2, $jsx3, $jsx4)[$Part - 1]
$app.DoJavaScript($jsx + "`n" + $body + "`n" + $tail) | Out-Null
Get-Content (Join-Path $OutDir "capture-$Part.log")
