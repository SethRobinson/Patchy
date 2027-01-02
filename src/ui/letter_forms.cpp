#include "ui/letter_forms.hpp"

#include "core/opentype_tables.hpp"
#include "ui/text_document.hpp"

#include <QFont>
#include <QLatin1StringView>

#include <utility>

namespace patchy::ui {

namespace {

// The glyph `text` becomes in `font` with one feature on; 0 when that is not one glyph.
quint32 glyph_with_feature(const QString& text, QFont font, const std::string& feature, int choice) {
  const auto tag = QFont::Tag::fromString(QLatin1StringView(feature.data(), static_cast<qsizetype>(feature.size())));
  if (!tag.has_value()) {
    return 0;
  }
  font.setFeature(*tag, static_cast<quint32>(choice));
  const auto glyphs = shaped_text_glyphs(text, font);
  return glyphs.size() == 1 ? glyphs.front() : 0;
}

}  // namespace

LetterForms letter_forms(const GlyphFace& face, char32_t letter) {
  LetterForms forms;
  const auto text = QString::fromUcs4(&letter, 1);
  const auto own = face.raw.glyphIndexesForString(text);
  if (own.isEmpty() || own.front() == 0) {
    return forms;  // another font draws it
  }
  const auto font = glyph_face_font(face.family, face.style);
  const auto plain = shaped_text_glyphs(text, font);
  if (plain.size() != 1 || plain.front() == 0) {
    return forms;
  }
  forms.ordinary = plain.front();
  const auto table = face.raw.fontTable("GSUB");
  const auto listed = font_glyph_forms(
      {reinterpret_cast<const std::uint8_t*>(table.constData()), static_cast<std::size_t>(table.size())}, forms.ordinary);
  for (const auto& form : listed) {
    for (const auto& step : form.steps) {
      psd::PsdPickedGlyph picked{static_cast<int>(form.glyph), step.feature, static_cast<int>(step.choice)};
      if (psd::valid_picked_glyph(picked) && glyph_with_feature(text, font, step.feature, picked.choice) == form.glyph) {
        forms.others.push_back(std::move(picked));
        break;
      }
    }
  }
  return forms;
}

quint32 selected_letter_glyph(const GlyphFace& face, const SelectedLetter& letter) {
  const auto text = QString::fromUcs4(&letter.letter, 1);
  auto font = glyph_face_font(face.family, face.style);
  if (letter.picked.has_value()) {
    return letter.picked->feature.empty() ? static_cast<quint32>(letter.picked->glyph)
                                          : glyph_with_feature(text, font, letter.picked->feature, letter.picked->choice);
  }
  for (int set = 0; set < 20; ++set) {
    if ((letter.stylistic_sets >> set & 1U) != 0U) {
      font.setFeature(stylistic_set_feature(set), 1);
    }
  }
  const auto glyphs = shaped_text_glyphs(text, font);
  return glyphs.size() == 1 ? glyphs.front() : 0;
}

}  // namespace patchy::ui
