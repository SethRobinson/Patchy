#include "ui/text_edit_keys.hpp"

#include <QString>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace patchy::ui {

namespace {

// The letter on the key, also on a layout that types no Latin letters (Russian, Greek), where
// Windows still names the key by one.
int letter_of(const QKeyEvent& event, TextKeyPlatform platform) {
  if (event.key() >= Qt::Key_A && event.key() <= Qt::Key_Z) {
    return event.key();
  }
  if (platform == TextKeyPlatform::Windows && event.key() > 0x7F) {
    const auto native = static_cast<int>(event.nativeVirtualKey());
    if (native >= 'A' && native <= 'Z') {
      return native;
    }
  }
  return 0;
}

// Whether AltGr typed the event's character. AltGr arrives as Ctrl+Alt, and where a layout has
// nothing on it Windows gives Ctrl+Alt the key's own letter: an "A" with Ctrl+Alt+Shift+A on a US
// keyboard, which is no typing.
bool typed_with_alt_gr(const QKeyEvent& event) {
  const auto text = event.text();
  if (text.isEmpty() || !text.front().isPrint()) {
    return false;
  }
  if (text.size() == 1 && event.key() >= Qt::Key_A && event.key() <= Qt::Key_Z &&
      text.front().toUpper().unicode() == event.key()) {
    return false;
  }
#ifdef Q_OS_WIN
  // The same of a layout without Latin letters: the high byte names the modifiers that type the
  // character, 2 Ctrl and 4 Alt.
  const auto typed_by = text.size() == 1 ? VkKeyScanW(static_cast<wchar_t>(text.front().unicode())) : SHORT{-1};
  return typed_by == -1 || (HIBYTE(typed_by) & 6) != 0;
#else
  return true;
#endif
}

// The key that types a period or a comma on a US keyboard, wherever the layout has < and >.
bool is_us_key(const QKeyEvent& event, TextKeyPlatform platform, bool period) {
  switch (platform) {
    case TextKeyPlatform::Windows:
      return event.nativeVirtualKey() == (period ? 0xBEU : 0xBCU);  // VK_OEM_PERIOD, VK_OEM_COMMA
    case TextKeyPlatform::MacOS:
      return event.nativeVirtualKey() == (period ? 0x2FU : 0x2BU);  // kVK_ANSI_Period, kVK_ANSI_Comma
    case TextKeyPlatform::Other:
      return event.nativeScanCode() == (period ? 60U : 59U);  // the XKB key codes
  }
  return false;
}

std::optional<TextEditKey> size_key(const QKeyEvent& event, bool shift, TextKeyPlatform platform) {
  // The character first: < and > share one key on many European keyboards.
  if (event.key() == Qt::Key_Greater) {
    return TextEditKey::SizeUp;
  }
  if (event.key() == Qt::Key_Less) {
    return TextEditKey::SizeDown;
  }
  if (!shift) {
    return std::nullopt;
  }
  if (event.key() == Qt::Key_Period || is_us_key(event, platform, true)) {
    return TextEditKey::SizeUp;
  }
  if (event.key() == Qt::Key_Comma || is_us_key(event, platform, false)) {
    return TextEditKey::SizeDown;
  }
  return std::nullopt;
}

}  // namespace

TextKeyPlatform current_text_key_platform() noexcept {
#if defined(Q_OS_WIN)
  return TextKeyPlatform::Windows;
#elif defined(Q_OS_MACOS)
  return TextKeyPlatform::MacOS;
#else
  return TextKeyPlatform::Other;
#endif
}

