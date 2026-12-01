#pragma once

#include "ui/book_scan_project.hpp"
#include "ui/scanner_session.hpp"

#include <QDialog>
#include <QElapsedTimer>
#include <QImage>
#include <QMap>
#include <QPointer>

#include <map>
#include <memory>
#include <optional>
#include <vector>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QProgressBar;
class QProgressDialog;
class QPushButton;
class QSlider;
class QStackedWidget;
class QVBoxLayout;

namespace patchy::ui {

class BookScanPreview;
class OcrEnginePicker;
class BookScanStepBar;
class BookPlacementPicture;

// File > Import > Scan a Book to PDF (docs/book-scan.md): one non-modal wizard window.
// Setup (project folder, title, scanner) -> Cover (outline, spine, up direction,
// reading direction, capture settings) -> Scanning (one Scan per spread) -> Review and
// export (page order, page size, output mode, PDF). The project folder is saved after
// every scan and edit, so closing the window or a crash keeps the work: the setup step
// finds the book in its folder and continues it.
class BookScanDialog final : public QDialog {
  Q_OBJECT

public:
  enum class Step { Setup, Cover, Scanning, Review };

  explicit BookScanDialog(QWidget* parent);
  ~BookScanDialog() override;

  [[nodiscard]] Step step() const noexcept { return step_; }
  [[nodiscard]] const BookProject& project() const noexcept { return project_; }

