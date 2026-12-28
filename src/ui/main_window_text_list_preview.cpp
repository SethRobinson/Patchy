// The options bar's open font and style lists show the entry under the pointer, or the one the
// arrow keys reach, on the text a pick would change (GitHub issue 887). Nothing here writes to the
// document, the open text session or the options bar: the entry is laid out in a copy of the
// session's editor, put on a copy of the document, and the canvas draws that copy over its frame
// until the list closes. docs/font-canvas-preview.md.

#include "ui/main_window.hpp"

#include "core/layer_metadata.hpp"
#include "ui/blend_mode_ui.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/font_picker.hpp"
#include "ui/main_window_shared.hpp"
#include "ui/text_font_service.hpp"

#include <QAbstractItemView>
#include <QComboBox>
#include <QCursor>
#include <QEvent>
#include <QHash>
#include <QMouseEvent>
#include <QPoint>
#include <QPointer>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextEdit>
#include <QTimer>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace patchy::ui {

namespace {

// How long the pointer rests on an entry before its text is laid out: a sweep down the list
// renders only where it stops, and the list itself never waits for the canvas.
constexpr int kTextListPreviewSettleMs = 40;

// Reports the row of a combo box's open list each time the user moves the mouse onto another one
// or steps to it with a key. Qt's highlighted() alone also fires for the current row as the list
// opens and for a row that comes under a still pointer, which point at nothing.
class ComboListPointer : public QObject {
public:
  ComboListPointer(QComboBox& combo, std::function<void(int)> pointed)
      : QObject(&combo), combo_(combo), pointed_(std::move(pointed)) {
    combo.view()->installEventFilter(this);
    combo.view()->viewport()->installEventFilter(this);
    connect(&combo, &QComboBox::highlighted, this, [this](int row) {
      if (key_pressed_) {
        report(row);
      }
    });
  }
  void list_opened() {
    key_pressed_ = false;
    reported_row_ = -1;
    last_position_ = QCursor::pos();
  }

protected:
  bool eventFilter(QObject* watched, QEvent* event) override {
    if (event->type() == QEvent::KeyPress) {
      key_pressed_ = true;
    } else if (event->type() == QEvent::MouseMove) {
      // The row is read here, not from highlighted(): Qt's own filter on the list can run first.
      const auto* mouse = static_cast<const QMouseEvent*>(event);
      const auto position = mouse->globalPosition().toPoint();
      if (std::exchange(last_position_, position) != position) {
        key_pressed_ = false;
        const auto* viewport = combo_.view()->viewport();
        if (const auto index = combo_.view()->indexAt(viewport->mapFromGlobal(position)); index.isValid()) {
          report(index.row());
        }
      }
    }
    return QObject::eventFilter(watched, event);
  }

private:
  void report(int row) {
    if (row >= 0 && std::exchange(reported_row_, row) != row) {
      pointed_(row);
    }
  }

  QComboBox& combo_;
  std::function<void(int)> pointed_;
  bool key_pressed_{false};
  int reported_row_{-1};
  QPoint last_position_;
};

std::optional<LayerId> layer_id_property(const QTextEdit& editor, const char* name) {
  const auto value = editor.property(name);
  return value.isValid() ? std::optional(static_cast<LayerId>(value.toULongLong())) : std::nullopt;
}

}  // namespace

struct MainWindow::TextListPreview {
  // What the copies below were made from. Anything else on screen makes them again.
  struct Basis {
    std::int64_t session_id{0};
    std::int64_t history_state{0};
    double zoom{0.0};
    const QTextEdit* editor{nullptr};
    int editor_revision{0};
    int selection_anchor{0};
    int selection_position{0};
    std::vector<LayerId> layers;
    std::vector<std::uint64_t> revisions;
    bool operator==(const Basis&) const = default;
  };
  struct TextLayer {
    LayerId id{0};
    bool misses_fonts{false};
    std::unique_ptr<QTextEdit> session;  // built at the first entry that needs it
  };

  std::optional<Basis> basis;
  QPointer<CanvasWidget> canvas;
  QPointer<QTextEdit> editor;  // the open text session, when there is one
  std::vector<TextLayer> layers;  // else the selected text layers

