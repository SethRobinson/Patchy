#pragma once

#include "filters/filter_registry.hpp"
#include "ui/filter_workflows.hpp"

#include <QJsonObject>

namespace patchy::ui {

// Persisted settings key (never rename): the settings each filter dialog last applied
// (GitHub issue 846), one compact JSON object keyed by filter id:
//   {"<filter id>": {"schema": <schema version>, "parameters": {"<key>": <value>, ...}}}
// Values are plain JSON numbers, booleans and strings; their type comes from the dialog's
// controls when read. Colors, guide paths and blending are never stored. Docs:
// docs/filters-gallery.md "Remembered dialog settings".
inline constexpr auto kFilterDialogLastSettingsKey = "filters/dialogLastSettings";

// `base` (the catalog defaults with today's colors) with the parameters `entry` remembers for
// `spec`, checked against the dialog's controls: keys the dialog has no control for are
// dropped, a wrong-typed value or an unknown option keeps the default, numbers are clamped to
// the control's range (integers rounded). An entry for another schema version is ignored.
[[nodiscard]] FilterInvocation apply_remembered_filter_parameters(const FilterDialogSpec& spec,
                                                                  FilterInvocation base,
                                                                  const QJsonObject& entry);
// The dialog's opening settings: `base` with what the user last applied in `spec`'s dialog
// (above), or `base` unchanged when nothing is remembered.
[[nodiscard]] FilterInvocation remembered_filter_settings(const FilterDialogSpec& spec,
                                                          FilterInvocation base);
// Stores the parameters of an accepted dialog for the next time it opens. Only parameters the
// dialog has a control for are kept.
void remember_filter_settings(const FilterDialogSpec& spec, const FilterInvocation& applied);

}  // namespace patchy::ui
