// The web build's leave prompt (see wasm_leave_prompt.hpp and docs/wasm.md).

#include "ui/wasm_leave_prompt.hpp"

#include <emscripten.h>

// The listener goes on the top-level window when the page can reach it: at an
// interface scale other than 100% the shell page runs Patchy inside a same-origin
// iframe of itself, and the tab's close, reload and Back belong to the top page.
// One listener only, so the browser never asks twice. Browsers ignore custom text
// and show their own question, so there is nothing to translate here. They also
// show it only after the user has interacted with the page (sticky activation, which
// a click in the iframe gives its parent too); any edit qualifies.
EM_JS(void, patchy_js_set_page_has_unsaved_work, (int unsaved), {
  let host = window;
  try {
    if (window.top && window.top !== window && window.top.document) {
      host = window.top;
    }
  } catch (error) {
    host = window;
  }
  host.__patchyUnsavedWork = unsaved !== 0;
  if (host.__patchyLeavePromptInstalled) {
    return;
  }
  host.__patchyLeavePromptInstalled = true;
  host.addEventListener("beforeunload", (event) => {
    if (!host.__patchyUnsavedWork) {
      return undefined;
    }
    event.preventDefault();
    // Older Chrome and Safari need returnValue set as well as preventDefault.
    event.returnValue = "";
    return "";
  });
});

namespace patchy::ui {

void set_wasm_page_has_unsaved_work(bool unsaved) {
  static int published = -1;
  const int value = unsaved ? 1 : 0;
  if (value == published) {
    return;
  }
  published = value;
  patchy_js_set_page_has_unsaved_work(value);
}

}  // namespace patchy::ui
