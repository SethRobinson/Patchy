#include "formats/pdf_photoshop_layers.hpp"

#include "formats/format_file_io.hpp"
#include "formats/pdf_file.hpp"
#include "psd/psd_document_data.hpp"
#include "support/translate_noop.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace patchy::pdf {
namespace {

constexpr std::uint16_t kResourceResolutionInfo = 1005;
constexpr std::uint16_t kResourceIccProfile = 1039;
// PSD color modes.
constexpr std::uint16_t kModeGrayscale = 1;
constexpr std::uint16_t kModeRgb = 3;
constexpr std::uint16_t kModeCmyk = 4;
constexpr std::uint16_t kModeLab = 9;

constexpr std::string_view kPrivateDataName{"/AdobePhotoshop"};
// The head of the layer data the probe decodes: a block header and the layer count.
constexpr std::size_t kProbeBytes = 64;
// The Flate decoder's usual cap on one stream; only a larger stated size raises it.
constexpr std::size_t kUsualStreamCap = 512U * 1024U * 1024U;
constexpr std::int64_t kMaxSpotChannels = 56;  // Photoshop's channel limit

// The PDF's wording for what psd_document_data reports.
constexpr psd::DocumentDataMessages kPdfMessages{
    PATCHY_TRANSLATE_NOOP("QObject", "The PDF's Photoshop layer data mixes byte orders"),
    PATCHY_TRANSLATE_NOOP("QObject", "The PDF's Photoshop layer data is cut short"),
    PATCHY_TRANSLATE_NOOP("QObject", "The PDF's Photoshop layer data holds no layers"),
    PATCHY_TRANSLATE_NOOP("QObject", "The PDF's Photoshop layer data is too large"),
    // Photoshop writes a PDF's blocks big-endian; little-endian ones would convert as a TIFF's do.
    nullptr,
    PATCHY_TRANSLATE_NOOP("QObject",
                          "This PDF's saved channels are stored in a form Patchy cannot read, so they were left "
                          "out. The layers are complete.")};

bool contains_private_data_name(std::span<const std::uint8_t> bytes) noexcept {
  const auto* begin = bytes.data();
  const auto* end = begin + bytes.size();
  return std::search(begin, end, kPrivateDataName.begin(), kPrivateDataName.end(),
                     [](std::uint8_t byte, char letter) { return byte == static_cast<std::uint8_t>(letter); }) != end;
}

// The private dictionary and the dictionary that owns it, or null objects.
struct PrivateData {
  const Object* piece{nullptr};    // /PieceInfo /AdobePhotoshop
  const Object* fields{nullptr};   // its /Private
};

PrivateData private_data(const File& file) {
  PrivateData result;
  if (file.pages().size() != 1U) {
    return result;
  }
  const auto& piece = file.get(file.get(file.pages().front().dict, "PieceInfo"), "AdobePhotoshop");
  const auto& fields = file.get(piece, "Private");
  if (piece.dictionary() == nullptr || fields.dictionary() == nullptr) {
    return result;
  }
  result.piece = &piece;
  result.fields = &fields;
  return result;
}

struct CompositeShape {
  std::uint32_t width{0};
  std::uint32_t height{0};
  std::uint16_t depth{0};
  std::uint16_t color_mode{0};
  std::uint16_t color_channels{0};
  const Object* icc_stream{nullptr};
};

// Size, depth and color mode of the document, from the flattened picture's dictionary. Its
// pixels are never decoded.
CompositeShape composite_shape(const File& file, const Object& composite) {
  CompositeShape shape;
  const auto width = file.get(composite, "Width").integer(0);
  const auto height = file.get(composite, "Height").integer(0);
  const auto bits = file.get(composite, "BitsPerComponent").integer(0);
  if (composite.stream() == nullptr || width <= 0 || height <= 0 || width > 300000 || height > 300000) {
    throw std::runtime_error(
        PATCHY_TRANSLATE_NOOP("QObject", "The PDF's Photoshop data does not say how large the document is"));
  }
  if (bits != 8 && bits != 16) {
    throw std::runtime_error(
        PATCHY_TRANSLATE_NOOP("QObject", "Patchy reads a PDF's Photoshop layers only at 8 or 16 bits"));
  }
  shape.width = static_cast<std::uint32_t>(width);
  shape.height = static_cast<std::uint32_t>(height);
  shape.depth = static_cast<std::uint16_t>(bits);

  const auto unsupported = [] {
    return std::runtime_error(PATCHY_TRANSLATE_NOOP(
        "QObject", "Patchy reads a PDF's Photoshop layers only in RGB, CMYK, grayscale and Lab documents"));
  };
  const auto set_mode = [&shape](std::uint16_t mode, std::uint16_t channels) {
    shape.color_mode = mode;
    shape.color_channels = channels;
  };
  const auto from_name = [&](std::string_view name) {
    if (name == "DeviceGray" || name == "CalGray") {
      set_mode(kModeGrayscale, 1);
    } else if (name == "DeviceRGB" || name == "CalRGB") {
      set_mode(kModeRgb, 3);
    } else if (name == "DeviceCMYK") {
      set_mode(kModeCmyk, 4);
    } else if (name == "Lab") {
      set_mode(kModeLab, 3);
    } else {
      throw unsupported();
    }
  };
  const auto& space = file.get(composite, "ColorSpace");
  if (space.is_name()) {
    from_name(space.name());
  } else if (const auto* array = space.array(); array != nullptr && !array->empty()) {
    const auto family = file.resolve(array->front()).name();
    if (family == "ICCBased" && array->size() >= 2U) {
      const auto& profile = file.resolve((*array)[1]);
      switch (file.get(profile, "N").integer(0)) {
        case 1: set_mode(kModeGrayscale, 1); break;
        case 3: set_mode(kModeRgb, 3); break;
        case 4: set_mode(kModeCmyk, 4); break;
        default: throw unsupported();
      }
      if (profile.stream() != nullptr) {
        shape.icc_stream = &profile;
      }
    } else {
      from_name(family);
    }
  } else {
    throw unsupported();
  }
  return shape;
}

// The resource blocks up to the last one that reads whole, with whether `id` is among them.
// Photoshop's stream is exact; a damaged tail is cut rather than handed to the PSD reader.
struct Resources {
  std::vector<std::uint8_t> bytes;
  bool has_resolution{false};
  bool has_icc_profile{false};
};

Resources checked_resources(std::vector<std::uint8_t> decoded) {
  Resources result;
  std::size_t position = 0;
  while (decoded.size() - position >= 12U) {
    if (std::memcmp(decoded.data() + position, "8BIM", 4U) != 0) {
      break;
    }
    const auto id = static_cast<std::uint16_t>((decoded[position + 4U] << 8U) | decoded[position + 5U]);
    const std::size_t name_field = (static_cast<std::size_t>(decoded[position + 6U]) + 2U) & ~std::size_t{1};
    if (decoded.size() - position < 6U + name_field + 4U) {
      break;
    }
    const auto size_at = position + 6U + name_field;
    const auto size = (static_cast<std::size_t>(decoded[size_at]) << 24U) |
                      (static_cast<std::size_t>(decoded[size_at + 1U]) << 16U) |
                      (static_cast<std::size_t>(decoded[size_at + 2U]) << 8U) |
                      static_cast<std::size_t>(decoded[size_at + 3U]);
    const auto padded = size + (size % 2U);
    if (size > decoded.size() - (size_at + 4U)) {
      break;
    }
    result.has_resolution = result.has_resolution || id == kResourceResolutionInfo;
    result.has_icc_profile = result.has_icc_profile || id == kResourceIccProfile;
    position = std::min(decoded.size(), size_at + 4U + padded);
  }
  decoded.resize(position);
  if ((decoded.size() % 2U) != 0U) {
    decoded.push_back(0);
  }
  result.bytes = std::move(decoded);
  return result;
}

// Resource 1005 (pixels per inch as 16.16 fixed point), for data that lacks it: the page is
// the document at its print size.
std::vector<std::uint8_t> resolution_resource(double horizontal_ppi, double vertical_ppi) {
  std::vector<std::uint8_t> bytes;
  const auto put_u16 = [&bytes](std::uint16_t value) {
    bytes.push_back(static_cast<std::uint8_t>(value >> 8U));
    bytes.push_back(static_cast<std::uint8_t>(value & 0xFFU));
  };
  const auto put_fixed = [&](double ppi) {
    const auto fixed = static_cast<std::uint32_t>(std::clamp(ppi, 1.0, 30000.0) * 65536.0 + 0.5);
    put_u16(static_cast<std::uint16_t>(fixed >> 16U));
    put_u16(static_cast<std::uint16_t>(fixed & 0xFFFFU));
  };
  put_fixed(horizontal_ppi);
  put_u16(1);
  put_u16(1);
  put_fixed(vertical_ppi);
  put_u16(1);
  put_u16(1);
  return bytes;
}

// An ICC profile's own size field says how long it is: Photoshop leaves some of its Flate
// streams without an end marker, so the decoder's "ended early" is not the test.
std::optional<std::vector<std::uint8_t>> checked_icc_profile(std::vector<std::uint8_t> decoded) {
  if (decoded.size() < 128U) {
    return std::nullopt;
  }
  const auto declared = (static_cast<std::size_t>(decoded[0]) << 24U) | (static_cast<std::size_t>(decoded[1]) << 16U) |
                        (static_cast<std::size_t>(decoded[2]) << 8U) | static_cast<std::size_t>(decoded[3]);
  if (declared < 128U || declared > decoded.size() || std::memcmp(decoded.data() + 36U, "acsp", 4U) != 0) {
    return std::nullopt;
  }
  decoded.resize(declared);
  return decoded;
}

std::optional<File> open_unlocked(std::span<const std::uint8_t> bytes) {
  auto file = File::open(std::vector<std::uint8_t>(bytes.begin(), bytes.end()), nullptr);
  if (!file.has_value() || !file->decryption_ok()) {
    return std::nullopt;
  }
  return file;
}

}  // namespace