  // Test and script surface: the same actions the buttons run, without file dialogs.
  void set_project_folder(const QString& folder);
  void set_title(const QString& title);
  // The book saved in the chosen folder, at its scanning or review step.
  void continue_book();
  // Deletes the files of the book saved in the chosen folder (after asking, unless
  // quiet) and keeps the folder for a new book.
  void start_over();
  // The scanning step's Pages choice. With scans highlighted in the page strip it changes
  // exactly those scans (the ones already in `mode` are left as they are) and not the next
  // scans' setting; with none highlighted it only sets what the next scans hold, and no
  // scan made so far changes. Nothing happens while the cover is shown.
  void set_scan_mode(BookScanMode mode);
  // The book's binding margin in inches: the strip left out on each side of every
  // spread's divider. Remembered for new books.
  void set_binding_margin(double inches);
  // The binding margin of a cover scanned in one piece, in inches: the strip left out next
  // to each spine line, on the front cover and on the back cover. This book's alone (the
  // next book starts at 0); nothing happens for covers scanned one at a time.
  void set_cover_binding_margin(double inches);
  // Whether each new scan is detected, or takes the boxes of the scan before it.
  void set_detect_each_scan(bool detect);
  void start_cover_scan();
  // Covers one at a time (BookCoverStyle::Separate): the cover step's Scan Back Cover.
  void start_back_cover_scan();
  // The setup step's choice of how the covers are scanned.
  void set_cover_style(BookCoverStyle style);
  // Separate covers: which one the cover step and the scanning step's cover editor show.
  void show_back_cover(bool back);
  [[nodiscard]] bool back_cover_shown() const noexcept { return back_cover_shown_; }
  void skip_cover();
  void start_page_scanning();
  void start_page_scan();
  void rescan_last();
  // Scanning step: a scan (its index, the newest included) or the cover highlighted and
  // shown in the box editor with its options, as a click on its thumbnail does; Back to
  // Next Pages drops the highlight and shows the newest scan again.
  void select_scan_for_editing(int index);
  void select_cover_for_editing();
  // Highlights these scans (as Ctrl+click adds them one by one); the box editor shows
  // `shown`, or the last of them when it is not among them. None: Back to Next Pages.
  void highlight_scans(const std::vector<int>& scans, int shown = -1);
  // Every scan highlighted (Select All Scans, Ctrl+A); covers never are.
  void select_all_scans();
  // A click on the page strip's item at `row` with the modifiers of that click: a plain
  // click highlights the page's scan alone, Ctrl toggles it, Shift takes every scan from
  // the last one clicked to this one. A cover is shown alone.
  void strip_page_clicked(int row, Qt::KeyboardModifiers modifiers);
  // A click on the page strip's empty space with the modifiers of that click: Back to Next
  // Pages for a highlighted scan, several, or the cover shown. Nothing with Ctrl or Shift
  // held (a click that missed a page keeps the highlight), and nothing at all when there is
  // no highlight to clear.
  void strip_empty_clicked(Qt::KeyboardModifiers modifiers);
  void back_to_next_pages();
  // Rescans what the scanning step shows: the newest scan, a highlighted one, or the cover.
  void rescan_selected();
  // The scanning step's Delete (docs/book-scan-delete.md): deletes the highlighted scans,
  // or with none highlighted the newest scan, from the book and from its folder, after
  // asking (never when quiet). Whole scans only; nothing happens while a scan runs, with
  // the cover shown or with no scan. The book is saved without the scans first, and their
  // files are deleted only when that save succeeded.
  void delete_selected_scans();
  // Turns whole scans by clockwise quarter turns: the highlighted scans, each from the way
  // it lies now, or with none highlighted the scan the scanning step shows (the newest).
  // No other scan changes. 1 and 3 are Turn Right and Turn Left (the scan's pages are found
  // again), 2 is the 180 degree turn. The user's own action; nothing turns a scan from what
  // its image shows.
  void turn_selected_scan(int quarter_turns);
  // The scanning step's Use choice, for the same scans: every one of them that holds two
  // pages. A scan of one page has no sides and is left as it is.
  void set_scan_use(BookPageUse use);
  // The scans the user highlighted in the page strip, in ascending order. Empty while the
  // step waits for the next pages (the editor then shows the newest scan without a highlight).
  [[nodiscard]] const std::vector<int>& highlighted_scans() const noexcept { return picked_scans_; }
  // The scan the scanning step shows (-1 with none or the cover), and whether it is the cover.
  [[nodiscard]] int selected_scan() const;
  [[nodiscard]] bool cover_selected() const noexcept { return edit_cover_; }
  void finish_scanning();
  // Review step: moves the pages at `rows` (in the shown order) to stand before `before`,
  // as a drag and drop in the page list does.
  void move_review_pages(const std::vector<int>& rows, int before);
  // Writes the PDF. `ask_keep_folder` asks afterwards whether to keep the scan folder
  // (never when quiet); either answer returns to the setup step, ready for the next book,
  // with the export's result line shown there. A cancelled or failed export stays on the
  // review step.
  bool export_pdf(const QString& path, bool ask_keep_folder);
  [[nodiscard]] bool scan_in_progress() const;
  // True while a scanner is open for the following scans; a scanner turning on or off
  // closes it, and the next scan opens it again.
  [[nodiscard]] bool scanner_open() const noexcept { return session_open_; }
  // True while the scanning step listens for the scanner's own scan button: the step is
  // shown, the scanner declares one, it is listed, and the option is on.
  [[nodiscard]] bool scanner_button_listening() const noexcept { return scanner_button_listening_; }
  [[nodiscard]] QString last_error() const { return last_error_; }
  // Tests: no message boxes, no beep.
  void set_quiet(bool quiet) { quiet_ = quiet; }

protected:
  void done(int result) override;

private:
  void build_setup_page();
  // A box editor with its zoom row (- + 100% Fit) under it; `prefix` names the row's widgets.
  [[nodiscard]] QVBoxLayout* scan_view_column(BookScanPreview* preview, QWidget* page, const QString& prefix);
  // Before a scan file is replaced or deleted: the box editors let go of the full scan they
  // read for their zoom, and no read in flight opens the file afterwards.
  void release_scan_details();
  void build_cover_page();
  void build_scanning_page();
  void build_review_page();
  void go_to(Step step);
  bool ensure_project_folder();
  // `report` false: no message box when the scanner cannot be opened.
  bool ensure_session_open(bool report = true);
  void connect_session();
  void refresh_devices();
  // Fills the scanner list, keeping the selection when it is still there.
  void apply_devices(const std::vector<ScannerDeviceInfo>& devices);
  // A scanner turned on or off (docs/book-scan-scanners.md, "Scanners turning on and off").
  void devices_changed(const std::vector<ScannerDeviceInfo>& devices);
  // Lets go of the open scanner; the next scan opens it again.
  void drop_session();
  void start_session_scan(const ScanRequest& request);
  // A scan failed because the scanner went away: open it again and repeat the scan once.
  bool retry_after_device_loss();
  // The scanner's own scan button (docs/book-scan-scanners.md, "The scanner's own Scan button").
  // A press does what the Scan button does at that moment, or nothing.
  void scanner_button_pressed(const QString& device_id);
  // Shows the option when the scanner declares a button, and listens only while the
  // scanning step is shown with the option on and the scanner listed.
  void update_scanner_button();
  // Entering the scanning step: opens the book's scanner quietly when it is not open yet,
  // so the step can tell whether it has a scan button.
  void prepare_scanner_button();
  // The scanning step's instruction, and under it the scan button line while a press
  // would count.
  void show_instruction();
  void fill_resolution_combo();
  // Fills `combo` with the scanner's resolutions and selects the one nearest `dpi`.
  void fill_resolution_items(QComboBox* combo, int dpi);
  [[nodiscard]] int nearest_offered_dpi(int dpi) const;
  // The scanning step's Scan at and Mode: the next scans' settings, or what Rescan This
  // Scan uses for an earlier scan (that scan's own until changed).
  void refresh_capture_controls();
  void capture_controls_changed();
  void save_project_quietly();
  void scan_finished(const ScanResult& result);
  // Cancel Scan: asks the scanner to stop and shows at once that it will.
  void cancel_scan();
  void close_cancel_notice();
  // `back`: the back cover of a book scanned one cover at a time.
  void apply_cover_scan(const QString& file, double dpi, bool keep_settings, bool back);
  // The cover the editors show: the open book's outside, or the front or back cover.
  [[nodiscard]] BookCover* shown_cover();
  [[nodiscard]] bool separate_covers() const noexcept {
    return project_.cover_style == BookCoverStyle::Separate;
  }
  // The setup step's guide card: picture and steps for the chosen cover style.
  void update_setup_guide();
  // The cover step's controls that differ between one scan and one cover at a time.
  void update_cover_style_controls();
  // replace_index >= 0 rescans that scan; -1 adds a new one.
  void apply_page_scan(const QString& file, double dpi, ScanColorMode mode, int replace_index);
  [[nodiscard]] ScanRequest cover_scan_request() const;
  // Top of the book: turns every scan; a half turn keeps the boxes, a quarter turn detects again.
  void set_up_turns(int turns);
  // The book area in scanner coordinates, from the cover outline.
  void update_book_area();
  void edit_page(const BookPageRef& page);
  // True while the user has scans highlighted: the step's options then describe those
  // scans (the one shown, for the options of a single scan), not the next scans.
  [[nodiscard]] bool editing_picked_scan() const;
  // Makes `scans` the highlight and `shown` the scan in the editor; Rescan This Scan starts
  // from the shown scan's own settings when it is another scan than before.
  void set_picked_scans(std::vector<int> scans, int shown);
  void clear_picked_scans();
  // The scans a turn or a change of Use reaches: the highlighted ones, or with none
  // highlighted the newest scan, which the editor shows. None while the cover is shown.
  [[nodiscard]] std::vector<int> scans_to_change() const;
  // One scan's own turn: half a turn of boxes the user set, or with detection off, turns
  // the boxes; any other turn finds that scan's pages again.
  void turn_scan(int index, int quarter_turns);
  // The review step's Edit Scan with several pages selected: their scans highlighted
  // together in the scanning step, `shown` in the editor.
  void edit_scans(std::vector<int> scans, int shown);
  // Gives one scan the other number of pages: detected again in `mode`, Use and box edits
  // reset, its pages replaced where they stand in a custom page order.
  void convert_scan_pages(int index, BookScanMode mode);
  // The nearest scan before `before` that holds as many pages as `to` and lies the same way
  // at the same place on the glass, with its boxes carried over to `to` (an upright scan of
  // `upright_size`); nullopt when there is none. A spread's boxes never serve a one-page scan.
  [[nodiscard]] std::optional<SpreadLayout> earlier_scan_layout(int before, const BookScanEntry& to,
                                                                QSize upright_size) const;
  // What the Pages choice would change now, for the note beside it.
  void update_pages_note();
  // The scanning step's tooltips that follow the highlight: Pages, Use, Tilt, the turns and
  // Rescan say what they act on now (the next scans, the scan shown, the cover).
  void update_scanning_tooltips();
  // The Delete button's text (the newest scan, the highlighted one, or how many) and
  // whether it can be pressed now.
  void update_delete_button();
  // The question Delete asks: the scans it would delete with the page numbers the strip
  // shows for them, or counts when the list would be long.
  [[nodiscard]] QString delete_scans_question(const std::vector<int>& scans) const;
  QString store_scan_file(const QString& file, const QString& base_name);
  void refresh_cover_page();
  void cover_settings_changed();
  void refresh_scanning_page();
  void refresh_review_page();
  void refresh_review_preview();
  void page_output_changed();
  void update_page_output_combo();
  void select_review_rows(const std::vector<int>& rows);
  [[nodiscard]] std::vector<int> selected_review_rows() const;
  [[nodiscard]] std::vector<BookPageRef> review_order() const;
  void delete_selected_pages();
  void rotate_selected_pages();
  void insert_blank_page();
  void show_scan_error(const QString& text);
  void update_page_size_label();
  void update_cover_labels();
  void refresh_folder_state();
  void refresh_disk_label();
  // After an export: a new book with the remembered defaults in the same window, on the
  // setup step, with `result_text` (what the export wrote) shown there. The exported
  // book's files are not touched here.
  void start_next_book(const QString& result_text);
  void open_book_folder();
  // `mode` is the scan's own number of pages (the user's choice, never detected).
  // `known_sizes`: the spread sizes the book has shown so far (known_spread_sizes), which a
  // found outline may match to be trusted over `fallback`.
  [[nodiscard]] SpreadLayout detect_scan_layout(BookScanMode mode, const PixelBuffer& upright, double dpi,
                                                const std::optional<OrientedBox>& fallback,
                                                const std::vector<BookBoxSize>& known_sizes = {}) const;
  // The sizes of the two-page scans made so far (all but `except`) and of the open book on
  // the cover scan, in pixels at `dpi`.
  [[nodiscard]] std::vector<BookBoxSize> known_spread_sizes(int except, double dpi) const;
  // The boxes of `from` (the scan before a new one, or the scan a rescan replaces) for the
  // scan `to` (its dpi, own turn and scan area; `upright_size` is its upright image): the
  // same place on the glass, rescaled for another resolution and turned for half a turn
  // between the two. nullopt when the scans differ in scan area or size, or lie a quarter
  // turn apart, where the boxes would not lie on the pages.
  [[nodiscard]] std::optional<SpreadLayout> carried_scan_layout(const BookScanEntry& from, const BookScanEntry& to,
                                                                QSize upright_size) const;
  // A binding margin spin box in the locale's unit, wired to set_binding_margin, or to
  // set_cover_binding_margin for `cover`.
  [[nodiscard]] QDoubleSpinBox* make_binding_margin_spin(QWidget* parent, const QString& object_name,
                                                         bool cover = false);
  // Applies text typed into a margin box and not yet finished, through that box's own setter.
  void apply_typed_margin(QDoubleSpinBox* spin);
  // A Tilt box (docs/book-scan-typed-numbers.md): -90 to 90 degrees, typing applied when it
  // is finished, the arrows at once.
  [[nodiscard]] QDoubleSpinBox* make_tilt_spin(QWidget* parent, const QString& object_name);
  // Finishes a number typed into a Tilt box and left there, as Enter would: it goes to the
  // scan or cover shown, through the box's own handler. Called before anything changes or
  // uses what is shown, so the number never reaches another scan.
  void apply_typed_tilt();
  // What the scanning step's Tilt acts on now: the cover shown (front or back) or a scan.
  struct TiltTarget {
    bool cover{false};
    bool back_cover{false};
    int scan{-1};
    bool operator==(const TiltTarget&) const = default;
  };
  [[nodiscard]] TiltTarget tilt_target() const;
  // The cover step's Binding margin row (a cover scanned in one piece only), its value and
  // the strips its preview shades.
  void refresh_cover_margin();
  [[nodiscard]] QImage thumbnail_for(const BookPageRef& page);
  struct SmallScan {
    PixelBuffer pixels;  // the unturned scan at kSmallScanDpi
    double scale{1.0};   // small / full
  };
  // A small copy of a scan, kept in memory and in thumbs/ so a resumed book does not
  // decode every full scan again for its thumbnails.
  [[nodiscard]] const SmallScan* small_scan(const QString& file, double dpi);
  // A screen-sized copy of a scan (thumbs/<name>-view.jpg, the last few in memory): the
  // box editor and the review preview show it, so a click on a page never decodes the
  // full scan (docs/book-scan.md, "Scan copies").
  struct ScanView {
    PixelBuffer pixels;  // the unturned scan, longest side at most kViewLongestSide
    QSize full_size;     // the unturned full scan's size
    double scale{1.0};   // view / full
  };
  [[nodiscard]] const ScanView* scan_view(const QString& file, double dpi);
  // Writes and keeps both copies of a scan just read in full, so neither reads it again.
  void remember_scan_copies(const QString& file, double dpi, const QImage& full);
  // Reads the full scan and makes both copies; false when it cannot be read.
  bool decode_scan_copies(const QString& file, double dpi);
  void forget_scan(const QString& file);
  struct UprightView {
    QImage image;     // the view copy, turned upright
    QSize full_size;  // the full upright scan's size, which box coordinates use
  };
  [[nodiscard]] const UprightView& upright_preview(const QString& file, double dpi, int turns);
  // A page cut from a scan's small or view copy at `dpi`, page turns applied, no output.
  [[nodiscard]] PixelBuffer cut_page_from_copy(const BookPageRef& page, const BookPageSize& size, double dpi,
                                               bool view_copy);
  [[nodiscard]] QString default_project_folder() const;
  // True where a scan of `mode` pages can be scanned as the book area: two pages, a scanner
  // that takes an area, and a cover scan that gave one. One page is always the whole glass.
  [[nodiscard]] bool book_area_offered(BookScanMode mode) const;
  // The scan area of a scan that holds `mode` pages: the book area when `book_area` asks
  // for it and it is offered, else the whole glass (nullopt).
  [[nodiscard]] std::optional<QRectF> scan_area_for_pages(BookScanMode mode, bool book_area) const;