  bool style{false};
  std::optional<QString> entry;
  // The entry being put on the layers, one layer per turn of the event loop.
  std::shared_ptr<Document> building;
  std::size_t next_layer{0};
  bool ended{false};
};

void MainWindow::connect_text_list_previews() {
  text_list_preview_timer_ = new QTimer(this);
  text_list_preview_timer_->setSingleShot(true);
  connect(text_list_preview_timer_, &QTimer::timeout, this, [this] { run_text_list_preview(); });

  if (auto* fonts = qobject_cast<FontPickerCombo*>(text_font_combo_); fonts != nullptr) {
    set_previews_fonts_on_canvas(previews_fonts_on_canvas_);
    fonts->set_sample_text_source([this] { return font_list_sample_text(); });
    connect(fonts, &FontPickerCombo::entry_previewed, this, [this](const QString& family) {
      preview_text_list_entry(false, family.isEmpty() ? std::nullopt : std::optional(family));
    });
    connect(fonts, &FontPickerCombo::entry_preview_ended, this, [this] { end_text_list_preview(); });
    connect(fonts, &QComboBox::activated, this, [this](int) { settle_text_list_pick(); });
  }
  if (auto* styles = dynamic_cast<PopupAwareComboBox*>(text_style_combo_); styles != nullptr) {
    auto* pointer = new ComboListPointer(*styles, [this, styles](int row) {
      preview_text_list_entry(true, styles->itemData(row).toString());
    });
    styles->popup_shown = [pointer] { pointer->list_opened(); };
    styles->popup_hidden = [this] { end_text_list_preview(); };
    connect(styles, &QComboBox::activated, this, [this](int) { settle_text_list_pick(); });
  }
}

// Preferences > Tools. Off, both lists only list: nothing that is pointed at is laid out, and Enter
// in the font list picks its current row.
void MainWindow::set_previews_fonts_on_canvas(bool enabled) {
  previews_fonts_on_canvas_ = enabled;
  if (auto* fonts = qobject_cast<FontPickerCombo*>(text_font_combo_); fonts != nullptr) {
    fonts->set_entry_previews_enabled(enabled);
  }
}

// The text a pick in the font list would change, for the sample area of the list: the open
// session's selected letters, or all of it with nothing selected; else the active layer's text, or
// the topmost selected text layer's when the active layer is none a pick would change. Nothing for
// a new session whose "Type" nobody has typed over: those letters are not the user's.
QString MainWindow::font_list_sample_text() const {
  if (canvas_ == nullptr || !has_active_document()) {
    return {};
  }
  if (const auto* editor = canvas_->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
      editor != nullptr && !editor->property(kTextEditorFinishedProperty).toBool()) {
    if (!editor->property("patchy.editingLayerId").isValid() &&
        !editor->property("patchy.textEditorChanged").toBool() && editor->toPlainText() == tr("Type")) {
      return {};
    }
    const auto cursor = editor->textCursor();
    return cursor.hasSelection() ? cursor.selectedText() : editor->toPlainText();
  }
  const auto* layer = text_character_target_layer();
  if (layer == nullptr) {
    return {};
  }
  const auto found = layer->metadata().find(kLayerMetadataText);
  return found != layer->metadata().end() ? QString::fromStdString(found->second) : QString();
}

// ~QWidget deletes the toolbar after this window's members, and a list that was ever open reports
// itself hidden then.
void MainWindow::disconnect_text_list_previews() {
  if (text_font_combo_ != nullptr) {
    text_font_combo_->disconnect(this);
  }
  if (auto* styles = dynamic_cast<PopupAwareComboBox*>(text_style_combo_); styles != nullptr) {
    styles->popup_shown = {};
    styles->popup_hidden = {};
  }
}

void MainWindow::preview_text_list_entry(bool style, std::optional<QString> entry) {
  if (!previews_fonts_on_canvas_ || shutting_down_ || applying_text_options_to_layers_ ||
      (text_list_preview_ && text_list_preview_->ended)) {
    return;
  }
  if (!text_list_preview_) {
    if (!entry.has_value()) {
      return;
    }
    text_list_preview_ = std::make_shared<TextListPreview>();
  }
  text_list_preview_->style = style;
  text_list_preview_->entry = std::move(entry);
  text_list_preview_->building.reset();
  text_list_preview_->next_layer = 0;
  text_list_preview_timer_->start(kTextListPreviewSettleMs);
}