std::optional<std::int64_t> parse_pdf_date(std::string_view text) noexcept {
  if (text.starts_with("D:")) {
    text.remove_prefix(2);
  }
  const auto next_is_digit = [&text] { return !text.empty() && text.front() >= '0' && text.front() <= '9'; };
  // The next `count` characters as a number; nullopt unless they are all digits.
  const auto digits = [&text](std::size_t count) -> std::optional<int> {
    if (text.size() < count) {
      return std::nullopt;
    }
    int value = 0;
    for (std::size_t index = 0; index < count; ++index) {
      if (text[index] < '0' || text[index] > '9') {
        return std::nullopt;
      }
      value = value * 10 + (text[index] - '0');
    }
    text.remove_prefix(count);
    return value;
  };
  const auto year = digits(4);
  if (!year.has_value()) {
    return std::nullopt;
  }
  // Month, day, hour, minute and second are two digits each; one may be missing with all
  // that follow it, and then takes its lowest value.
  int month = 1;
  int day = 1;
  int hour = 0;
  int minute = 0;
  int second = 0;
  for (int* field : {&month, &day, &hour, &minute, &second}) {
    if (!next_is_digit()) {
      break;
    }
    const auto value = digits(2);
    if (!value.has_value()) {
      return std::nullopt;
    }
    *field = *value;
  }
  if (*year < 1 || month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 || minute > 59 || second > 59) {
    return std::nullopt;
  }
  // The offset of local time from UTC: Z, or a sign with hours and optional minutes (HH'mm').
  std::int64_t offset_seconds = 0;
  if (!text.empty()) {
    const char sign = text.front();
    text.remove_prefix(1);
    if (sign == '+' || sign == '-') {
      const auto offset_hours = digits(2);
      if (!offset_hours.has_value() || *offset_hours > 23) {
        return std::nullopt;
      }
      int offset_minutes = 0;
      if (!text.empty() && text.front() == '\'') {
        text.remove_prefix(1);
      }
      if (next_is_digit()) {
        const auto value = digits(2);
        if (!value.has_value() || *value > 59) {
          return std::nullopt;
        }
        offset_minutes = *value;
      }
      offset_seconds = (std::int64_t{*offset_hours} * 3600 + std::int64_t{offset_minutes} * 60) * (sign == '+' ? 1 : -1);
    } else if (sign != 'Z') {
      return std::nullopt;
    }
  }
  // Days from 1970-01-01 in the proleptic Gregorian calendar (integer arithmetic only).
  const std::int64_t shifted_year = std::int64_t{*year} - (month <= 2 ? 1 : 0);
  const std::int64_t era = shifted_year / 400;
  const std::int64_t year_of_era = shifted_year - era * 400;
  const std::int64_t day_of_year = (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + day - 1;
  const std::int64_t day_of_era = year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
  const std::int64_t days = era * 146097 + day_of_era - 719468;
  return days * 86400 + std::int64_t{hour} * 3600 + std::int64_t{minute} * 60 + second - offset_seconds;
}

bool page_changed_after_photoshop_save(std::string_view page_date, std::string_view data_date) noexcept {
  const auto page = parse_pdf_date(page_date);
  const auto data = parse_pdf_date(data_date);
  if (!page.has_value() || !data.has_value()) {
    return page_date != data_date;
  }
  return *page - *data > kPhotoshopSaveDateSlackSeconds;
}

bool has_photoshop_layers(std::span<const std::uint8_t> bytes) noexcept {
  try {
    if (!contains_private_data_name(bytes)) {
      return false;
    }
    const auto file = open_unlocked(bytes);
    if (!file.has_value()) {
      return false;
    }
    const auto data = private_data(*file);
    if (data.fields == nullptr || file->get(*data.fields, "CompositeImage").stream() == nullptr) {
      return false;
    }
    const auto& layer_stream = file->get(*data.fields, "StandardImageFileData");
    if (layer_stream.stream() == nullptr) {
      return false;
    }
    InflateLimits limits;
    limits.stop_after = kProbeBytes;
    const auto head = file->stream_data(layer_stream, limits).data;
    // 'Layr', 'Lr16' or 'Lr32' is the first block when the document has layers; a flat
    // document saved with the option on has none.
    if (head.size() < 14U || std::memcmp(head.data(), "8BIM", 4U) != 0) {
      return false;
    }
    const std::string_view key(reinterpret_cast<const char*>(head.data() + 4U), 4U);
    return psd::is_layer_block_key(key) && (head[12] != 0U || head[13] != 0U);
  } catch (const std::exception&) {
    return false;
  }
}

std::vector<std::uint8_t> photoshop_document_from_pdf(std::span<const std::uint8_t> bytes,
                                                      std::vector<std::string>* notices) {
  const auto file = open_unlocked(bytes);
  if (!file.has_value()) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "Not a PDF file Patchy reads Photoshop layers from"));
  }
  const auto data = private_data(*file);
  if (data.fields == nullptr) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "The PDF has no Photoshop layer data"));
  }
  const auto shape_source = composite_shape(*file, file->get(*data.fields, "CompositeImage"));

  // The layer data. Its decoded size is stated beside it, so a large document may pass the
  // decoder's usual cap, and a stream with no end marker still counts as whole.
  const auto& layer_stream = file->get(*data.fields, "StandardImageFileData");
  if (layer_stream.stream() == nullptr) {
    throw std::runtime_error(PATCHY_TRANSLATE_NOOP("QObject", "The PDF has no Photoshop layer data"));
  }
  const auto declared_length = file->get(*data.fields, "StandardImageFileLength").integer(0);
  InflateLimits limits;
  if (declared_length > static_cast<std::int64_t>(kUsualStreamCap) &&
      static_cast<std::uint64_t>(declared_length) <= 0xFFFFFFFFULL) {
    limits.maximum_bytes = static_cast<std::size_t>(declared_length);
  }
  const auto layer_bytes = file->stream_data(layer_stream, limits).data;
  if (declared_length > 0 && layer_bytes.size() < static_cast<std::size_t>(declared_length)) {
    throw std::runtime_error(kPdfMessages.cut_short);
  }
  const auto layer_data = psd::parse_document_data(layer_bytes, /*large_document=*/false, kPdfMessages);

  // Image resources, plus what the PDF keeps in its own objects: the color profile is the
  // flattened picture's, and the resolution is the page's size when the data has none.
  auto resources = checked_resources(file->stream_data(file->get(*data.fields, "ImageResources")).data);
  if (!resources.has_icc_profile && shape_source.icc_stream != nullptr) {
    if (auto profile = checked_icc_profile(file->stream_data(*shape_source.icc_stream).data); profile.has_value()) {
      psd::append_image_resource(resources.bytes, kResourceIccProfile, *profile);
    }
  }
  if (!resources.has_resolution) {
    const auto& page = file->pages().front();
    const double page_width = page.media_box[2] - page.media_box[0];
    const double page_height = page.media_box[3] - page.media_box[1];
    if (page_width > 0.0 && page_height > 0.0) {
      psd::append_image_resource(resources.bytes, kResourceResolutionInfo,
                                 resolution_resource(shape_source.width * 72.0 / page_width,
                                                     shape_source.height * 72.0 / page_height));
    }
  }

  // The page and the private data each carry the date of the save. Another program that
  // changes the page is meant to move the page's date on, which leaves it clearly later.
  if (notices != nullptr) {
    const auto& page_date = file->get(file->pages().front().dict, "LastModified");
    const auto& data_date = file->get(*data.piece, "LastModified");
    if (page_date.is_string() && data_date.is_string() &&
        page_changed_after_photoshop_save(page_date.string(), data_date.string())) {
      notices->push_back(PATCHY_TRANSLATE_NOOP(
          "QObject",
          "This PDF was changed after Photoshop saved it. Patchy opened the layers from Photoshop's last save, "
          "which may differ from what the PDF shows now."));
    }
  }

  psd::DocumentDataShape shape;
  shape.width = shape_source.width;
  shape.height = shape_source.height;
  shape.depth = shape_source.depth;
  shape.color_mode = shape_source.color_mode;
  shape.color_channels = shape_source.color_channels;
  shape.convert_saved_channels = true;
  // Spot channels keep their pixels in /SpotChannels: /N and one single-component image per
  // channel (/Im1, /Im2 ...) at the document's size and depth. One that is missing or not
  // plain samples (a JPEG) stays an empty plane, which leaves the saved channels out.
  const auto& spots = file->get(*data.fields, "SpotChannels");
  const auto& spot_images = file->get(spots, "XObject");
  const auto spot_count = std::clamp<std::int64_t>(file->get(spots, "N").integer(0), 0, kMaxSpotChannels);
  const auto plane_bytes = static_cast<std::size_t>(shape.width) * shape.height * (shape.depth / 8U);
  for (std::int64_t index = 1; index <= spot_count; ++index) {
    const auto& image = file->get(spot_images, "Im" + std::to_string(index));
    std::vector<std::uint8_t> plane;
    if (image.stream() != nullptr && file->get(image, "Width").integer(0) == static_cast<std::int64_t>(shape.width) &&
        file->get(image, "Height").integer(0) == static_cast<std::int64_t>(shape.height) &&
        file->get(image, "BitsPerComponent").integer(0) == static_cast<std::int64_t>(shape.depth)) {
      auto decoded = file->stream_data(image);
      if (decoded.image_codec == FilterKind::None && decoded.data.size() >= plane_bytes) {
        decoded.data.resize(plane_bytes);
        plane = std::move(decoded.data);
      }
    }
    shape.spot_planes.push_back(std::move(plane));
  }
  return psd::photoshop_document_from_document_data(layer_data, shape, std::move(resources.bytes), kPdfMessages,
                                                    notices);
}

Document read_photoshop_layers(std::span<const std::uint8_t> bytes, psd::ReadOptions options) {
  const auto psd_stream = photoshop_document_from_pdf(bytes, options.notices);
  options.prefer_flat_composite = false;
  options.retain_flat_composite = false;
  auto document = psd::DocumentIo::read(psd_stream, options);
  if (document.layers().empty()) {
    throw std::runtime_error(kPdfMessages.no_layers);
  }
  document.metadata().values["pdf.layers"] = "photoshop";
  return document;
}

Document read_photoshop_layers_file(const std::filesystem::path& path, psd::ReadOptions options) {
  const auto bytes = formats::read_file_bytes(path, "PDF");
  return read_photoshop_layers(bytes, std::move(options));
}

}  // namespace patchy::pdf