  BookProject project_;
  std::unique_ptr<ScannerSession> session_;
  bool session_open_{false};
  ScannerCapabilities capabilities_;
  // The scanner the book uses is in the current list (false while it is switched off).
  bool device_listed_{true};
  // A device change arrived during a scan: close the scanner once the scan ends.
  bool drop_after_scan_{false};
  bool scan_retried_{false};
  ScanRequest last_request_;
  Step step_{Step::Setup};
  enum class PendingScan { None, Cover, Page, Rescan, RescanCover };
  PendingScan pending_{PendingScan::None};
  int rescan_target_{-1};
  // The cover scan running is the back cover's (covers one at a time).
  bool scanning_back_cover_{false};
  // What the scanning step shows: the cover, a highlighted scan, or (neither) the newest scan.
  bool edit_cover_{false};
  // Covers one at a time: the back cover is the one shown for editing.
  bool back_cover_shown_{false};
  // The highlighted scan the editor shows; set exactly while picked_scans_ is not empty.
  std::optional<int> edit_scan_;
  // The scans the user highlighted in the page strip (ascending). The Pages choice changes
  // these; with none it sets the next scans. The newest scan is never highlighted by itself.
  std::vector<int> picked_scans_;
  // The scan a Shift+click takes its range from: the last one clicked without Shift.
  int strip_anchor_scan_{-1};
  QString last_error_;
  // The book found in the setup step's folder, if any.
  std::optional<BookProject> folder_book_;
  bool title_from_folder_book_{false};
  bool quiet_{false};
  bool grayscale_hint_shown_{false};
  QMap<QString, QImage> thumbnails_;
  std::map<QString, SmallScan> small_scans_;
  std::map<QString, ScanView> scan_views_;
  std::vector<QString> scan_view_order_;  // most recently used last
  QString preview_key_;
  UprightView preview_;
  // What the page strip shows now, so a click that only changes the selection keeps it.
  QStringList strip_signature_;
  // Rescan This Scan's settings for the earlier scan being edited.
  int rescan_dpi_{300};
  ScanColorMode rescan_mode_{ScanColorMode::Color};
  // And its scan area: the scan's own until Scan area is changed for it.
  bool rescan_book_area_{true};
  // The upright image currently in the preview and what it shows.
  QImage preview_image_;

