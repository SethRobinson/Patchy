// MainWindow's side of the Glyphs panel (GitHub issue 900, docs/glyphs-panel.md): which font it shows,
// and the picked character put into the text being edited.
//
// Design limits (docs/legal-constraints-interface.md, "Glyphs panel"): everything starts from a pick in
// the panel. Nothing is drawn, marked or offered at the text.

#include "ui/main_window.hpp"

#include "ui/canvas_widget.hpp"
#include "ui/glyph_grid.hpp"
#include "ui/glyphs_panel.hpp"
#include "ui/main_window_shared.hpp"
#include "ui/panel_column.hpp"

#include <QCoreApplication>
#include <QKeyEvent>
#include <QStatusBar>
#include <QTextEdit>
#include <QTimer>

#include <utility>

namespace patchy::ui {

namespace {

constexpr int kGlyphsDockPreferredHeight = 420;

QTextEdit* open_text_editor(const CanvasWidget* canvas) {
  auto* editor = canvas != nullptr ? canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor")) : nullptr;
  return editor == nullptr || editor->property(kTextEditorFinishedProperty).toBool() ? nullptr : editor;
}

}  // namespace

void MainWindow::create_glyphs_dock(std::vector<PanelSpec>& specs) {
  glyphs_panel_ = new GlyphsPanel(this);
  connect(glyphs_panel_, &GlyphsPanel::insert_requested, this,
          [this](const GlyphCell& cell, bool by_key) { insert_glyph_into_text(cell, by_key); });
  connect(glyphs_panel_, &GlyphsPanel::keyboard_return_requested, this, [this] {
    if (open_text_editor(canvas_) != nullptr) {
      return_keyboard_to_text_editor();
    } else if (canvas_ != nullptr) {
      canvas_->setFocus(Qt::OtherFocusReason);
    }
  });
  connect(glyphs_panel_, &GlyphsPanel::text_key_pressed, this, [this](QKeyEvent* event) {
    if (auto* editor = open_text_editor(canvas_); editor != nullptr) {
      return_keyboard_to_text_editor();
      QCoreApplication::sendEvent(editor, event);
    }
  });
  specs.push_back(PanelSpec{.id = QStringLiteral("glyphsDock"),
                            .object_prefix = QStringLiteral("glyphs"),
                            .title = tr("Glyphs"),
                            .content = glyphs_panel_,
                            .preferred_height = kGlyphsDockPreferredHeight});
}

void MainWindow::queue_glyphs_panel_sync() {
  if (glyphs_panel_ == nullptr || std::exchange(glyphs_panel_sync_queued_, true)) {
    return;
  }
  QTimer::singleShot(0, this, [this] {
    glyphs_panel_sync_queued_ = false;
    sync_glyphs_panel();
  });
}

void MainWindow::sync_glyphs_panel() {
  if (glyphs_panel_ == nullptr || shutting_down_) {
    return;
  }
  glyphs_panel_->set_text_open(open_text_editor(canvas_) != nullptr);
  glyphs_panel_->set_text_font(text_options_bar_family(), current_text_style_name());
}

void MainWindow::insert_glyph_into_text(const GlyphCell& cell, bool by_key) {
  auto* editor = open_text_editor(canvas_);
  if (editor == nullptr || cell.face == nullptr || preview_dialog_edit_locked()) {
    // Never a layer nobody asked for.
    statusBar()->showMessage(tr("Edit a text to insert characters into it."));
    return;
  }
  insert_character_into_editor(*editor, QString::fromUcs4(&cell.code, 1), cell.face->family, cell.face->style);
  glyphs_panel_->remember(GlyphCell(cell));
  if (!by_key) {
    return_keyboard_to_text_editor();
  }
}

}  // namespace patchy::ui
