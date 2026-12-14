#include "formats/pdf_finish.hpp"

#include "formats/miniz/miniz.h"
#include "formats/pdf_crypt.hpp"
#include "formats/pdf_file.hpp"
#include "formats/pdf_syntax.hpp"
#include "support/translate_noop.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <optional>
#include <random>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace patchy::pdf {
namespace {

constexpr const char* kCannotRewrite =
    PATCHY_TRANSLATE_NOOP("QObject", "The PDF could not be finished: Patchy could not read back what it wrote.");

std::vector<std::uint8_t> deflate(std::span<const std::uint8_t> data) {
  mz_ulong bound = mz_compressBound(static_cast<mz_ulong>(data.size()));
  std::vector<std::uint8_t> result(bound);
  if (mz_compress2(result.data(), &bound, data.data(), static_cast<mz_ulong>(data.size()), MZ_DEFAULT_LEVEL) !=
      MZ_OK) {
    throw std::runtime_error(kCannotRewrite);
  }
  result.resize(bound);
  return result;
}

Object name(std::string_view value) { return Object(Object::Name{std::string(value)}); }
Object text(std::string value) { return Object(Object::String{std::move(value)}); }
Object integer(std::int64_t value) { return Object(value); }
Object reference(std::uint32_t number) { return Object(Reference{number, 0}); }

// One object of the new file, its body already written as PDF syntax (a stream's
// dictionary and data together).
struct NewObject {
  std::uint32_t number{0};
  std::vector<std::uint8_t> body;
};

class Output {
public:
  explicit Output(const Aes256Security* security) : security_(security) {}

  void add_dictionary(std::uint32_t number, Dictionary dictionary, bool encrypt_strings = true) {
    Object object(std::move(dictionary));
    add_object(number, object, encrypt_strings);
  }

  void add_object(std::uint32_t number, Object object, bool encrypt_strings = true) {
    if (security_ != nullptr && encrypt_strings) {
      object.transform_strings([this](std::string& value) { value = encrypt_text(value); });
    }
    std::string body;
    serialize_object(object, body);
    objects_.push_back({number, std::vector<std::uint8_t>(body.begin(), body.end())});
  }

  // `data` is the stream's stored (filtered) bytes; /Length is set from what is written.
  void add_stream(std::uint32_t number, Dictionary dictionary, std::span<const std::uint8_t> data) {
    std::vector<std::uint8_t> stored(data.begin(), data.end());
    if (security_ != nullptr) {
      stored = encrypt(stored);
      Object dictionary_object(std::move(dictionary));
      dictionary_object.transform_strings([this](std::string& value) { value = encrypt_text(value); });
      dictionary = *dictionary_object.dictionary();
    }
    dictionary["Length"] = integer(static_cast<std::int64_t>(stored.size()));
    std::string head;
    serialize_object(Object(std::move(dictionary)), head);
    head += "\nstream\n";
    NewObject object{number, std::vector<std::uint8_t>(head.begin(), head.end())};
    object.body.insert(object.body.end(), stored.begin(), stored.end());
    constexpr std::string_view kTail = "\nendstream";
    object.body.insert(object.body.end(), kTail.begin(), kTail.end());
    objects_.push_back(std::move(object));
  }

  void set_random(std::vector<std::uint8_t> random) { random_ = std::move(random); }

