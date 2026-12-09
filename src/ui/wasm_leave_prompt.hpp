#pragma once

namespace patchy::ui {

// Web build only (the TU compiles under EMSCRIPTEN): tells the page whether any open
// document has unsaved changes. While it does, the page's beforeunload listener asks
// the browser for its standard "Leave site?" prompt on reload, tab or window close,
// Back, or any other navigation away. The first call installs the listener; later calls
// only cross into JS when the value changes. The listener reads a plain page variable
// and never calls into wasm, whose main thread may be busy when the page unloads.
// See docs/wasm.md ("Leave prompt").
void set_wasm_page_has_unsaved_work(bool unsaved);

}  // namespace patchy::ui
