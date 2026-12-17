// Edit > Find and Replace Text... (GitHub issue 804; docs/text-find-replace.md): finding a
// string in the text of the document's type layers, stepping through the matches in Type
// sessions, and replacing them without touching the formatting around a match.

#include "core/document.hpp"
#include "core/layer.hpp"
#include "core/layer_metadata.hpp"
#include "core/text_area.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/dialog_utils.hpp"
#include "ui/find_replace_text_dialog.hpp"
#include "ui/main_window.hpp"
#include "ui/main_window_shared.hpp"
#include "ui/text_find_replace.hpp"

#include <QApplication>
#include <QPointer>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextEdit>

#include <algorithm>
#include <functional>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

namespace patchy::ui {

namespace {

// The session a search continues in: an open Type session on an existing text layer. A new
// text session (no layer yet) and a hidden one are not searched.
QTextEdit* find_session_editor(CanvasWidget* canvas) {
  if (canvas == nullptr) {
    return nullptr;
  }
  auto* editor = canvas->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  if (editor == nullptr || editor->property(kTextEditorFinishedProperty).toBool() ||
      !editor->property("patchy.editingLayerId").isValid()) {
    return nullptr;
  }
  return editor;
}

LayerId session_layer_id(const QTextEdit& editor) {
  return static_cast<LayerId>(editor.property("patchy.editingLayerId").toULongLong());
}

}  // namespace

std::vector<LayerId> MainWindow::find_replace_text_layers(bool selected_layers_only) const {
  if (!has_active_document()) {
    return {};
  }
  if (!selected_layers_only) {
    return text_layers_for_search(std::as_const(document()));
  }
  const auto selected = selected_or_active_layer_ids();
  return text_layers_for_search(std::as_const(document()), &selected);
}

TextReplaceCounts MainWindow::replace_text_in_layers(const QString& find, const QString& replacement,
                                                     const TextFindOptions& options,
                                                     const std::vector<LayerId>& layers, bool take_snapshot) {
  TextReplaceCounts result;
  if (canvas_ == nullptr || !has_active_document() || preview_dialog_edit_locked() || find.isEmpty()) {
    return result;
  }
  // A session in progress is its own Type step; the search then reads what it committed.
  end_text_session_for_find();
  std::vector<LayerId> targets;
  for (const auto id : layers) {
    const auto* layer = std::as_const(document()).find_layer(id);
    if (layer == nullptr || !layer_is_text(*layer) ||
        find_text_matches(stored_layer_text(*layer), find, options).empty()) {
      continue;
    }
    if (text_layer_refuses_text_edits(std::as_const(document()), id)) {
      ++result.locked_layers;
    } else if (std::ranges::find(targets, id) == targets.end()) {
      targets.push_back(id);
    }
  }
  if (targets.empty()) {
    return result;
  }
  // One hidden session per layer, as retyping would: the replacement goes into the session's
  // document, so the runs and paragraphs around it are the ones the layer had, and the commit
  // lays the text out and renders it again.
  int replaced = 0;
  result.layers = commit_text_layers_in_hidden_sessions(
      targets, tr("Replace Text"),
      [&](QTextEdit& editor) {
        const int changed = replace_text_matches(*editor.document(), find, replacement, options);
        replaced += changed;
        return changed > 0;
      },
      take_snapshot);
  result.cancelled = result.layers < 0;
  result.layers = std::max(0, result.layers);
  result.replaced = replaced;
  return result;
}

void MainWindow::end_text_session_for_find() {
  if (canvas_ == nullptr) {
    return;
  }
  // An applied point-text session commits its live render even with nothing changed
  // (commit_text_editor), which would re-render every layer a search only passed through.
  auto* editor = canvas_->findChild<QTextEdit*>(QStringLiteral("inlineTextEditor"));
  if (editor != nullptr && editor == find_opened_text_editor_.data() && !text_editor_has_changes(editor) &&
      !editor->property(kTextEditorFinishedProperty).toBool()) {
    cancel_active_text_editor();
    QApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    return;
  }
  finish_active_text_editor();
}

QTextEdit* MainWindow::open_text_session_for_find(LayerId id) {
  if (canvas_ == nullptr || !has_active_document()) {
    return nullptr;
  }
  end_text_session_for_find();
  const auto* layer = std::as_const(document()).find_layer(id);
  if (layer == nullptr || !layer_is_text(*layer) || text_layer_refuses_text_edits(std::as_const(document()), id)) {
    return nullptr;
  }
  const auto bounds = layer->bounds();
  document().set_active_layer(id);
  reveal_layer_in_layer_list(id);
  text_edit_declined_ = false;
  add_text_at(QPoint(bounds.x + std::max(1, bounds.width) / 2, bounds.y + std::max(1, bounds.height) / 2), {}, true,
              std::nullopt, id);
  auto* editor = find_session_editor(canvas_);
  if (editor == nullptr || session_layer_id(*editor) != id) {
    return nullptr;
  }
  find_opened_text_editor_ = editor;
  return editor;
}

void MainWindow::select_found_text(QTextEdit& editor, int start, int length) {
  auto cursor = editor.textCursor();
  cursor.setPosition(start);
  cursor.setPosition(start + length, QTextCursor::KeepAnchor);
  editor.setTextCursor(cursor);
  if (canvas_ == nullptr || !canvas_->isAncestorOf(&editor)) {
    return;
  }
  // Where the session draws the end of the match, as it answers the input method (through the
  // overlay's transform for turned text). Outside the view area, the view centers on it.
  const auto caret = editor.inputMethodQuery(Qt::ImCursorRectangle).toRect();
  const auto view = canvas_->view_content_rect();
  if (!caret.isValid() || !view.isValid()) {
    return;
  }
  const QPointF on_canvas(editor.mapTo(canvas_, caret.center()));
  const auto margin = std::min({24.0, view.width() / 4.0, view.height() / 4.0});
  if (!view.adjusted(margin, margin, -margin, -margin).contains(on_canvas)) {
    canvas_->center_view_on_document_point(canvas_->document_point_for_widget_position(on_canvas));
  }
}

QString MainWindow::find_text_step(const FindReplaceTextState& state, bool forward, bool* found) {
  if (found != nullptr) {
    *found = false;
  }
  if (canvas_ == nullptr || !has_active_document() || preview_dialog_edit_locked() || state.find.isEmpty()) {
    return {};
  }
  const auto scope = find_replace_text_layers(state.selected_layers_only);
  if (scope.empty()) {
    return state.selected_layers_only ? tr("No text layer is selected.") : tr("This document has no text layers.");
  }
  const auto locked_note = [this, &state, &scope] {
    const auto counts = count_text_in_layers(std::as_const(document()), state.find, state.options, scope);
    return counts.locked_layers > 0
               ? QLatin1Char(' ') + tr("%n locked layer(s) with matches skipped.", nullptr, counts.locked_layers)
               : QString();
  };
  // Selects the match the search reaches in the session's text from `from`: the first one that
  // starts there or later, or going back the last one that ends there or earlier.
  const auto select_in_session = [this, &state, forward](QTextEdit& editor, int from) -> QString {
    const auto matches = find_text_matches(*editor.document(), state.find, state.options);
    std::optional<std::size_t> pick;
    for (std::size_t i = 0; i < matches.size(); ++i) {
      if (forward && matches[i].start >= from) {
        pick = i;
        break;
      }
      if (!forward && matches[i].start + matches[i].length <= from) {
        pick = i;
      }
    }
    if (!pick.has_value()) {
      return {};
    }
    select_found_text(editor, matches[*pick].start, matches[*pick].length);
    const auto* layer = std::as_const(document()).find_layer(session_layer_id(editor));
    return tr("Match %1 of %2 in layer \"%3\".")
        .arg(static_cast<qulonglong>(*pick + 1U))
        .arg(static_cast<qulonglong>(matches.size()))
        .arg(layer != nullptr ? QString::fromStdString(layer->name()) : QString());
  };
  const int from_start = forward ? 0 : std::numeric_limits<int>::max();

  QPointer<QTextEdit> editor = find_session_editor(canvas_);
  std::optional<LayerId> session_layer;
  if (editor != nullptr && std::ranges::find(scope, session_layer_id(*editor)) != scope.end()) {
    session_layer = session_layer_id(*editor);
    const auto cursor = editor->textCursor();
    if (const auto status = select_in_session(*editor, forward ? cursor.selectionEnd() : cursor.selectionStart());
        !status.isEmpty()) {
      if (found != nullptr) {
        *found = true;
      }
      return status;
    }
  }
  // The layers still to look in, in search order: after the session's layer and around to it
  // again (the wrap), or from the active layer, or from the first one.
  std::vector<LayerId> ring;
  for (const auto id : scope) {
    const auto* layer = std::as_const(document()).find_layer(id);
    const bool has_match = layer != nullptr && !text_layer_refuses_text_edits(std::as_const(document()), id) &&
                           !find_text_matches(stored_layer_text(*layer), state.find, state.options).empty();
    if (has_match || (session_layer.has_value() && *session_layer == id)) {
      ring.push_back(id);
    }
  }
  const int count = static_cast<int>(ring.size());
  int first = forward ? 0 : count - 1;
  if (session_layer.has_value()) {
    const int at = static_cast<int>(std::ranges::find(ring, *session_layer) - ring.begin());
    first = at + (forward ? 1 : -1);
  } else if (const auto active = document().active_layer_id(); active.has_value()) {
    if (const auto at = std::ranges::find(ring, *active); at != ring.end()) {
      first = static_cast<int>(at - ring.begin());
    }
  }
  for (int step = 0; step < count; ++step) {
    const int index = (((first + (forward ? step : -step)) % count) + count) % count;
    const auto id = ring[static_cast<std::size_t>(index)];
    // Around to the session's own layer: the matches before (or after) where it started.
    const bool same_session =
        editor != nullptr && find_session_editor(canvas_) == editor.data() && session_layer_id(*editor) == id;
    if (!same_session) {
      editor = open_text_session_for_find(id);
    }
    if (editor == nullptr) {
      if (std::exchange(text_edit_declined_, false)) {
        return tr("Canceled text edit");  // not the next layer's question
      }
      continue;
    }
    if (const auto status = select_in_session(*editor, from_start); !status.isEmpty()) {
      if (found != nullptr) {
        *found = true;
      }
      return status;
    }
    if (!same_session) {
      // The stored text had a match the session's text has not: leave the layer as it was.
      cancel_active_text_editor();
      editor = nullptr;
    }
  }
  return tr("No matches found.") + locked_note();
}

QString MainWindow::replace_found_text(const FindReplaceTextState& state) {
  if (canvas_ == nullptr || !has_active_document() || preview_dialog_edit_locked() || state.find.isEmpty()) {
    return {};
  }
  bool replaced = false;
  if (auto* editor = find_session_editor(canvas_); editor != nullptr) {
    const auto cursor = editor->textCursor();
    const int start = cursor.selectionStart();
    const int length = cursor.selectionEnd() - start;
    const auto matches = find_text_matches(*editor->document(), state.find, state.options);
    const bool selection_is_match = length > 0 && std::ranges::any_of(matches, [start, length](const TextFindMatch& match) {
      return match.start == start && match.length == length;
    });
    if (selection_is_match) {
      replace_text_range(*editor->document(), start, length, state.replacement);
      // The caret goes after the new text, so the search continues past it and never finds a
      // match inside what was just typed.
      auto after = editor->textCursor();
      after.setPosition(std::min(start + static_cast<int>(state.replacement.size()),
                                 std::max(0, editor->document()->characterCount() - 1)));
      editor->setTextCursor(after);
      mark_text_editor_changed(editor);
      schedule_text_editor_preview(editor);
      replaced = true;
    }
  }
  bool found = false;
  const auto status = find_text_step(state, true, &found);
  if (replaced && !found) {
    return tr("Replaced. No more matches.");
  }
  return status;
}

void MainWindow::open_find_replace_text_dialog() {
  if (find_replace_text_dialog_ != nullptr) {
    find_replace_text_dialog_->show();
    find_replace_text_dialog_->raise();
    find_replace_text_dialog_->activateWindow();
    find_replace_text_dialog_->focus_find_field();
    return;
  }
  auto state = find_replace_text_state_;
  // A word selected in an open session is what the user most likely wants to find.
  if (auto* editor = find_session_editor(canvas_); editor != nullptr) {
    const auto selected = editor->textCursor().selectedText();
    if (!selected.isEmpty() && !selected.contains(QChar(0x2029)) && !selected.contains(QChar(0x2028))) {
      state.find = selected;
    }
  }
  auto* dialog = new FindReplaceTextDialog(this, state);
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  find_replace_text_dialog_ = dialog;
  connect(dialog, &FindReplaceTextDialog::find_requested, this, [this, dialog](bool forward) {
    find_replace_text_state_ = dialog->state();
    dialog->set_status(find_text_step(find_replace_text_state_, forward));
  });
  connect(dialog, &FindReplaceTextDialog::replace_requested, this, [this, dialog] {
    find_replace_text_state_ = dialog->state();
    dialog->set_status(replace_found_text(find_replace_text_state_));
  });
  connect(dialog, &FindReplaceTextDialog::replace_all_requested, this, [this, dialog] {
    find_replace_text_state_ = dialog->state();
    const auto& state = find_replace_text_state_;
    if (!has_active_document() || preview_dialog_edit_locked()) {
      return;
    }
    const auto result = replace_text_in_layers(state.find, state.replacement, state.options,
                                               find_replace_text_layers(state.selected_layers_only));
    if (result.cancelled) {
      dialog->set_status(tr("Canceled text edit"));
      return;
    }
    QString status = result.replaced > 0 ? tr("Replaced %n match(es).", nullptr, result.replaced)
                                         : tr("No matches found.");
    if (result.layers > 1) {
      status += QLatin1Char(' ') + tr("%n text layer(s) changed.", nullptr, result.layers);
    }
    if (result.locked_layers > 0) {
      status += QLatin1Char(' ') + tr("%n locked layer(s) with matches skipped.", nullptr, result.locked_layers);
    }
    dialog->set_status(status);
  });
  connect(dialog, &QDialog::finished, this, [this, dialog](int) { find_replace_text_state_ = dialog->state(); });
  run_non_modal_dialog(*dialog);
  // WA_DeleteOnClose destroys a dialog that was shown; one an unattended run never showed is
  // still there.
  if (find_replace_text_dialog_ != nullptr) {
    find_replace_text_dialog_->deleteLater();
    find_replace_text_dialog_ = nullptr;
  }
  // A session a search left open takes the keyboard back.
  return_keyboard_to_text_editor();
}

}  // namespace patchy::ui