  [[nodiscard]] std::vector<std::uint8_t> finish(const std::string& version, const Dictionary& trailer) {
    std::sort(objects_.begin(), objects_.end(),
              [](const NewObject& left, const NewObject& right) { return left.number < right.number; });
    std::vector<std::uint8_t> out;
    const auto append = [&out](std::string_view piece) { out.insert(out.end(), piece.begin(), piece.end()); };
    append("%PDF-" + version + "\n%\xE2\xE3\xCF\xD3\n");
    const std::uint32_t size = objects_.empty() ? 1U : objects_.back().number + 1U;
    std::vector<std::optional<std::uint64_t>> offsets(size);
    for (const auto& object : objects_) {
      offsets[object.number] = out.size();
      append(std::to_string(object.number) + " 0 obj\n");
      out.insert(out.end(), object.body.begin(), object.body.end());
      append("\nendobj\n");
    }
    const std::uint64_t xref_offset = out.size();
    append("xref\n0 " + std::to_string(size) + "\n");
    for (std::uint32_t number = 0; number < size; ++number) {
      char entry[32];
      if (offsets[number].has_value()) {
        if (*offsets[number] > 9'999'999'999ULL) {
          throw std::runtime_error(
              PATCHY_TRANSLATE_NOOP("QObject", "The PDF would pass the size its cross-reference table can address."));
        }
        std::snprintf(entry, sizeof(entry), "%010llu 00000 n \n", static_cast<unsigned long long>(*offsets[number]));
      } else {
        std::snprintf(entry, sizeof(entry), "%010u 65535 f \n", 0U);
      }
      append(entry);
    }
    Dictionary final_trailer = trailer;
    final_trailer["Size"] = integer(size);
    append("trailer\n" + serialized_dictionary(final_trailer) + "\nstartxref\n" + std::to_string(xref_offset) +
           "\n%%EOF\n");
    return out;
  }

private:
  [[nodiscard]] std::vector<std::uint8_t> next_iv() {
    std::vector<std::uint8_t> iv;
    if (random_.size() >= 16U) {
      // Tests: a fixed IV source, advanced so no two objects share one.
      iv.assign(random_.begin(), random_.begin() + 16);
      iv[15] = static_cast<std::uint8_t>(iv[15] + counter_);
      iv[14] = static_cast<std::uint8_t>(iv[14] + (counter_ >> 8U));
      ++counter_;
      return iv;
    }
    return secure_random_bytes(16);
  }
  [[nodiscard]] std::vector<std::uint8_t> encrypt(std::span<const std::uint8_t> data) {
    auto encrypted = aes_cbc_encrypt(security_->file_key, next_iv(), data);
    if (encrypted.empty()) {
      throw std::runtime_error(kCannotRewrite);
    }
    return encrypted;
  }
  [[nodiscard]] std::string encrypt_text(const std::string& value) {
    const auto encrypted =
        encrypt(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(value.data()), value.size()));
    return std::string(encrypted.begin(), encrypted.end());
  }

  const Aes256Security* security_{nullptr};
  std::vector<NewObject> objects_;
  std::vector<std::uint8_t> random_;
  std::uint32_t counter_{0};
};

// The page object of a one-page file: the catalog's /Pages followed down its first kids.
std::optional<Reference> only_page_reference(const File& file) {
  Object node = file.catalog().get("Pages");
  for (int depth = 0; depth < 32; ++depth) {
    const auto at = node.reference();
    const Object& resolved = file.resolve(node);
    if (resolved.dictionary() == nullptr) {
      return std::nullopt;
    }
    if (file.get(resolved, "Type").name() == "Page") {
      return at;
    }
    const auto* kids = file.get(resolved, "Kids").array();
    if (kids == nullptr || kids->size() != 1U) {
      return std::nullopt;
    }
    node = kids->front();
  }
  return std::nullopt;
}

// Interleaved samples of the planes (8 or 16-bit big-endian, as the planes hold them).
std::vector<std::uint8_t> interleave(const std::vector<std::vector<std::uint8_t>>& planes, std::size_t pixels,
                                     std::size_t sample_bytes) {
  std::vector<std::uint8_t> samples(pixels * planes.size() * sample_bytes);
  auto* out = samples.data();
  for (std::size_t pixel = 0; pixel < pixels; ++pixel) {
    for (const auto& plane : planes) {
      for (std::size_t byte = 0; byte < sample_bytes; ++byte) {
        *out++ = plane[pixel * sample_bytes + byte];
      }
    }
  }
  return samples;
}

