// @name Headless smoke check without GEGL
// @description The headless check packaging/macos/make-dmg.sh runs on an Intel test build
// @description packaged with PATCHY_DMG_WITHOUT_GEGL=1: the staged app starts with no
// @description display, edits pixels, and offers no GEGL filters. Every other package runs
// @description packaging/gegl-smoke.js instead.
//
// See docs/platform.md, "Intel Mac test build".

function check(condition, message) {
  if (!condition) throw new Error("smoke check: " + message);
}

console.log("headless smoke");
var doc = app.newDocument(32, 16, {name: "smoke"});
var layer = doc.activeLayer;
layer.fillRect(0, 0, 16, 16, "#ff0000");
layer.fillRect(16, 0, 16, 16, "#0000ff");
var block = layer.getPixels();
var pixels = new Uint8Array(block.data);
var left = ((8 - block.y) * block.width + (4 - block.x)) * 4;
var right = ((8 - block.y) * block.width + (20 - block.x)) * 4;
check(pixels[left] === 255 && pixels[left + 2] === 0, "the red half is not red");
check(pixels[right] === 0 && pixels[right + 2] === 255, "the blue half is not blue");
// A build without the bundle must not find some other GEGL on the machine.
check(patchy.gegl.filters().length === 0, "GEGL filters are offered by a build packaged without GEGL");
console.log("smoke ok, no GEGL filters");
