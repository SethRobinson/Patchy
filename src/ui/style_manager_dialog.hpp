#pragma once

#include <QString>

class QWidget;

namespace patchy::ui {

class PresetFolderState;
class StyleLibrary;

// Opens the modal Style Manager (the style twin of the Pattern Manager). The
// returned value is the library storage id chosen with Use Style or a
// double-click; an empty value means the dialog was closed without choosing
// one. Library edits are applied immediately. offer_use false hides Use Style
// (Edit > Presets opens it to manage the library, with no layer to style).
// `folders` is the open folders of the style lists it opens over, so both show
// the same ones; without one the manager keeps its own.
[[nodiscard]] QString request_style_manager(QWidget* parent, StyleLibrary& library,
                                            const QString& initial_style_id = {},
                                            bool offer_use = true,
                                            PresetFolderState* folders = nullptr);

}  // namespace patchy::ui