// Adds the layered document's objects from `next` on and returns the page's /PieceInfo.
Dictionary add_photoshop_layers(Output& output, const psd::PhotoshopPdfLayers& layers, const std::string& date,
                                std::uint32_t& next) {
  const auto sample_bytes = static_cast<std::size_t>(layers.depth / 8U);
  const auto pixels = static_cast<std::size_t>(layers.width) * layers.height;
  if (layers.composite_planes.size() != 3U || (sample_bytes != 1U && sample_bytes != 2U) ||
      std::any_of(layers.composite_planes.begin(), layers.composite_planes.end(),
                  [&](const auto& plane) { return plane.size() < pixels * sample_bytes; })) {
    throw std::runtime_error(kCannotRewrite);
  }
  const auto image_dictionary = [&](int components) {
    Dictionary image;
    image["Type"] = name("XObject");
    image["Subtype"] = name("Image");
    image["Width"] = integer(layers.width);
    image["Height"] = integer(layers.height);
    image["BitsPerComponent"] = integer(layers.depth);
    image["Filter"] = name("FlateDecode");
    image["ColorSpace"] = name(components == 1 ? "DeviceGray" : "DeviceRGB");
    return image;
  };

  Dictionary composite = image_dictionary(3);
  if (!layers.icc_profile.empty()) {
    const std::uint32_t profile = next++;
    Dictionary profile_dictionary;
    profile_dictionary["N"] = integer(3);
    profile_dictionary["Filter"] = name("FlateDecode");
    output.add_stream(profile, std::move(profile_dictionary), deflate(layers.icc_profile));
    composite["ColorSpace"] = Object(Array{name("ICCBased"), reference(profile)});
  }
  if (!layers.composite_alpha.empty()) {
    if (layers.composite_alpha.size() < pixels * sample_bytes) {
      throw std::runtime_error(kCannotRewrite);
    }
    const std::uint32_t mask = next++;
    output.add_stream(mask, image_dictionary(1),
                      deflate(std::span<const std::uint8_t>(layers.composite_alpha).first(pixels * sample_bytes)));
    composite["SMask"] = reference(mask);
  }
  const std::uint32_t composite_object = next++;
  output.add_stream(composite_object, std::move(composite),
                    deflate(interleave(layers.composite_planes, pixels, sample_bytes)));

  const std::uint32_t resources_object = next++;
  Dictionary flate;
  flate["Filter"] = name("FlateDecode");
  output.add_stream(resources_object, flate, deflate(layers.image_resources));
  const std::uint32_t layer_object = next++;
  output.add_stream(layer_object, flate, deflate(layers.layer_data));

  Dictionary fields;
  fields["CompositeImage"] = reference(composite_object);
  fields["ImageResources"] = reference(resources_object);
  fields["StandardImageFileData"] = reference(layer_object);
  fields["StandardImageFileLength"] = integer(static_cast<std::int64_t>(layers.layer_data.size()));
  fields["RoundTrip"] = Object(true);
  fields["SaveTransparency"] = Object(!layers.composite_alpha.empty());
  const std::uint32_t private_object = next++;
  output.add_dictionary(private_object, std::move(fields));

  Dictionary photoshop;
  photoshop["LastModified"] = text(date);
  photoshop["Private"] = reference(private_object);
  Dictionary piece;
  piece["AdobePhotoshop"] = Object(std::move(photoshop));
  return piece;
}

// Days since 1970-01-01 to a civil date (proleptic Gregorian, integer arithmetic only).
void civil_from_days(std::int64_t days, int& year, int& month, int& day) {
  days += 719468;
  const std::int64_t era = (days >= 0 ? days : days - 146096) / 146097;
  const auto day_of_era = static_cast<std::uint32_t>(days - era * 146097);
  const std::uint32_t year_of_era = (day_of_era - day_of_era / 1460 + day_of_era / 36524 - day_of_era / 146096) / 365;
  const std::uint32_t day_of_year = day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
  const std::uint32_t shifted_month = (5 * day_of_year + 2) / 153;
  day = static_cast<int>(day_of_year - (153 * shifted_month + 2) / 5 + 1);
  month = static_cast<int>(shifted_month < 10 ? shifted_month + 3 : shifted_month - 9);
  year = static_cast<int>(static_cast<std::int64_t>(year_of_era) + era * 400 + (month <= 2 ? 1 : 0));
}

}  // namespace