std::optional<TextEditKey> text_edit_key(const QKeyEvent& event, bool selection, bool vertical,
                                         TextKeyPlatform platform) {
  const bool mac = platform == TextKeyPlatform::MacOS;
  const auto modifiers = event.modifiers() & ~(Qt::KeypadModifier | Qt::GroupSwitchModifier);
  const bool shift = (modifiers & Qt::ShiftModifier) != 0;
  const auto chord = modifiers & ~Qt::ShiftModifier;
  // What AltGr types is text (#475), such as AltGr+Shift+A on a Polish keyboard. A Mac has no
  // AltGr, and reports the letter Option would type with Command held too.
  if (!mac && chord == (Qt::ControlModifier | Qt::AltModifier) && typed_with_alt_gr(event)) {
    return std::nullopt;
  }

  // The arrows, turned to the way the text runs: in vertical text Up and Down go along the column
  // and the next column is on the left.
  enum class Arrow { None, Back, Forward, Closer, Apart };
  auto arrow = Arrow::None;
  switch (event.key()) {
    case Qt::Key_Left:
      arrow = vertical ? Arrow::Apart : Arrow::Back;
      break;
    case Qt::Key_Right:
      arrow = vertical ? Arrow::Closer : Arrow::Forward;
      break;
    case Qt::Key_Up:
      arrow = vertical ? Arrow::Back : Arrow::Closer;
      break;
    case Qt::Key_Down:
      arrow = vertical ? Arrow::Forward : Arrow::Apart;
      break;
    default:
      break;
  }
  if (arrow != Arrow::None) {
    const bool first = arrow == Arrow::Back || arrow == Arrow::Closer;
    const auto pick = [first](TextEditKey back_or_closer, TextEditKey forward_or_apart) {
      return std::optional(first ? back_or_closer : forward_or_apart);
    };
    const bool along = arrow == Arrow::Back || arrow == Arrow::Forward;
    const bool alt = chord == Qt::AltModifier;
    const bool control_alt = chord == (Qt::ControlModifier | Qt::AltModifier);
    if (mac) {
      // A Mac moves the caret with Option+arrow and Command+arrow, and selects with Shift added. So
      // Option alone is for selected letters, and everything else has Command and Option.
      if (control_alt && shift) {
        return along ? pick(TextEditKey::SpacingDownLarge, TextEditKey::SpacingUpLarge)
                     : pick(TextEditKey::BaselineUp, TextEditKey::BaselineDown);
      }
      if (shift || !(control_alt || (alt && selection))) {
        return std::nullopt;
      }
      if (along) {
        return pick(TextEditKey::SpacingDown, TextEditKey::SpacingUp);
      }
      return control_alt ? pick(TextEditKey::LeadingDownLarge, TextEditKey::LeadingUpLarge)
                         : pick(TextEditKey::LeadingDownFine, TextEditKey::LeadingUpFine);
    }
    if (along) {
      if (alt) {
        return pick(TextEditKey::SpacingDown, TextEditKey::SpacingUp);
      }
      return control_alt && !shift ? pick(TextEditKey::SpacingDownLarge, TextEditKey::SpacingUpLarge) : std::nullopt;
    }
    if (shift) {
      return alt           ? pick(TextEditKey::BaselineUp, TextEditKey::BaselineDown)
             : control_alt ? pick(TextEditKey::BaselineUpLarge, TextEditKey::BaselineDownLarge)
                           : std::nullopt;
    }
    return alt                            ? pick(TextEditKey::LeadingDownFine, TextEditKey::LeadingUpFine)
           : control_alt                  ? pick(TextEditKey::LeadingDownLarge, TextEditKey::LeadingUpLarge)
           : chord == Qt::ControlModifier ? pick(TextEditKey::LeadingDown, TextEditKey::LeadingUp)
                                          : std::nullopt;
  }

  if (chord == Qt::ControlModifier) {
    if (const auto size = size_key(event, shift, platform); size.has_value()) {
      return size;
    }
  }
  if (!shift) {
    return std::nullopt;
  }
  const auto letter = letter_of(event, platform);
  if (chord == (Qt::ControlModifier | Qt::AltModifier)) {
    return letter == Qt::Key_A ? std::optional(TextEditKey::AutoLeading) : std::nullopt;
  }
  // Command+Shift+Q logs a Mac's user out, so there it is the Control key, alone or with Command.
  if (letter == Qt::Key_Q && (mac ? chord == Qt::MetaModifier || chord == (Qt::ControlModifier | Qt::MetaModifier)
                                  : chord == Qt::ControlModifier)) {
    return TextEditKey::TrackingZero;
  }
  if (chord != Qt::ControlModifier) {
    return std::nullopt;
  }
  switch (letter) {
    case Qt::Key_L:
      return TextEditKey::AlignLeft;
    case Qt::Key_C:
      return TextEditKey::AlignCenter;
    case Qt::Key_R:
      return TextEditKey::AlignRight;
    case Qt::Key_J:
      return TextEditKey::Justify;
    case Qt::Key_F:
      return TextEditKey::JustifyAll;
    case Qt::Key_B:
      return TextEditKey::Bold;
    case Qt::Key_I:
      return TextEditKey::Italic;
    case Qt::Key_U:
      return TextEditKey::Underline;
    case Qt::Key_H:
      return TextEditKey::SmallCaps;
    case Qt::Key_K:
      return TextEditKey::AllCaps;
    default:
      return std::nullopt;
  }
}

int text_edit_key_step(TextEditKey key) noexcept {
  switch (key) {
    case TextEditKey::LeadingUpFine:
    case TextEditKey::BaselineUp:
      return 1;
    case TextEditKey::LeadingDownFine:
    case TextEditKey::BaselineDown:
      return -1;
    case TextEditKey::SizeUp:
    case TextEditKey::LeadingUp:
      return 2;
    case TextEditKey::SizeDown:
    case TextEditKey::LeadingDown:
      return -2;
    case TextEditKey::LeadingUpLarge:
    case TextEditKey::BaselineUpLarge:
      return 5;
    case TextEditKey::LeadingDownLarge:
    case TextEditKey::BaselineDownLarge:
      return -5;
    case TextEditKey::SpacingUp:
      return 20;
    case TextEditKey::SpacingDown:
      return -20;
    case TextEditKey::SpacingUpLarge:
      return 100;
    case TextEditKey::SpacingDownLarge:
      return -100;
    default:
      return 0;
  }
}

bool text_edit_key_repeats(TextEditKey key) noexcept { return text_edit_key_step(key) != 0; }

}  // namespace patchy::ui
