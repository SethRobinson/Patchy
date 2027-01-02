#pragma once

// The document a composite on this thread draws, for the few layers that need more than their
// clip tells them: Grain reads the size of the picture (render/grain_render.hpp), Light and
// Clarity the picture below them (render/light_render.hpp). Every function that starts a composite of a
// document opens a ScopedRenderDocument on the thread that renders; the sharp vector view
// composites scratch layers and adds its own mapping through RasterViewContext.

#include "core/document.hpp"

namespace patchy::render_detail {

inline thread_local const Document* render_document = nullptr;

class ScopedRenderDocument {
public:
  explicit ScopedRenderDocument(const Document& document) noexcept : previous_(render_document) {
    render_document = &document;
  }
  ~ScopedRenderDocument() { render_document = previous_; }
  ScopedRenderDocument(const ScopedRenderDocument&) = delete;
  ScopedRenderDocument& operator=(const ScopedRenderDocument&) = delete;

private:
  const Document* previous_;
};

}  // namespace patchy::render_detail