bool finish_needed(const FinishOptions& options) noexcept {
  return options.photoshop_layers != nullptr || !options.open_password.empty();
}

std::string pdf_date_now() {
  const auto seconds =
      std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
  const std::int64_t days = (seconds >= 0 ? seconds : seconds - 86399) / 86400;
  const std::int64_t rest = seconds - days * 86400;
  int year = 1970;
  int month = 1;
  int day = 1;
  civil_from_days(days, year, month, day);
  // Room for six full-range ints: GCC's -Wformat-truncation cannot see the fields' real ranges.
  char buffer[64];
  std::snprintf(buffer, sizeof(buffer), "D:%04d%02d%02d%02d%02d%02dZ", year, month, day, static_cast<int>(rest / 3600),
                static_cast<int>((rest / 60) % 60), static_cast<int>(rest % 60));
  return buffer;
}

std::vector<std::uint8_t> secure_random_bytes(std::size_t count) {
  std::random_device device;
  std::vector<std::uint8_t> bytes;
  bytes.reserve(count + 4U);
  while (bytes.size() < count) {
    const auto value = static_cast<std::uint32_t>(device());
    for (int shift = 0; shift < 32 && bytes.size() < count; shift += 8) {
      bytes.push_back(static_cast<std::uint8_t>((value >> shift) & 0xFFU));
    }
  }
  return bytes;
}