  QStackedWidget* stack_{nullptr};
  BookScanStepBar* step_bar_{nullptr};
  // Setup.
  QLineEdit* title_edit_{nullptr};
  QLineEdit* author_edit_{nullptr};
  QLineEdit* folder_edit_{nullptr};
  QComboBox* device_combo_{nullptr};
  QCheckBox* system_dialog_check_{nullptr};
  QLabel* disk_label_{nullptr};
  QLabel* folder_status_label_{nullptr};
  QLabel* setup_result_label_{nullptr};
  QWidget* setup_instructions_{nullptr};
  QComboBox* cover_style_combo_{nullptr};
  BookPlacementPicture* placement_picture_{nullptr};
  QLabel* guide_heading_{nullptr};
  std::vector<QLabel*> guide_steps_;
  QLabel* guide_hint_{nullptr};
  QPushButton* scan_cover_button_{nullptr};
  QPushButton* skip_cover_button_{nullptr};
  QPushButton* continue_button_{nullptr};
  QPushButton* start_over_button_{nullptr};
  // Cover.
  BookScanPreview* cover_preview_{nullptr};
  QLabel* cover_hint_{nullptr};
  QFormLayout* cover_form_{nullptr};
  QComboBox* cover_side_combo_{nullptr};
  QPushButton* back_cover_button_{nullptr};
  QComboBox* up_combo_{nullptr};
  QComboBox* direction_combo_{nullptr};
  QDoubleSpinBox* cover_tilt_spin_{nullptr};
  QLabel* page_size_label_{nullptr};
  QComboBox* resolution_combo_{nullptr};
  QComboBox* color_combo_{nullptr};
  QComboBox* area_combo_{nullptr};
  QComboBox* mode_combo_{nullptr};
  QLabel* mode_notice_{nullptr};
  QCheckBox* covers_check_{nullptr};
  // Scanning.
  BookScanPreview* spread_preview_{nullptr};
  QLabel* instruction_label_{nullptr};
  QLabel* status_label_{nullptr};
  QLabel* edge_warning_{nullptr};
  QLabel* grayscale_hint_{nullptr};
  QPushButton* grayscale_switch_{nullptr};
  QProgressBar* progress_bar_{nullptr};
  QComboBox* pages_combo_{nullptr};
  QLabel* pages_note_{nullptr};
  QPushButton* select_all_button_{nullptr};
  QComboBox* use_combo_{nullptr};
  QComboBox* scan_up_combo_{nullptr};
  QPushButton* rotate_scan_button_{nullptr};
  QPushButton* turn_left_button_{nullptr};
  QPushButton* turn_right_button_{nullptr};
  QComboBox* scan_area_combo_{nullptr};
  QComboBox* scan_resolution_combo_{nullptr};
  QComboBox* scan_color_combo_{nullptr};
  QLabel* capture_note_{nullptr};
  QPushButton* back_to_next_button_{nullptr};
  QFormLayout* scan_form_{nullptr};
  QDoubleSpinBox* spread_tilt_spin_{nullptr};
  // What was shown when the user last typed into the scanning step's Tilt. A refresh hands
  // typed text over only while that is still shown, and drops it otherwise.
  std::optional<TiltTarget> typed_tilt_target_;
  QDoubleSpinBox* binding_margin_spin_{nullptr};
  // The cover's own margin: in the cover step, and in the scanning step with the cover shown.
  QDoubleSpinBox* cover_margin_spin_{nullptr};
  QDoubleSpinBox* scan_cover_margin_spin_{nullptr};
  QCheckBox* detect_check_{nullptr};
  QCheckBox* scanner_button_check_{nullptr};
  QLabel* scanner_button_hint_{nullptr};
  bool scanner_button_listening_{false};
  // Running since the last press that was accepted or the last scan that finished: a
  // press sooner than kScannerButtonQuietMs after either is a double and is dropped.
  QElapsedTimer scanner_button_quiet_;
  // What refresh_scanning_page wrote, and whether it is the plain "press Scan" instruction.
  QString instruction_text_;
  bool instruction_names_scan_{false};
  QListWidget* strip_{nullptr};
  QCheckBox* beep_check_{nullptr};
  QPushButton* scan_button_{nullptr};
  QPushButton* rescan_button_{nullptr};
  QPushButton* delete_scan_button_{nullptr};
  QPushButton* cancel_scan_button_{nullptr};
  // "Cancelling Scan": shown from the Cancel Scan click until the scanner reports back.
  QPointer<QProgressDialog> cancel_notice_;
  bool cancel_requested_{false};
  QPushButton* finished_button_{nullptr};
  // Review.
  QListWidget* pages_list_{nullptr};
  QPushButton* edit_page_button_{nullptr};
  QLabel* review_preview_{nullptr};
  QComboBox* size_combo_{nullptr};
  QDoubleSpinBox* custom_width_{nullptr};
  QDoubleSpinBox* custom_height_{nullptr};
  QFormLayout* review_form_{nullptr};
  QDoubleSpinBox* review_margin_spin_{nullptr};
  QComboBox* output_combo_{nullptr};
  QComboBox* page_output_combo_{nullptr};
  QSlider* threshold_slider_{nullptr};
  QComboBox* output_dpi_combo_{nullptr};
  QComboBox* quality_combo_{nullptr};
  QCheckBox* searchable_check_{nullptr};
  OcrEnginePicker* ocr_picker_{nullptr};
  QLabel* review_summary_{nullptr};
  QLabel* review_cut_note_{nullptr};
  bool refreshing_{false};
};

// Runs the wizard as a non-modal window.
void run_book_scan_dialog(QWidget* parent);

}  // namespace patchy::ui
