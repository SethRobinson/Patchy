#include "ui/unicode_characters.hpp"

#include <QByteArray>
#include <QByteArrayList>
#include <QFile>
#include <QHash>
#include <QIODevice>

#include <algorithm>
#include <array>
#include <string_view>

static void init_unicode_resources() { Q_INIT_RESOURCE(unicode); }

namespace patchy::ui {

namespace {

constexpr char32_t kFirstHangulSyllable = 0xAC00;

struct NamedRange {
  char32_t first{0};
  char32_t last{0};
  QByteArray prefix;  // "CJK UNIFIED IDEOGRAPH-", "HANGUL SYLLABLE"
};

struct NameEntry {
  char32_t code{0};
  quint32 offset{0};  // of the name in CharacterList::text
  quint32 length{0};
};

struct CharacterList {
  QByteArray text;
  std::vector<NameEntry> names;  // in code order
  std::vector<NamedRange> ranges;
  std::vector<UnicodeBlock> blocks;
  QHash<char32_t, QString> short_names;

  CharacterList() {
    init_unicode_resources();
    QFile file(QStringLiteral(":/unicode/characters.txt"));
    if (!file.open(QIODevice::ReadOnly)) {
      return;
    }
    text = file.readAll();
    names.reserve(42000);
    for (qsizetype start = 0; start < text.size();) {
      auto end = text.indexOf('\n', start);
      end = end < 0 ? text.size() : end;
      read_line(start, end);
      start = end + 1;
    }
  }

  void read_line(qsizetype start, qsizetype end) {
    const auto line = QByteArray::fromRawData(text.constData() + start, end - start);
    if (line.isEmpty() || line.front() == '#') {
      return;
    }
    if (line.size() > 2 && line.at(1) == ' ') {
      const auto fields = line.split(' ');
      if (line.front() == 'A' && fields.size() == 3) {
        short_names.insert(fields[1].toUInt(nullptr, 16), QString::fromLatin1(fields[2]));
      } else if (fields.size() > 3) {
        const char32_t first = fields[1].toUInt(nullptr, 16);
        const char32_t last = fields[2].toUInt(nullptr, 16);
        const auto name = fields.mid(3).join(' ');
        if (line.front() == 'B') {
          blocks.push_back({first, last, QString::fromLatin1(name)});
        } else {
          ranges.push_back({first, last, name});
        }
      }
      return;
    }
    if (const auto space = line.indexOf(' '); space > 0) {
      names.push_back({static_cast<char32_t>(line.left(space).toUInt(nullptr, 16)),
                       static_cast<quint32>(start + space + 1), static_cast<quint32>(line.size() - space - 1)});
    }
  }