std::vector<std::uint8_t> finish_pdf(std::span<const std::uint8_t> bytes, const FinishOptions& options) {
  auto file = File::open(std::vector<std::uint8_t>(bytes.begin(), bytes.end()), nullptr);
  if (!file.has_value() || file->is_encrypted() || file->catalog().dictionary() == nullptr) {
    throw std::runtime_error(kCannotRewrite);
  }
  const auto* old_trailer = file->trailer().dictionary();
  const auto root = file->trailer().get("Root").reference();
  if (old_trailer == nullptr || !root.has_value()) {
    throw std::runtime_error(kCannotRewrite);
  }

  std::optional<Aes256Security> security;
  std::vector<std::uint8_t> file_id;
  if (!options.open_password.empty()) {
    const bool fixed = options.random_bytes.size() >= kAes256SecurityRandomBytes + 16U;
    const auto random = fixed ? std::vector<std::uint8_t>(options.random_bytes.begin(),
                                                          options.random_bytes.begin() + kAes256SecurityRandomBytes)
                              : secure_random_bytes(kAes256SecurityRandomBytes);
    file_id = fixed ? std::vector<std::uint8_t>(options.random_bytes.begin() + kAes256SecurityRandomBytes,
                                                options.random_bytes.begin() + kAes256SecurityRandomBytes + 16)
                    : secure_random_bytes(16);
    // No permissions password: the owner password is the open password, every permission is
    // granted, and anyone who can open the file may do anything with it.
    security = make_aes256_security(options.open_password, options.open_password, random);
    if (!security.has_value()) {
      throw std::runtime_error(kCannotRewrite);
    }
  }
  Output output(security.has_value() ? &*security : nullptr);
  if (security.has_value() && options.random_bytes.size() >= kAes256SecurityRandomBytes + 16U) {
    output.set_random(file_id);
  }

  std::optional<Reference> page;
  if (options.photoshop_layers != nullptr) {
    if (file->pages().size() != 1U) {
      throw std::runtime_error(PATCHY_TRANSLATE_NOOP(
          "QObject", "Layers for reopening are kept only in a PDF of one page."));
    }
    page = only_page_reference(*file);
    if (!page.has_value()) {
      throw std::runtime_error(kCannotRewrite);
    }
  }

  const auto numbers = file->object_numbers();
  std::uint32_t next = numbers.empty() ? 1U : numbers.back() + 1U;
  const std::string date = options.modified_date.empty() ? pdf_date_now() : options.modified_date;
  for (const auto number : numbers) {
    if (number == 0U) {
      continue;
    }
    const Object& object = file->object(Reference{number, 0});
    if (object.is_null()) {
      continue;
    }
    if (const auto* stream = object.stream(); stream != nullptr) {
      const auto type = file->get(object, "Type").name();
      if (type == "XRef" || type == "ObjStm") {
        continue;  // their members are written as plain objects, with one table at the end
      }
      Dictionary dictionary = stream->dict;
      dictionary.erase("Length");
      output.add_stream(number, std::move(dictionary), file->raw_stream_bytes(object));
      continue;
    }
    if (page.has_value() && number == page->number) {
      Dictionary updated = *object.dictionary();
      updated["PieceInfo"] = Object(add_photoshop_layers(output, *options.photoshop_layers, date, next));
      updated["LastModified"] = text(date);
      output.add_dictionary(number, std::move(updated));
      continue;
    }
    if (security.has_value() && number == root->number && object.dictionary() != nullptr) {
      // AES-256 under revision 6 is PDF 2.0; a 1.7 file says so with Adobe's extension level 8.
      Dictionary catalog = *object.dictionary();
      Dictionary adobe;
      adobe["BaseVersion"] = name("1.7");
      adobe["ExtensionLevel"] = integer(8);
      Dictionary extensions;
      extensions["ADBE"] = Object(std::move(adobe));
      catalog["Extensions"] = Object(std::move(extensions));
      output.add_dictionary(number, std::move(catalog));
      continue;
    }
    output.add_object(number, object);
  }

  Dictionary trailer;
  trailer["Root"] = reference(root->number);
  if (const auto info = file->trailer().get("Info").reference(); info.has_value()) {
    trailer["Info"] = reference(info->number);
  }
  std::string version = file->version().empty() ? std::string("1.4") : file->version();
  if (const auto& id = file->trailer().get("ID"); !security.has_value() && id.array() != nullptr) {
    trailer["ID"] = id;
  }
  if (security.has_value()) {
    const auto as_text = [](const std::vector<std::uint8_t>& value) { return std::string(value.begin(), value.end()); };
    Dictionary filter;
    filter["Type"] = name("CryptFilter");
    filter["CFM"] = name("AESV3");
    filter["AuthEvent"] = name("DocOpen");
    filter["Length"] = integer(32);
    Dictionary filters;
    filters["StdCF"] = Object(std::move(filter));
    Dictionary encrypt;
    encrypt["Filter"] = name("Standard");
    encrypt["V"] = integer(5);
    encrypt["R"] = integer(6);
    encrypt["Length"] = integer(256);
    encrypt["CF"] = Object(std::move(filters));
    encrypt["StmF"] = name("StdCF");
    encrypt["StrF"] = name("StdCF");
    encrypt["O"] = text(security->owner_hash);
    encrypt["U"] = text(security->user_hash);
    encrypt["OE"] = text(security->owner_key);
    encrypt["UE"] = text(security->user_key);
    encrypt["Perms"] = text(security->perms);
    encrypt["P"] = integer(security->permissions);
    encrypt["EncryptMetadata"] = Object(true);
    const std::uint32_t encrypt_object = next++;
    output.add_dictionary(encrypt_object, std::move(encrypt), /*encrypt_strings*/ false);
    trailer["Encrypt"] = reference(encrypt_object);
    trailer["ID"] = Object(Array{text(as_text(file_id)), text(as_text(file_id))});
    if (version < std::string("1.7")) {
      version = "1.7";
    }
  }
  return output.finish(version, trailer);
}

}  // namespace patchy::pdf
