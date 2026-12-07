// Prints every window's geometry and size limits into kwin.log; changes nothing (kwin-rig.sh list).
const list = workspace.windowList();
for (let i = 0; i < list.length; ++i) {
  const w = list[i];
  print("WIN '" + w.caption + "' frame " + w.frameGeometry.x + "," + w.frameGeometry.y + " " + w.frameGeometry.width + "x" +
        w.frameGeometry.height + " client " + w.clientGeometry.width + "x" + w.clientGeometry.height + " min " +
        w.minSize.width + "x" + w.minSize.height + " max " + w.maxSize.width + "x" + w.maxSize.height + " active=" +
        w.active + " maximized=" + w.maximizeMode);
}