  [[nodiscard]] std::string_view name(const NameEntry& entry) const {
    return {text.constData() + entry.offset, entry.length};
  }
};

const CharacterList& character_list() {
  static const CharacterList list;
  return list;
}

// Hangul syllable names are made from the letters of the syllable (the standard, 3.12).
QByteArray hangul_syllable_letters(char32_t code) {
  static constexpr std::array kLead{"G", "GG", "N", "D", "DD", "R", "M", "B", "BB", "S", "SS", "", "J", "JJ", "C", "K", "T", "P", "H"};
  static constexpr std::array kVowel{"A",  "AE", "YA", "YAE", "EO", "E",  "YEO", "YE", "O",  "WA", "WAE",
                                     "OE", "YO", "U",  "WEO", "WE", "WI", "YU",  "EU", "YI", "I"};
  static constexpr std::array kTail{"",   "G",  "GG", "GS", "N",  "NJ", "NH", "D", "L",  "LG", "LM", "LB", "LS", "LT",
                                    "LP", "LH", "M",  "B",  "BS", "S",  "SS", "NG", "J", "C",  "K",  "T",  "P",  "H"};
  const auto index = static_cast<std::size_t>(code - kFirstHangulSyllable);
  return QByteArray(kLead.at(index / 588)) + kVowel.at(index % 588 / 28) + kTail.at(index % 28);
}

QByteArray name_from_range(const NamedRange& range, char32_t code) {
  return range.first == kFirstHangulSyllable
             ? range.prefix + ' ' + hangul_syllable_letters(code)
             : range.prefix + QByteArray::number(static_cast<uint>(code), 16).toUpper();
}

// Whether a word of `name` starts with `word`.
bool name_has_word(std::string_view name, std::string_view word) {
  for (auto at = name.find(word); at != std::string_view::npos; at = name.find(word, at + 1)) {
    if (at == 0 || name[at - 1] == ' ' || name[at - 1] == '-') {
      return true;
    }
  }
  return false;
}

}  // namespace

QString unicode_character_name(char32_t code) {
  const auto& list = character_list();
  const auto found = std::lower_bound(list.names.begin(), list.names.end(), code,
                                      [](const NameEntry& entry, char32_t wanted) { return entry.code < wanted; });
  if (found != list.names.end() && found->code == code) {
    const auto name = list.name(*found);
    return QString::fromLatin1(name.data(), static_cast<qsizetype>(name.size()));
  }
  for (const auto& range : list.ranges) {
    if (code >= range.first && code <= range.last) {
      return QString::fromLatin1(name_from_range(range, code));
    }
  }
  return {};
}

QString unicode_character_short_name(char32_t code) { return character_list().short_names.value(code); }

const std::vector<UnicodeBlock>& unicode_blocks() { return character_list().blocks; }

const UnicodeBlock* unicode_block_of(char32_t code) {
  const auto& blocks = unicode_blocks();
  const auto found = std::lower_bound(blocks.begin(), blocks.end(), code,
                                      [](const UnicodeBlock& block, char32_t wanted) { return block.last < wanted; });
  return found != blocks.end() && code >= found->first ? &*found : nullptr;
}

std::vector<char32_t> unicode_characters_named(const QString& words) {
  const auto wanted = words.toUpper().toLatin1().simplified().split(' ');
  std::vector<char32_t> found;
  if (wanted.front().isEmpty()) {
    return found;
  }
  const auto matches = [&wanted](std::string_view name) {
    return std::all_of(wanted.begin(), wanted.end(), [name](const QByteArray& word) {
      return name_has_word(name, {word.constData(), static_cast<std::size_t>(word.size())});
    });
  };
  const auto& list = character_list();
  for (const auto& entry : list.names) {
    if (matches(list.name(entry))) {
      found.push_back(entry.code);
    }
  }
  // The names made by rule differ only in the code (which the search takes as a code) and, for Hangul, in
  // the syllable's letters.
  for (const auto& range : list.ranges) {
    if (range.first == kFirstHangulSyllable) {
      for (auto code = range.first; code <= range.last; ++code) {
        const auto name = name_from_range(range, code);
        if (matches({name.constData(), static_cast<std::size_t>(name.size())})) {
          found.push_back(code);
        }
      }
    } else if (const auto& prefix = range.prefix; matches({prefix.constData(), static_cast<std::size_t>(prefix.size())})) {
      for (auto code = range.first; code <= range.last; ++code) {
        found.push_back(code);
      }
    }
  }
  std::sort(found.begin(), found.end());
  return found;
}

bool parse_character_code(QStringView text, TypedCharacterCode& typed) {
  const auto written = text.trimmed();
  bool only_code = false;
  auto digits = written;
  for (const auto* prefix : {"U+", "0x", "\\u", "&#x"}) {
    if (written.startsWith(QLatin1String(prefix), Qt::CaseInsensitive)) {
      digits = written.sliced(static_cast<qsizetype>(std::string_view(prefix).size()));
      only_code = true;
      break;
    }
  }
  if (digits.endsWith(QLatin1Char(';'))) {
    digits.chop(1);
  }
  if (digits.size() > 6 || digits.size() < (only_code ? 1 : 4)) {
    return false;
  }
  bool ok = false;
  const auto code = digits.toUInt(&ok, 16);
  if (!ok || code > 0x10FFFF || QChar::isSurrogate(code) || digits.front() == QLatin1Char('+') ||
      digits.front() == QLatin1Char('-')) {
    return false;  // half of a pair is no character
  }
  typed = {static_cast<char32_t>(code), only_code};
  return true;
}

QString character_code_text(char32_t code) {
  return QStringLiteral("U+%1").arg(QString::number(static_cast<uint>(code), 16).toUpper(), 4, QLatin1Char('0'));
}

}  // namespace patchy::ui
