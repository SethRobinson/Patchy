<#
Self-authored Photoshop fixture for Edit > Transform > Reset Rotation and Skew
(docs/free-transform-reset.md). COM only; preserves existing documents and preferences, and
closes only the document created here.

  scripts\dev\capture-reset-transform.ps1 [-Output <file.psd>]

The committed fixture is test-fixtures/psd/photoshop-reset-transform.psd. Each case is a hidden
upright layer and a visible copy of it that Photoshop then turned, slanted or mirrored about its
own center, so the upright layer is the ground truth for the reset. The console output lists
each layer's bounds as Photoshop reports them.
#>
param([string]$Output = '')
$ErrorActionPreference = 'Stop'
if (-not $Output) {
  $Output = Join-Path $PSScriptRoot '../../local-test-fixtures/psd/reset-transform/photoshop-reset-transform.psd'
}
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Output) | Out-Null
$destination = [IO.Path]::GetFullPath($Output).Replace('\', '/').Replace("'", "\'")
$source = @'
(function(out, picture) {
  function sid(s) { return stringIDToTypeID(s); }
  function cid(s) { return charIDToTypeID(s); }
  // Free Transform about the center: degrees, then a horizontal slant, then a size in percent.
  function transform(turn, slant, width, height) {
    var d = new ActionDescriptor(), r = new ActionReference();
    r.putEnumerated(cid('Lyr '), cid('Ordn'), cid('Trgt'));
    d.putReference(cid('null'), r);
    d.putEnumerated(cid('FTcs'), cid('QCSt'), cid('Qcsa'));
    if (width) d.putUnitDouble(cid('Wdth'), cid('#Prc'), width);
    if (height) d.putUnitDouble(cid('Hght'), cid('#Prc'), height);
    if (slant) {
      var skew = new ActionDescriptor();
      skew.putUnitDouble(cid('Hrzn'), cid('#Ang'), slant);
      skew.putUnitDouble(cid('Vrtc'), cid('#Ang'), 0);
      d.putObject(cid('Skew'), cid('Pnt '), skew);
    }
    if (turn) d.putUnitDouble(cid('Angl'), cid('#Ang'), turn);
    executeAction(cid('Trnf'), d, DialogModes.NO);
  }
  function select(layer) { app.activeDocument.activeLayer = layer; }
  function type(doc, spec) {
    var layer = doc.artLayers.add();
    layer.kind = LayerKind.TEXT;
    var text = layer.textItem;
    if (spec.box) {
      text.kind = TextType.PARAGRAPHTEXT;
      text.position = [spec.x, spec.y];
      text.width = spec.box[0];
      text.height = spec.box[1];
    } else {
      text.position = [spec.x, spec.y];
    }
    text.font = 'ArialMT';
    text.size = spec.size;
    var ink = new SolidColor();
    ink.rgb.hexValue = spec.color;
    text.color = ink;
    text.contents = spec.text;
    if (spec.vertical) text.direction = Direction.VERTICAL;
    if (spec.arc) {
      text.warpStyle = WarpStyle.ARC;
      text.warpBend = spec.arc;
    }
    return layer;
  }
  // A small picture placed as an embedded Smart Object, its top left corner at (x, y).
  function smart(doc, spec) {
    var place = new ActionDescriptor();
    place.putPath(cid('null'), new File(picture));
    place.putEnumerated(cid('FTcs'), cid('QCSt'), cid('Qcsa'));
    executeAction(cid('Plc '), place, DialogModes.NO);
    var layer = doc.activeLayer;
    layer.translate(spec.x - layer.bounds[0].as('px'), spec.y - layer.bounds[1].as('px'));
    if (spec.blur) layer.applyGaussianBlur(spec.blur);
    return layer;
  }
  var STORY = 'A paragraph that Photoshop wraps in its own box, so a reset has to keep every line where it broke.';
  var cases = [
    {name: 'point turned', make: type, x: 60, y: 90, size: 40, color: '1d3557', text: 'Hanging', turn: 25},
    {name: 'point slanted', make: type, x: 340, y: 90, size: 40, color: '9b2226', text: 'Hanging', slant: 15},
    {name: 'point both', make: type, x: 60, y: 250, size: 40, color: '1b7f4d', text: 'Hanging', turn: 20, slant: 15},
    {name: 'point scaled', make: type, x: 340, y: 250, size: 30, color: '6a4c93', text: 'Hanging', turn: 30, width: 150, height: 150},
    {name: 'point mirrored', make: type, x: 60, y: 400, size: 40, color: 'b5651d', text: 'Hanging', turn: 20, width: -100, height: 100},
    {name: 'box turned', make: type, x: 330, y: 330, size: 18, color: '222222', text: STORY, box: [220, 120], turn: -14},
    {name: 'vertical turned', make: type, x: 120, y: 500, size: 32, color: '0a6e8a', text: 'ABCD', vertical: true, turn: 30},
    {name: 'warped turned', make: type, x: 340, y: 580, size: 40, color: '7a1f5c', text: 'Hanging', arc: 40, turn: 20},
    {name: 'smart turned', make: smart, x: 60, y: 720, turn: 30},
    {name: 'smart filtered', make: smart, x: 340, y: 720, turn: 30, blur: 3}
  ];
  var previous = app.documents.length ? app.activeDocument : null;
  var dialogs = app.displayDialogs, units = app.preferences.rulerUnits, typeUnits = app.preferences.typeUnits;
  var report = [];
  try {
    app.displayDialogs = DialogModes.NO;
    app.preferences.rulerUnits = Units.PIXELS;
    app.preferences.typeUnits = TypeUnits.PIXELS;
    var doc = app.documents.add(640, 880, 72, 'Reset transform reference', NewDocumentMode.RGB, DocumentFill.WHITE);
    try {
      for (var i = 0; i < cases.length; i++) {
        var spec = cases[i];
        var upright = spec.make(doc, spec);
        upright.name = spec.name + ' (upright)';
        select(upright);
        var copy = upright.duplicate();
        copy.name = spec.name;
        select(copy);
        transform(spec.turn, spec.slant, spec.width, spec.height);
        report.push(spec.name + ': upright=' + upright.bounds + ' turned=' + copy.bounds);
        upright.visible = false;
      }
      var options = new PhotoshopSaveOptions();
      options.layers = true;
      options.embedColorProfile = false;
      doc.saveAs(new File(out), options, true, Extension.LOWERCASE);
    } catch (error) { report.push('ERROR ' + error + ' line ' + error.line); }
    finally { doc.close(SaveOptions.DONOTSAVECHANGES); }
  } finally {
    app.displayDialogs = dialogs;
    app.preferences.rulerUnits = units;
    app.preferences.typeUnits = typeUnits;
    if (previous) app.activeDocument = previous;
  }
  return report.join('\n');
})('OUTPUT', 'PICTURE');
'@
Add-Type -AssemblyName System.Drawing
$picture = Join-Path ([IO.Path]::GetTempPath()) "patchy-reset-transform-$PID.png"
$bitmap = [System.Drawing.Bitmap]::new(160, 90)
$graphics = [System.Drawing.Graphics]::FromImage($bitmap)
try {
  $graphics.Clear([System.Drawing.Color]::FromArgb(47, 111, 180))
  $mark = [System.Drawing.SolidBrush]::new([System.Drawing.Color]::FromArgb(242, 162, 60))
  $graphics.FillRectangle($mark, 12, 10, 40, 24)
  $mark.Dispose()
  $bitmap.SetResolution(72, 72)
  $bitmap.Save($picture, [System.Drawing.Imaging.ImageFormat]::Png)
} finally {
  $graphics.Dispose()
  $bitmap.Dispose()
}
try {
  $app = New-Object -ComObject Photoshop.Application
  $app.DoJavaScript($source.Replace('OUTPUT', $destination).Replace('PICTURE', $picture.Replace('\', '/')))
} finally {
  Remove-Item -LiteralPath $picture
}