// Finds the text a pick would change: the open session's, else the selected layers'. False when
// there is none to show.
bool MainWindow::prepare_text_list_preview() {
  auto& state = *text_list_preview_;
  if (canvas_ == nullptr || !has_active_document() || preview_dialog_edit_locked()) {
    return false;
  }
  auto* editor = canvas_->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  if (editor != nullptr) {
    if (editor->property(kTextEditorFinishedProperty).toBool()) {
      return false;
    }
    if (editor->property("patchy.textPreviewPending").toBool()) {
      update_text_editor_preview(editor);  // a style's longer delay: what was typed comes first
    }
    if (!editor->property("patchy.previewPaintsText").toBool()) {
      return false;  // the text of a hidden layer: the canvas does not draw it
    }
  }
  TextListPreview::Basis basis;
  basis.session_id = session().session_id;
  basis.history_state = session().history.current_state_id();
  basis.zoom = canvas_->zoom();
  if (editor != nullptr) {
    basis.editor = editor;
    basis.editor_revision = editor->document()->revision();
    basis.selection_anchor = editor->textCursor().anchor();
    basis.selection_position = editor->textCursor().position();
  } else {
    basis.layers = text_character_target_layer_ids();
    for (const auto id : basis.layers) {
      const auto* layer = std::as_const(document()).find_layer(id);
      basis.revisions.push_back(layer != nullptr ? layer->content_revision() : 0);
      basis.revisions.push_back(layer != nullptr ? layer->render_revision() : 0);
    }
  }
  if (state.basis != basis) {
    if (state.canvas != canvas_ || state.editor != editor) {
      show_text_list_preview(nullptr);  // another tab or session: what it showed goes with it
    }
    state.layers.clear();
    state.building.reset();
    state.next_layer = 0;
    state.canvas = canvas_;
    state.editor = editor;
    for (const auto id : basis.layers) {
      const auto* layer = std::as_const(document()).find_layer(id);
      state.layers.push_back({id, layer != nullptr && !text_font_problems_for_layer(*layer).empty(), nullptr});
    }
    state.basis = std::move(basis);
  }
  return state.editor != nullptr || !state.layers.empty();
}

// Whether picking `entry` would leave the text as it is (reapply_text_family_to_layers applies the
// family the list is already on when a selected layer has another one).
bool MainWindow::text_list_entry_is_current(bool style, const QString& entry) const {
  if (style) {
    return text_style_combo_->currentIndex() >= 0 && current_text_style_name() == entry;
  }
  if (text_font_combo_->currentFont().family() != entry) {
    return false;
  }
  for (const auto& target : text_list_preview_->layers) {
    const auto* layer = std::as_const(document()).find_layer(target.id);
    if (layer == nullptr) {
      continue;
    }
    const auto found = layer->metadata().find(kLayerMetadataTextFont);
    if (found != layer->metadata().end() &&
        QString::fromStdString(found->second).compare(entry, Qt::CaseInsensitive) != 0) {
      return false;
    }
  }
  return true;
}

