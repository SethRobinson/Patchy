#include "ui/glyph_grid.hpp"

#include "ui/text_font_service.hpp"
#include "ui/text_picture_glyphs.hpp"
#include "ui/theme_palette.hpp"
#include "ui/ui_text_size.hpp"
#include "ui/unicode_characters.hpp"

#include <QCoreApplication>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QToolTip>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <list>
#include <span>

namespace patchy::ui {

namespace {

// Glyph outlines are taken at this size and scaled to the cell.
constexpr double kOutlineSize = 100.0;
constexpr std::size_t kKeptFaces = 32;
constexpr int kKeptCellPictures = 2000;
// Of a cell's side: the letter size, where the baseline sits, and the edge a large glyph keeps free.
constexpr double kLetterSize = 0.56;
constexpr double kBaseline = 0.68;
constexpr double kCellEdge = 0.08;

std::span<const std::uint8_t> bytes_of(const QByteArray& table) {
  return {reinterpret_cast<const std::uint8_t*>(table.constData()), static_cast<std::size_t>(table.size())};
}

bool is_text_character(char32_t code) {
  return code >= 0x20 && !(code >= 0x7F && code <= 0x9F) && code != 0x2028 && code != 0x2029 &&
         (code & 0xFFFE) != 0xFFFE && !(code >= 0xFDD0 && code <= 0xFDEF) && code != 0xFEFF && code != 0xFFFC;
}

bool is_mark(char32_t code) {
  switch (QChar::category(code)) {
    case QChar::Mark_NonSpacing:
    case QChar::Mark_SpacingCombining:
    case QChar::Mark_Enclosing:
      return true;
    default:
      return false;
  }
}

std::shared_ptr<const GlyphFace> load_glyph_face(const QString& family, const QString& style) {
  if (!available_text_family_match(family).has_value() && !available_text_family_style_match(family).has_value()) {
    return nullptr;
  }
  const auto font = glyph_face_font(family, style);
  // Asked for a writing system the face has: for any other Qt answers with a stand-in.
  const auto systems = QFontDatabase::writingSystems(font.families().value(0));
  auto raw = QRawFont::fromFont(font, systems.isEmpty() ? QFontDatabase::Any : systems.front());
  if (!raw.isValid()) {
    return nullptr;
  }
  raw.setPixelSize(kOutlineSize);
  const bool pictures = font_draws_pictures(raw);
  return std::make_shared<GlyphFace>(GlyphFace{family, style, std::move(raw), pictures});
}

}  // namespace

QFont glyph_face_font(const QString& family, const QString& style) {
  const auto flags = text_style_flags_for_style(family, style);
  return render_text_font_for_display_family(family, static_cast<int>(kOutlineSize), flags.bold, flags.italic, 3, style);
}

std::shared_ptr<const GlyphFace> glyph_face(const QString& family, const QString& style) {
  static std::list<std::shared_ptr<const GlyphFace>> faces;  // the one asked for last in front
  const auto found = std::find_if(faces.begin(), faces.end(), [&](const auto& face) {
    return face->family == family && face->style == style;
  });
  if (found != faces.end()) {
    faces.splice(faces.begin(), faces, found);
    return faces.front();
  }
  auto face = load_glyph_face(family, style);
  if (face == nullptr) {
    return nullptr;  // asked again next time: the font may be added meanwhile
  }
  if (faces.empty()) {
    // The faces must go before the font database does.
    qAddPostRoutine([] { faces.clear(); });
  }
  faces.push_front(std::move(face));
  if (faces.size() > kKeptFaces) {
    faces.pop_back();
  }
  return faces.front();
}

std::vector<FontCharacter> glyph_face_characters(const GlyphFace& face) {
  auto characters = font_characters(bytes_of(face.raw.fontTable("cmap")), font_glyph_count(bytes_of(face.raw.fontTable("maxp"))));
  std::erase_if(characters, [](const FontCharacter& character) { return !is_text_character(character.code); });
  return characters;
}

QString glyph_cell_description(const GlyphCell& cell) {
  auto name = unicode_character_name(cell.code);
  if (name.isEmpty()) {
    name = QChar::category(cell.code) == QChar::Other_PrivateUse
               ? QCoreApplication::translate("patchy::ui::GlyphsPanel", "private use, no name")
               : QCoreApplication::translate("patchy::ui::GlyphsPanel", "no name");
  }
  return character_code_text(cell.code) + QLatin1Char(' ') + name;
}

GlyphGrid::GlyphGrid(QWidget* parent) : QAbstractScrollArea(parent), pictures_(kKeptCellPictures) {
  setFocusPolicy(Qt::StrongFocus);
  setFrameShape(QFrame::NoFrame);
  setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  viewport()->setMouseTracking(true);
}

void GlyphGrid::set_cells(std::vector<GlyphCell> cells) {
  cells_ = std::move(cells);
  current_ = -1;
  hovered_ = -1;
  verticalScrollBar()->setValue(0);
  update_scroll_range();
  viewport()->update();
}

void GlyphGrid::set_cell_side(int side) {
  side = std::max(16, side);
  if (side == side_) {
    return;
  }
  // The cell at the top stays there, or the marked one when it is on show.
  const auto marked = cell_rect(current_);
  const int keep = marked.isValid() && viewport()->rect().intersects(marked) ? current_ : index_at(QPoint(left_margin(), 0));
  side_ = side;
  pictures_.clear();
  update_scroll_range();
  if (keep >= 0) {
    verticalScrollBar()->setValue(keep / columns() * side_);
  }
  updateGeometry();
  viewport()->update();
}

void GlyphGrid::set_single_row(bool single_row) {
  single_row_ = single_row;
  setVerticalScrollBarPolicy(single_row ? Qt::ScrollBarAlwaysOff : Qt::ScrollBarAsNeeded);
  setSizePolicy(QSizePolicy::Expanding, single_row ? QSizePolicy::Fixed : QSizePolicy::Expanding);
  updateGeometry();
}

void GlyphGrid::set_current_index(int index) {
  index = index < static_cast<int>(cells_.size()) ? std::max(-1, index) : -1;
  if (index >= 0 && !single_row_) {
    const int top = index / columns() * side_;
    auto* bar = verticalScrollBar();
    if (top < bar->value()) {
      bar->setValue(top);
    } else if (top + side_ > bar->value() + viewport()->height()) {
      bar->setValue(top + side_ - viewport()->height());
    }
  }
  if (index != current_) {
    current_ = index;
    viewport()->update();
    emit current_changed(index);
  }
}

int GlyphGrid::columns() const { return std::max(1, viewport()->width() / side_); }

// The room that is left over stands on both sides.
int GlyphGrid::left_margin() const { return single_row_ ? 0 : std::max(0, (viewport()->width() - columns() * side_) / 2); }

QRect GlyphGrid::cell_rect(int index) const {
  if (index < 0 || index >= static_cast<int>(cells_.size()) || (single_row_ && index >= columns())) {
    return {};
  }
  return {left_margin() + index % columns() * side_, index / columns() * side_ - verticalScrollBar()->value(), side_, side_};
}

int GlyphGrid::index_at(const QPoint& position) const {
  const int x = position.x() - left_margin();
  const int y = position.y() + verticalScrollBar()->value();
  if (x < 0 || y < 0 || x >= columns() * side_ || (single_row_ && y >= side_)) {
    return -1;
  }
  const int index = y / side_ * columns() + x / side_;
  return index < static_cast<int>(cells_.size()) ? index : -1;
}

QSize GlyphGrid::minimumSizeHint() const { return {side_ * 3, single_row_ ? side_ : side_ * 2}; }

void GlyphGrid::update_scroll_range() {
  const int rows = single_row_ ? 1 : (static_cast<int>(cells_.size()) + columns() - 1) / columns();
  auto* bar = verticalScrollBar();
  bar->setRange(0, std::max(0, rows * side_ - viewport()->height()));
  bar->setPageStep(std::max(side_, viewport()->height()));
  bar->setSingleStep(side_);
}

void GlyphGrid::set_hovered(int index) {
  if (index == hovered_) {
    return;
  }
  viewport()->update(cell_rect(hovered_));
  hovered_ = index;
  viewport()->update(cell_rect(hovered_));
  emit hovered(index);
}

QPixmap GlyphGrid::draw_cell(const GlyphCell& cell) const {
  const double ratio = viewport()->devicePixelRatioF();
  QPixmap picture(QSize(side_, side_) * ratio);
  picture.setDevicePixelRatio(ratio);
  picture.fill(Qt::transparent);
  QPainter painter(&picture);
  painter.setRenderHint(QPainter::Antialiasing);
  const auto& raw = cell.face->raw;
  const double scale = side_ * kLetterSize / kOutlineSize;
  const auto outline = cell.face->pictures ? QPainterPath() : raw.pathForGlyph(cell.glyph);
  QRectF ink = cell.face->pictures ? picture_glyph_ink(raw, cell.glyph) : outline.boundingRect();
  bool has_picture = cell.face->pictures && !ink.isEmpty();
  auto path = outline;
  if (cell.face->pictures && !has_picture) {  // an emoji face's plain letters
    path = raw.pathForGlyph(cell.glyph);
    ink = path.boundingRect();
  }
  if (ink.isEmpty()) {
    // Nothing to see: the character's short name, or its code, in a dashed frame.
    auto label = unicode_character_short_name(cell.code);
    if (label.isEmpty()) {
      label = QString::number(static_cast<uint>(cell.code), 16).toUpper().rightJustified(4, QLatin1Char('0'));
    }
    const auto frame = QRectF(0, 0, side_, side_).adjusted(3.5, 3.5, -3.5, -3.5);
    painter.setPen(QPen(theme().text_disabled, 1.0, Qt::DashLine));
    painter.drawRoundedRect(frame, 3.0, 3.0);
    auto font = this->font();
    font.setPixelSize(std::max(7, side_ / 4));
    const double width = QFontMetricsF(font).horizontalAdvance(label);
    if (width > frame.width() - 4.0) {
      font.setPixelSize(std::max(6, static_cast<int>(font.pixelSize() * (frame.width() - 4.0) / width)));
    }
    painter.setFont(font);
    painter.setPen(theme().text_secondary);
    painter.drawText(frame, Qt::AlignCenter, label);
    return picture;
  }
  const double free = side_ * (1.0 - 2.0 * kCellEdge);
  const double fit = std::min({1.0, free / (ink.width() * scale), free / (ink.height() * scale)});
  const double drawn = scale * fit;
  const double x = (side_ - ink.width() * drawn) / 2.0 - ink.left() * drawn;
  double y = side_ * kBaseline;
  y = std::max(y, side_ * kCellEdge - ink.top() * drawn);
  y = std::min(y, side_ * (1.0 - kCellEdge) - ink.bottom() * drawn);
  if (is_mark(cell.code)) {
    // A mark stands on a letter it does not have here: a dotted ring in its place.
    const double radius = 0.22 * kOutlineSize * drawn;
    QPen dots(theme().text_disabled, 1.0, Qt::DotLine);
    painter.setPen(dots);
    painter.setBrush(Qt::NoBrush);
    painter.drawEllipse(QPointF(side_ / 2.0, y - radius), radius, radius);
  }
  painter.translate(x, y);
  painter.scale(drawn, drawn);
  if (has_picture) {
    draw_picture_glyph(painter, QPointF(0.0, 0.0), raw, cell.glyph, theme().text_primary);
  } else {
    painter.fillPath(path, theme().text_primary);
  }
  return picture;
}

const QPixmap& GlyphGrid::cell_picture(const GlyphCell& cell) {
  const double ratio = viewport()->devicePixelRatioF();
  if (pictures_theme_ != theme_generation() || pictures_ratio_ != ratio) {
    pictures_.clear();
    pictures_theme_ = theme_generation();
    pictures_ratio_ = ratio;
  }
  const auto key = QStringLiteral("%1\n%2\n%3\n%4")
                       .arg(cell.face->family, cell.face->style, QString::number(cell.glyph),
                            QString::number(static_cast<uint>(cell.code), 16));
  if (const auto* known = pictures_.object(key); known != nullptr) {
    return *known;
  }
  ++drawn_cells_;
  auto* picture = new QPixmap(draw_cell(cell));
  pictures_.insert(key, picture);
  return *picture;
}

void GlyphGrid::paintEvent(QPaintEvent* event) {
  QPainter painter(viewport());
  painter.fillRect(event->rect(), theme().field_bg_large);
  const int first_row = std::max(0, (verticalScrollBar()->value() + event->rect().top()) / side_);
  const int last_row = (verticalScrollBar()->value() + event->rect().bottom()) / side_;
  const int first = first_row * columns();
  const int last = std::min(static_cast<int>(cells_.size()), (last_row + 1) * columns());
  for (int index = first; index < last; ++index) {
    const auto rect = cell_rect(index);
    if (rect.isEmpty() || !rect.intersects(event->rect())) {
      continue;
    }
    if (index == current_ || index == hovered_) {
      painter.setRenderHint(QPainter::Antialiasing, true);
      painter.setPen(index == current_ && hasFocus() ? QPen(theme().accent, 1.0) : QPen(Qt::NoPen));
      painter.setBrush(index == current_ ? theme().selection_soft_bg : theme().list_row_hover_bg);
      painter.drawRoundedRect(QRectF(rect).adjusted(1.5, 1.5, -1.5, -1.5), 4.0, 4.0);
      painter.setRenderHint(QPainter::Antialiasing, false);
    }
    if (const auto& cell = cells_[static_cast<std::size_t>(index)]; cell.face != nullptr) {
      painter.drawPixmap(rect.topLeft(), cell_picture(cell));
    }
  }
}

namespace {

// A letter, a space, Backspace or Delete, without a modifier that makes it a command (AltGr letters
// come with Ctrl and Alt both).
bool is_text_key(const QKeyEvent& event) {
  const auto modifiers = event.modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
  if (modifiers != Qt::NoModifier && modifiers != (Qt::ControlModifier | Qt::AltModifier)) {
    return false;
  }
  return event.key() == Qt::Key_Backspace || event.key() == Qt::Key_Delete ||
         (!event.text().isEmpty() && event.text().front().isPrint());
}

}  // namespace

bool GlyphGrid::event(QEvent* event) {
  // Enter and the arrows are the grid's own while it has the keyboard, whatever command uses them.
  if (event->type() == QEvent::ShortcutOverride) {
    switch (static_cast<QKeyEvent*>(event)->key()) {
      case Qt::Key_Return:
      case Qt::Key_Enter:
      case Qt::Key_Escape:
      case Qt::Key_Left:
      case Qt::Key_Right:
      case Qt::Key_Up:
      case Qt::Key_Down:
      case Qt::Key_Home:
      case Qt::Key_End:
      case Qt::Key_PageUp:
      case Qt::Key_PageDown:
        if ((static_cast<QKeyEvent*>(event)->modifiers() & ~Qt::KeypadModifier) == Qt::NoModifier) {
          event->accept();
          return true;
        }
        break;
      default:
        break;
    }
    if (hands_on_text_keys_ && is_text_key(*static_cast<QKeyEvent*>(event))) {
      event->accept();
      return true;
    }
  }
  return QAbstractScrollArea::event(event);
}

bool GlyphGrid::viewportEvent(QEvent* event) {
  if (event->type() == QEvent::ToolTip) {
    const auto* help = static_cast<QHelpEvent*>(event);
    const int index = index_at(help->pos());
    if (index < 0) {
      QToolTip::hideText();
    } else {
      const auto& cell = cells_[static_cast<std::size_t>(index)];
      auto text = glyph_cell_description(cell);
      if (single_row_ && cell.face != nullptr) {
        text += QLatin1Char('\n') + cell.face->family + (cell.face->style.isEmpty() ? QString() : QLatin1Char(' ') + cell.face->style);
      }
      QToolTip::showText(help->globalPos(), text, viewport(), cell_rect(index));
    }
    return true;
  }
  if (event->type() == QEvent::Leave) {
    set_hovered(-1);
  }
  return QAbstractScrollArea::viewportEvent(event);
}

void GlyphGrid::resizeEvent(QResizeEvent* event) {
  // The cell at the top stays at the top when the rows get longer or shorter.
  const int top = verticalScrollBar()->value() / side_ * std::max(1, event->oldSize().width() / side_);
  const bool other_rows = event->oldSize().width() > 0 && event->oldSize().width() / side_ != event->size().width() / side_;
  QAbstractScrollArea::resizeEvent(event);
  update_scroll_range();
  if (other_rows && top > 0) {
    verticalScrollBar()->setValue(top / columns() * side_);
  }
}

void GlyphGrid::wheelEvent(QWheelEvent* event) {
  if (event->modifiers().testFlag(Qt::ControlModifier)) {
    if (event->angleDelta().y() != 0) {
      emit zoom_requested(event->angleDelta().y() > 0 ? 1 : -1);
    }
    event->accept();
    return;
  }
  if (single_row_) {
    event->ignore();
    return;
  }
  QAbstractScrollArea::wheelEvent(event);
  set_hovered(index_at(viewport()->mapFromGlobal(event->globalPosition().toPoint())));
}

void GlyphGrid::mousePressEvent(QMouseEvent* event) {
  if (event->button() == Qt::LeftButton) {
    if (const int index = index_at(event->position().toPoint()); index >= 0) {
      set_current_index(index);
    }
  }
  event->accept();
}

void GlyphGrid::mouseDoubleClickEvent(QMouseEvent* event) {
  if (event->button() == Qt::LeftButton) {
    if (const int index = index_at(event->position().toPoint()); index >= 0) {
      set_current_index(index);
      emit activated(index, false);
    }
  }
  event->accept();
}

void GlyphGrid::mouseMoveEvent(QMouseEvent* event) { set_hovered(index_at(event->position().toPoint())); }

void GlyphGrid::keyPressEvent(QKeyEvent* event) {
  const int count = single_row_ ? std::min(columns(), static_cast<int>(cells_.size())) : static_cast<int>(cells_.size());
  const int page = std::max(1, viewport()->height() / side_) * columns();
  const auto go = [this, count, event](int index) {
    if (count > 0) {
      set_current_index(std::clamp(index, 0, count - 1));
    }
    event->accept();
  };
  if (hands_on_text_keys_ && is_text_key(*event)) {
    event->accept();
    emit text_key_pressed(event);
    return;
  }
  if ((event->modifiers() & ~Qt::KeypadModifier) != Qt::NoModifier) {
    event->ignore();
    return;
  }
  // The arrows go on from the marked cell; without one they mark the first.
  const int from = current_;
  switch (event->key()) {
    case Qt::Key_Left: go(from - 1); return;
    case Qt::Key_Right: go(from + 1); return;
    case Qt::Key_Up: go(from < columns() ? std::max(0, from) : from - columns()); return;
    case Qt::Key_Down: go(from < 0 ? 0 : from + columns() < count ? from + columns() : from); return;
    case Qt::Key_Home: go(0); return;
    case Qt::Key_End: go(count - 1); return;
    case Qt::Key_PageUp: go(from - page); return;
    case Qt::Key_PageDown: go(from + page); return;
    case Qt::Key_Return:
    case Qt::Key_Enter:
      if (current_ >= 0 && !event->isAutoRepeat()) {
        emit activated(current_, true);
      }
      event->accept();
      return;
    case Qt::Key_Escape:
      emit escape_pressed();
      event->accept();
      return;
    default: event->ignore(); return;
  }
}

void GlyphGrid::focusInEvent(QFocusEvent* event) {
  QAbstractScrollArea::focusInEvent(event);
  if (current_ < 0 && !cells_.empty() && event->reason() != Qt::MouseFocusReason) {
    set_current_index(0);
  }
  viewport()->update();
}

void GlyphGrid::focusOutEvent(QFocusEvent* event) {
  QAbstractScrollArea::focusOutEvent(event);
  viewport()->update();
}

}  // namespace patchy::ui
