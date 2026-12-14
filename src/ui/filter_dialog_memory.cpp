#include "ui/filter_dialog_memory.hpp"

#include "ui/app_settings.hpp"

#include <QJsonDocument>
#include <QJsonValue>
#include <QSettings>
#include <QString>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>

namespace patchy::ui {
namespace {

// Bounds on what a settings file can make the dialogs read (a damaged or hand-edited file).
constexpr qsizetype kMaximumStoredBytes = 1024 * 1024;
constexpr qsizetype kMaximumStoredFilters = 1024;
constexpr qsizetype kMaximumStringBytes = 256;

QJsonObject load_all() {
  const auto stored = app_settings().value(kFilterDialogLastSettingsKey).toString();
  if (stored.isEmpty() || stored.size() > kMaximumStoredBytes) {
    return {};
  }
  const auto document = QJsonDocument::fromJson(stored.toUtf8());
  return document.isObject() ? document.object() : QJsonObject{};
}

double clamp_to_control(const FilterControlSpec& control, double value) {
  if (control.typed_minimum.has_value()) {
    value = std::max(value, *control.typed_minimum);
  }
  if (control.typed_maximum.has_value()) {
    value = std::min(value, *control.typed_maximum);
  }
  return value;
}

std::optional<FilterParameterValue> value_for_control(const FilterControlSpec& control, const QJsonValue& value) {
  switch (control.kind) {
    case FilterParameterKind::Integer: {
      if (!value.isDouble()) {
        return std::nullopt;
      }
      const auto number = value.toDouble();
      if (!std::isfinite(number)) {
        return std::nullopt;
      }
      // Clamped before rounding, so a huge stored number cannot overflow the integer.
      const auto clamped = std::clamp(clamp_to_control(control, number), -9.0e15, 9.0e15);
      return FilterParameterValue{static_cast<std::int64_t>(std::llround(clamped))};
    }
    case FilterParameterKind::Double: {
      if (!value.isDouble()) {
        return std::nullopt;
      }
      const auto number = value.toDouble();
      if (!std::isfinite(number)) {
        return std::nullopt;
      }
      return FilterParameterValue{clamp_to_control(control, number)};
    }
    case FilterParameterKind::Boolean:
      if (!value.isBool()) {
        return std::nullopt;
      }
      return FilterParameterValue{value.toBool()};
    case FilterParameterKind::Option: {
      if (!value.isString()) {
        return std::nullopt;
      }
      const auto utf8 = value.toString().toUtf8();
      const std::string token(utf8.constData(), static_cast<std::size_t>(utf8.size()));
      const auto known = std::any_of(control.options.begin(), control.options.end(),
                                     [&token](const FilterParameterOption& option) { return option.value == token; });
      if (!known) {
        return std::nullopt;
      }
      return FilterParameterValue{token};
    }
  }
  return std::nullopt;
}

std::optional<QJsonValue> json_for_value(const FilterControlSpec& control, const FilterParameterValue& value) {
  switch (control.kind) {
    case FilterParameterKind::Integer:
      if (const auto* integer = std::get_if<std::int64_t>(&value); integer != nullptr) {
        return QJsonValue(static_cast<double>(*integer));
      }
      if (const auto* number = std::get_if<double>(&value); number != nullptr && std::isfinite(*number)) {
        return QJsonValue(std::round(*number));
      }
      return std::nullopt;
    case FilterParameterKind::Double:
      if (const auto* number = std::get_if<double>(&value); number != nullptr && std::isfinite(*number)) {
        return QJsonValue(*number);
      }
      if (const auto* integer = std::get_if<std::int64_t>(&value); integer != nullptr) {
        return QJsonValue(static_cast<double>(*integer));
      }
      return std::nullopt;
    case FilterParameterKind::Boolean:
      if (const auto* boolean = std::get_if<bool>(&value); boolean != nullptr) {
        return QJsonValue(*boolean);
      }
      return std::nullopt;
    case FilterParameterKind::Option:
      if (const auto* text = std::get_if<std::string>(&value);
          text != nullptr && static_cast<qsizetype>(text->size()) <= kMaximumStringBytes) {
        return QJsonValue(QString::fromUtf8(text->data(), static_cast<qsizetype>(text->size())));
      }
      return std::nullopt;
  }
  return std::nullopt;
}

}  // namespace

FilterInvocation apply_remembered_filter_parameters(const FilterDialogSpec& spec, FilterInvocation base,
                                                    const QJsonObject& entry) {
  const auto schema = entry.value(QStringLiteral("schema"));
  if (!schema.isDouble() || schema.toDouble() != static_cast<double>(spec.schema_version)) {
    return base;
  }
  const auto parameters = entry.value(QStringLiteral("parameters")).toObject();
  for (const auto& control : spec.controls) {
    if (control.parameter_key.empty()) {
      continue;
    }
    const auto key = QString::fromStdString(control.parameter_key);
    if (!parameters.contains(key)) {
      continue;
    }
    if (const auto value = value_for_control(control, parameters.value(key)); value.has_value()) {
      base.parameters[control.parameter_key] = *value;
    }
  }
  return base;
}

FilterInvocation remembered_filter_settings(const FilterDialogSpec& spec, FilterInvocation base) {
  if (spec.identifier.isEmpty() || spec.controls.empty()) {
    return base;
  }
  const auto all = load_all();
  const auto entry = all.value(spec.identifier);
  if (!entry.isObject()) {
    return base;
  }
  return apply_remembered_filter_parameters(spec, std::move(base), entry.toObject());
}

void remember_filter_settings(const FilterDialogSpec& spec, const FilterInvocation& applied) {
  if (spec.identifier.isEmpty() || spec.controls.empty()) {
    return;
  }
  QJsonObject parameters;
  for (const auto& control : spec.controls) {
    if (control.parameter_key.empty()) {
      continue;
    }
    const auto found = applied.parameters.find(control.parameter_key);
    if (found == applied.parameters.end()) {
      continue;
    }
    if (const auto value = json_for_value(control, found->second); value.has_value()) {
      parameters.insert(QString::fromStdString(control.parameter_key), *value);
    }
  }
  if (parameters.isEmpty()) {
    return;
  }
  auto all = load_all();
  if (!all.contains(spec.identifier) && all.size() >= kMaximumStoredFilters) {
    return;
  }
  QJsonObject entry;
  entry.insert(QStringLiteral("schema"), static_cast<double>(spec.schema_version));
  entry.insert(QStringLiteral("parameters"), parameters);
  all.insert(spec.identifier, entry);
  const auto encoded = QString::fromUtf8(QJsonDocument(all).toJson(QJsonDocument::Compact));
  if (encoded.size() > kMaximumStoredBytes) {
    return;
  }
  app_settings().setValue(kFilterDialogLastSettingsKey, encoded);
}

}  // namespace patchy::ui