void MainWindow::run_text_list_preview() {
  if (!text_list_preview_ || text_list_preview_->ended) {
    return;
  }
  if (canvas_ != nullptr && canvas_->processing_render_wait_active()) {
    // A worker is reading the document while its wait runs this timer (update_text_editor_preview).
    text_list_preview_timer_->start(kTextListPreviewSettleMs);
    return;
  }
  // Kept alive: laying text out can run code that ends the preview.
  const auto state = text_list_preview_;
  if (!prepare_text_list_preview() || !state->entry.has_value() ||
      text_list_entry_is_current(state->style, *state->entry)) {
    show_text_list_preview(nullptr);
    return;
  }
  const auto entry = *state->entry;
  const std::function<void(QTextEdit&)> edit = [this, style = state->style, entry](QTextEdit& editor) {
    if (style) {
      apply_text_style_to_editor(editor, entry);
    } else {
      apply_text_family_to_editor(editor, entry);
    }
  };
  if (state->building == nullptr) {
    state->building = std::make_shared<Document>(std::as_const(document()));
    state->next_layer = 0;
  }
  const auto put_on_layer = [&state](LayerId id, TextEntryPixels text) {
    if (auto* layer = state->building->find_layer(id); layer != nullptr) {
      layer->set_pixels(std::move(text.pixels));
      layer->set_bounds(text.bounds);
    }
  };
  if (state->editor != nullptr) {
    const auto edited = layer_id_property(*state->editor, "patchy.editingLayerId");
    const auto source_id =
        edited.has_value() ? edited : layer_id_property(*state->editor, "patchy.provisionalTextLayerId");
    const auto shown_id = layer_id_property(*state->editor, "patchy.textPreviewLayerId");
    const auto* source =
        source_id.has_value() ? std::as_const(document()).find_layer(*source_id) : nullptr;
    if (source != nullptr) {
      if (auto text = preview_text_session_edit(*state->editor, source, edit); text.has_value()) {
        put_on_layer(shown_id.value_or(*source_id), std::move(*text));
      }
    }
  } else {
    auto& target = state->layers[state->next_layer++];
    QHash<QString, QString> fonts;
    if (target.misses_fonts) {
      // The picked family answers for the fonts the layer misses (apply_text_character_edit), so
      // its session is built for each one.
      target.session.reset();
      if (const auto* layer = std::as_const(document()).find_layer(target.id); layer != nullptr && !state->style) {
        const auto problems = text_font_problems_for_layer(*layer);
        for (const auto& family : problems.not_installed + problems.no_glyphs) {
          fonts.insert(text_font_replacement_key(family), entry);
        }
      }
    }
    if (target.session == nullptr) {
      target.session = copy_text_layer_session(target.id, std::move(fonts));
    }
    if (target.session != nullptr) {
      if (auto text = preview_text_layer_edit(*target.session, target.id, edit); text.has_value()) {
        put_on_layer(target.id, std::move(*text));
      }
    }
    if (state->next_layer < state->layers.size()) {
      text_list_preview_timer_->start(0);  // lets the list draw and take input in between
      return;
    }
  }
  show_text_list_preview(std::exchange(state->building, nullptr));
}

// The session's highlight, caret and, for point text, its box fit its own letters: they go while the
// canvas shows a hovered entry, and come back after it.
void MainWindow::show_text_editor_controls(QTextEdit& editor, bool shown) {
  if (editor.property(kTextEditorEntryPreviewShownProperty).toBool() != shown) {
    return;
  }
  editor.setProperty(kTextEditorEntryPreviewShownProperty, !shown);
  if (!editor.property(kTextEditorFinishedProperty).toBool()) {
    update_text_editor_handles(&editor);
  }
  if (canvas_ != nullptr) {
    canvas_->update();
  }
}

void MainWindow::show_text_list_preview(std::shared_ptr<const Document> preview) {
  auto& state = *text_list_preview_;
  if (state.canvas == nullptr) {
    return;
  }
  if (state.editor != nullptr) {
    show_text_editor_controls(*state.editor, preview == nullptr);
  }
  if (preview != nullptr) {
    state.canvas->show_document_preview(std::move(preview));
  } else {
    state.canvas->clear_document_preview();
  }
}

// The list closed. Qt reports a pick only after this, so the text on show stays until the pick is
// in the document or the event loop comes round without one.
void MainWindow::end_text_list_preview() {
  if (!text_list_preview_ || text_list_preview_->ended) {
    return;
  }
  text_list_preview_timer_->stop();
  text_list_preview_->ended = true;
  text_list_preview_->building.reset();
  if (text_list_preview_->canvas != nullptr) {
    text_list_preview_->canvas->hold_document_preview();
  }
  QTimer::singleShot(0, this, [this] { settle_text_list_pick(); });
}

void MainWindow::settle_text_list_pick() {
  if (!text_list_preview_ || !text_list_preview_->ended) {
    return;
  }
  const auto state = std::exchange(text_list_preview_, nullptr);
  if (state->editor != nullptr) {
    show_text_editor_controls(*state->editor, true);
    if (state->editor->property("patchy.textPreviewPending").toBool()) {
      update_text_editor_preview(state->editor);  // the picked font, without the typing delay
    }
  }
  if (state->canvas != nullptr) {
    state->canvas->update();
    state->canvas->release_document_preview();
  }
}

}  // namespace patchy::ui
