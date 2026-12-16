#pragma once

#include <QAbstractButton>
#include <QGroupBox>
#include <QPointer>

class QPaintEvent;

namespace patchy::ui {

// A small info mark (info_mark_icon) that paints its icon centered in its own rectangle and
// the theme's hover fill, so it keeps the size and place its owner gives it: give it a fixed
// size. A QToolButton picks up the app sheet's tool button rules (a 26 px minimum height,
// padding), which made one beside a group title taller than the title and pushed its ring onto
// the frame line. The Animation Preview's Playback group (GitHub issue 666) and the save
// options dialogs' Animation group and Compression label (GitHub issue 854) use it.
class InfoMarkButton final : public QAbstractButton {
public:
  explicit InfoMarkButton(QWidget* parent);

  QSize sizeHint() const override { return size(); }

protected:
  void paintEvent(QPaintEvent* event) override;
};

// An InfoMarkButton whose text is its tooltip: hovering shows it, and a click shows it at once
// for pens and touch screens that never hover (Clone Source's offset mark does the same).
// `accessible_name` names the mark; the text is its accessible description. 16 x 12 px with a
// 12 px icon beside a group title (TitleButtonGroupBox), 16 x 16 with a 14 px icon elsewhere.
[[nodiscard]] InfoMarkButton* make_info_tip_mark(QWidget* parent, const QString& object_name, const QString& text,
                                                 const QString& accessible_name, bool beside_group_title);

// A group box with a small button just right of its title (the Playback group's info mark,
// GitHub issue 666). The style draws the title, so the button is placed against the title's
// rectangle after every geometry, style or text change. The title sits above the frame's top
// line, which runs on under it, so the button sits there too: centered on the title, and
// moved up when needed so its bottom clears the line by a pixel (a mark reaching the line
// covered part of it on Windows). Where the title's rectangle reaches the line (the native
// Windows styles and QMacStyle run the line through the title, so a 12 px mark could not clear
// it; Fusion keeps the title above it), the box takes a top margin of the title's height plus
// one, which puts the line one clear row under the title. Where no sheet places the title (the
// app sheet does that on macOS only), the style then draws the title inside the margin's
// border, so it moves down with the margin and still sits on the line: the box's sheet pins
// it to the top of the margin as well.
// The restyle never runs away (GitHub issue 780: the margin used to follow the title's bottom
// edge, which on Windows grew with every restyle until the stack overflowed): the margin comes
// from the title's height, which no margin changes, a call makes at most the two restyles above,
// and a call that arrives from inside one of them returns at once.
// The Animation Preview's two groups use this class so their titles match; so does the
// Animation group of the WebP, JPEG XL and GIF options dialogs (GitHub issue 854).
class TitleButtonGroupBox final : public QGroupBox {
public:
  TitleButtonGroupBox(const QString& title, QWidget* parent) : QGroupBox(title, parent) {}

  void set_title_button(QAbstractButton* button);

protected:
  void resizeEvent(QResizeEvent* event) override;
  void changeEvent(QEvent* event) override;
  bool event(QEvent* event) override;

private:
  struct TitleRects {
    QRect label;
    QRect frame;
  };

  [[nodiscard]] TitleRects title_rects() const;
  // The margin that puts the frame line one clear row under a title of this height.
  void apply_title_margin(int title_height);
  void place_button();

  QPointer<QAbstractButton> button_;
  int applied_top_margin_ = -1;
  // The box's own sheet also places the title (styles that draw it inside the margin's border).
  bool title_pinned_ = false;
  int title_left_ = 0;
  bool placing_ = false;
};

}  // namespace patchy::ui
