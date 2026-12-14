// The finishing pass over a PDF Patchy wrote (formats/pdf_finish.hpp, docs/pdf.md "Finishing
// pass"): the layered document kept for reopening in Photoshop's form
// (docs/pdf-photoshop-layers.md, "Writing"), and the AES-256 open password.

#include "core/document.hpp"
#include "core/document_depth.hpp"
#include "formats/pdf_crypt.hpp"
#include "formats/pdf_file.hpp"
#include "formats/pdf_finish.hpp"
#include "formats/pdf_image_writer.hpp"
#include "formats/pdf_photoshop_layers.hpp"
#include "psd/psd_document_io.hpp"
#include "psd/psd_tiff.hpp"
#include "core_test_support.hpp"
#include "local_psd_fixtures.hpp"
#include "photoshop_pdf_fixture.hpp"
#include "test_harness.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace {

using patchy::Document;
using patchy::Layer;
using patchy::LayerKind;

// A one-page PDF with a content stream and an /Info title, offsets counted as written.
std::vector<std::uint8_t> minimal_pdf(std::string_view content, int pages = 1) {
  std::string out = "%PDF-1.4\n";
  std::vector<std::size_t> offsets;
  const auto add = [&](const std::string& body) {
    offsets.push_back(out.size());
    out += std::to_string(offsets.size()) + " 0 obj\n" + body + "\nendobj\n";
  };
  std::string kids;
  for (int page = 0; page < pages; ++page) {
    kids += std::to_string(5 + page) + " 0 R ";
  }
  add("<< /Type /Catalog /Pages 2 0 R >>");
  add("<< /Type /Pages /Kids [" + kids + "] /Count " + std::to_string(pages) + " >>");
  add("<< /Length " + std::to_string(content.size()) + " >>\nstream\n" + std::string(content) + "\nendstream");
  add("<< /Title (Secret title) /Producer (Patchy test) >>");
  for (int page = 0; page < pages; ++page) {
    add("<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 80] /Contents 3 0 R /Resources << >> >>");
  }
  const std::size_t xref = out.size();
  out += "xref\n0 " + std::to_string(offsets.size() + 1) + "\n0000000000 65535 f \n";
  for (const auto offset : offsets) {
    char entry[24];
    std::snprintf(entry, sizeof(entry), "%010zu 00000 n \n", offset);
    out += entry;
  }
  out += "trailer\n<< /Size " + std::to_string(offsets.size() + 1) + " /Root 1 0 R /Info 4 0 R >>\nstartxref\n" +
         std::to_string(xref) + "\n%%EOF\n";
  return {out.begin(), out.end()};
}

bool contains(const std::vector<std::uint8_t>& bytes, std::string_view text) {
  return std::search(bytes.begin(), bytes.end(), text.begin(), text.end(),
                     [](std::uint8_t byte, char letter) { return byte == static_cast<std::uint8_t>(letter); }) !=
         bytes.end();
}

std::vector<std::uint8_t> as_bytes(std::string_view text) { return {text.begin(), text.end()}; }

void collect(const std::vector<Layer>& layers, std::vector<const Layer*>& out) {
  for (const auto& layer : layers) {
    out.push_back(&layer);
    collect(layer.children(), out);
  }
}

// The layer tree and every pixel layer's pixels are the same.
void check_same_layers(const Document& reopened, const Document& source) {
  CHECK(reopened.width() == source.width() && reopened.height() == source.height());
  std::vector<const Layer*> left;
  std::vector<const Layer*> right;
  collect(reopened.layers(), left);
  collect(source.layers(), right);
  CHECK(left.size() == right.size());
  for (std::size_t index = 0; index < std::min(left.size(), right.size()); ++index) {
    const Layer& a = *left[index];
    const Layer& b = *right[index];
    CHECK(a.name() == b.name());
    CHECK(a.kind() == b.kind());
    CHECK(a.visible() == b.visible());
    CHECK(a.blend_mode() == b.blend_mode());
    CHECK(std::abs(a.opacity() - b.opacity()) < 0.01F);
    CHECK(a.mask().has_value() == b.mask().has_value());
    if (a.kind() == LayerKind::Pixel && b.kind() == LayerKind::Pixel) {
      CHECK(a.bounds().x == b.bounds().x && a.bounds().y == b.bounds().y);
      const auto pixels_a = a.pixels().data();
      const auto pixels_b = b.pixels().data();
      CHECK(std::equal(pixels_a.begin(), pixels_a.end(), pixels_b.begin(), pixels_b.end()));
    }
  }
}

Document sample_document(int depth = 8) {
  patchy::psd::ReadOptions options;
  options.keep_bit_depth = depth != 8;
  return patchy::pdf::read_photoshop_layers(patchy::test::photoshop_pdf::sample_pdf(depth), options);
}

// FIPS-197 appendix C.3 through CBC with a zero IV, then round trips of every padding length.
void pdf_crypt_aes_cbc_encrypt_matches_fips_197_and_round_trips() {
  std::array<std::uint8_t, 32> key{};
  for (std::size_t index = 0; index < key.size(); ++index) {
    key[index] = static_cast<std::uint8_t>(index);
  }
  const std::array<std::uint8_t, 16> zero_iv{};
  const std::array<std::uint8_t, 16> plain{0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
                                           0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff};
  const std::array<std::uint8_t, 16> expected{0x8e, 0xa2, 0xb7, 0xca, 0x51, 0x67, 0x45, 0xbf,
                                              0xea, 0xfc, 0x49, 0x90, 0x4b, 0x49, 0x60, 0x89};
  const auto encrypted = patchy::pdf::aes_cbc_encrypt(key, zero_iv, plain);
  CHECK(encrypted.size() == 16U + 32U);  // the IV, the block, a whole block of padding
  CHECK(encrypted.size() >= 32U && std::equal(expected.begin(), expected.end(), encrypted.begin() + 16));
  const std::array<std::uint8_t, 16> iv{9, 8, 7, 6, 5, 4, 3, 2, 1, 0, 1, 2, 3, 4, 5, 6};
  for (const std::size_t length : {0U, 1U, 15U, 16U, 17U, 100U}) {
    std::vector<std::uint8_t> data(length);
    for (std::size_t index = 0; index < length; ++index) {
      data[index] = static_cast<std::uint8_t>(index * 7U + 3U);
    }
    const auto sealed = patchy::pdf::aes_cbc_encrypt(key, iv, data);
    CHECK(sealed.size() == 16U + (length / 16U + 1U) * 16U);
    CHECK(patchy::pdf::aes_cbc_decrypt(key, sealed) == data);
  }
  CHECK(patchy::pdf::aes_cbc_encrypt(std::span(key).first(10), iv, plain).empty());
}

// The security handler's entries open with the user password and the owner password, never
// with another.
void pdf_crypt_aes256_security_opens_with_its_password() {
  std::vector<std::uint8_t> random(patchy::pdf::kAes256SecurityRandomBytes);
  for (std::size_t index = 0; index < random.size(); ++index) {
    random[index] = static_cast<std::uint8_t>(index * 13U + 1U);
  }
  const auto security = patchy::pdf::make_aes256_security("open sesame", "owner", random);
  CHECK(security.has_value());
  if (!security.has_value()) {
    return;
  }
  CHECK(security->user_hash.size() == 48U && security->owner_hash.size() == 48U);
  CHECK(security->user_key.size() == 32U && security->owner_key.size() == 32U && security->perms.size() == 16U);
  patchy::pdf::Decryptor::Inputs inputs;
  inputs.v = 5;
  inputs.revision = 6;
  inputs.length_bits = 256;
  inputs.owner_hash = security->owner_hash;
  inputs.user_hash = security->user_hash;
  inputs.owner_key = security->owner_key;
  inputs.user_key = security->user_key;
  inputs.permissions = security->permissions;
  inputs.stream_method = "AESV3";
  inputs.string_method = "AESV3";
  const std::array<std::uint8_t, 16> iv{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  const auto message = as_bytes("page content");
  const auto sealed = patchy::pdf::aes_cbc_encrypt(security->file_key, iv, message);
  for (const std::string_view password : {std::string_view("open sesame"), std::string_view("owner")}) {
    const auto decryptor = patchy::pdf::Decryptor::create(inputs, password);
    CHECK(decryptor.has_value());
    CHECK(decryptor.has_value() && decryptor->decrypt_stream(3, 0, sealed) == message);
  }
  CHECK(!patchy::pdf::Decryptor::create(inputs, "open sesam").has_value());
  CHECK(!patchy::pdf::Decryptor::create(inputs, "").has_value());
  CHECK(!patchy::pdf::make_aes256_security("a", "a", std::span(random).first(10)).has_value());
}

// Every string and stream is encrypted; Patchy's reader opens the file with the password and
// refuses it without, and the plain text is nowhere in the bytes.
void pdf_finish_encrypts_with_aes256_and_opens_only_with_its_password() {
  const std::string content = "BT /F1 12 Tf 10 10 Td (Hello inside) Tj ET";
  const auto pdf = minimal_pdf(content);
  patchy::pdf::FinishOptions options;
  options.open_password = "p\xC3\xA4ss word";  // UTF-8, as the dialog hands it over
  const auto finished = patchy::pdf::finish_pdf(pdf, options);
  CHECK(!contains(finished, "Hello inside"));
  CHECK(!contains(finished, "Secret title"));
  CHECK(contains(finished, "/V 5") && contains(finished, "/R 6") && contains(finished, "/AESV3"));
  CHECK(contains(finished, "/Encrypt") && contains(finished, "/ID"));
  CHECK(contains(finished, "%PDF-1.7"));

  const auto opened = patchy::pdf::File::open(finished, nullptr, options.open_password);
  CHECK(opened.has_value() && opened->is_encrypted() && opened->decryption_ok());
  if (opened.has_value() && opened->decryption_ok()) {
    CHECK(opened->pages().size() == 1U);
    const auto& contents = opened->get(opened->pages().front().dict, "Contents");
    const auto decoded = opened->stream_data(contents).data;
    CHECK(std::string(decoded.begin(), decoded.end()) == content);
    const auto& info = opened->get(opened->trailer(), "Info");
    CHECK(opened->get(info, "Title").string() == "Secret title");
  }
  for (const std::string_view wrong : {std::string_view(""), std::string_view("pass word"),
                                       std::string_view("p\xC3\xA4ss wor")}) {
    const auto refused = patchy::pdf::File::open(finished, nullptr, wrong);
    CHECK(refused.has_value() && refused->is_encrypted() && !refused->decryption_ok());
  }
  // Fresh keys and salts every time.
  CHECK(patchy::pdf::finish_pdf(pdf, options) != finished);
  // An encrypted file is not finished twice.
  bool refused = false;
  try {
    (void)patchy::pdf::finish_pdf(finished, options);
  } catch (const std::exception&) {
    refused = true;
  }
  CHECK(refused);
}

// The layered document rides beside the page and opens as the same layers.
void pdf_finish_keeps_layers_for_reopening() {
  const auto source = sample_document();
  const auto layers = patchy::psd::photoshop_pdf_layers(source);
  CHECK(layers.width == 8U && layers.height == 6U && layers.depth == 8U);
  CHECK(layers.composite_planes.size() == 3U);
  // Photoshop's layer count is positive in a PDF even with merged transparency.
  CHECK(layers.layer_data.size() > 14U && (layers.layer_data[12] & 0x80U) == 0U);
  patchy::pdf::FinishOptions options;
  options.photoshop_layers = &layers;
  options.modified_date = "D:20261214010203Z";
  const auto finished = patchy::pdf::finish_pdf(minimal_pdf("q Q"), options);
  CHECK(patchy::pdf::has_photoshop_layers(finished));
  CHECK(contains(finished, "/PieceInfo") && contains(finished, "/AdobePhotoshop") && contains(finished, "/RoundTrip"));
  std::vector<std::string> notices;
  patchy::psd::ReadOptions read;
  read.notices = &notices;
  const auto reopened = patchy::pdf::read_photoshop_layers(finished, read);
  check_same_layers(reopened, source);
  CHECK(notices.empty());  // the page and the data carry the same date
  const auto file = patchy::pdf::File::open(finished, nullptr);
  CHECK(file.has_value());
  if (file.has_value()) {
    CHECK(file->get(file->pages().front().dict, "LastModified").string() == "D:20261214010203Z");
    // The page's own content and the /Info are as they were.
    const auto& info = file->get(file->trailer(), "Info");
    CHECK(file->get(info, "Title").string() == "Secret title");
  }
}

// 16 bits stay 16 bits; a document without a Background gets an alpha /SMask.
void pdf_finish_keeps_sixteen_bit_and_transparent_layers() {
  const auto deep = sample_document(16);
  CHECK(deep.color_state().bit_depth == patchy::BitDepth::UInt16);
  const auto deep_layers = patchy::psd::photoshop_pdf_layers(deep);
  CHECK(deep_layers.depth == 16U);
  patchy::pdf::FinishOptions options;
  options.photoshop_layers = &deep_layers;
  patchy::psd::ReadOptions keep_depth;
  keep_depth.keep_bit_depth = true;
  const auto deep_reopened =
      patchy::pdf::read_photoshop_layers(patchy::pdf::finish_pdf(minimal_pdf("q Q"), options), keep_depth);
  CHECK(deep_reopened.color_state().bit_depth == patchy::BitDepth::UInt16);
  check_same_layers(deep_reopened, deep);

  Document transparent(12, 10, patchy::PixelFormat::rgba8());
  patchy::PixelBuffer pixels(12, 10, patchy::PixelFormat::rgba8());
  for (int y = 0; y < 10; ++y) {
    for (int x = 0; x < 12; ++x) {
      auto* pixel = pixels.pixel(x, y);
      pixel[0] = static_cast<std::uint8_t>(x * 20);
      pixel[1] = static_cast<std::uint8_t>(y * 25);
      pixel[2] = 90;
      pixel[3] = static_cast<std::uint8_t>(x < 6 ? 255 : 0);
    }
  }
  transparent.add_pixel_layer("Half", std::move(pixels));
  const auto layers = patchy::psd::photoshop_pdf_layers(transparent);
  CHECK(!layers.composite_alpha.empty());
  options.photoshop_layers = &layers;
  const auto finished = patchy::pdf::finish_pdf(minimal_pdf("q Q"), options);
  CHECK(contains(finished, "/SMask"));
  const auto reopened = patchy::pdf::read_photoshop_layers(finished);
  CHECK(reopened.layers().size() == 1U && reopened.layers().front().name() == "Half");
  if (!reopened.layers().empty()) {
    const auto& reopened_pixels = reopened.layers().front().pixels();
    const auto bounds = reopened.layers().front().bounds();
    // The opaque half came back pixel for pixel.
    CHECK(bounds.x == 0 && bounds.y == 0 && reopened_pixels.width() >= 6);
    bool same = reopened_pixels.width() >= 6 && reopened_pixels.height() == 10;
    for (int y = 0; same && y < 10; ++y) {
      for (int x = 0; x < 6; ++x) {
        const auto* pixel = reopened_pixels.pixel(x, y);
        same = same && pixel[0] == x * 20 && pixel[1] == y * 25 && pixel[2] == 90 && pixel[3] == 255;
      }
    }
    CHECK(same);
  }
}

bool throws(const auto& call) {
  try {
    call();
  } catch (const std::exception&) {
    return true;
  }
  return false;
}

// Photoshop's limits: no 32-bit document, no side above 30000 pixels, one page.
void pdf_finish_refuses_layers_beyond_photoshop_limits() {
  auto deep = sample_document();
  patchy::convert_document_depth(deep, patchy::BitDepth::Float32);
  CHECK(throws([&] { (void)patchy::psd::photoshop_pdf_layers(deep); }));
  Document wide(patchy::psd::kPhotoshopPdfLayersMaxPixels + 1, 2, patchy::PixelFormat::rgba8());
  wide.add_pixel_layer("Strip", patchy::PixelBuffer(patchy::psd::kPhotoshopPdfLayersMaxPixels + 1, 2,
                                                    patchy::PixelFormat::rgba8()));
  CHECK(throws([&] { (void)patchy::psd::photoshop_pdf_layers(wide); }));
  const auto layers = patchy::psd::photoshop_pdf_layers(sample_document());
  patchy::pdf::FinishOptions options;
  options.photoshop_layers = &layers;
  CHECK(throws([&] { (void)patchy::pdf::finish_pdf(minimal_pdf("q Q", 2), options); }));
  CHECK(throws([&] { (void)patchy::pdf::finish_pdf(as_bytes("not a pdf"), options); }));
}

// Both at once over what the image writer makes: the page image decodes to the same bytes
// with the password, and the layers are in the decrypted file.
void pdf_finish_layers_and_password_over_the_image_writer() {
  const auto directory = std::filesystem::path("test-artifacts") / "pdf-finish";
  std::filesystem::create_directories(directory);
  const auto path = directory / "image-writer.pdf";
  std::vector<std::uint8_t> samples(16U * 8U * 3U);
  for (std::size_t index = 0; index < samples.size(); ++index) {
    samples[index] = static_cast<std::uint8_t>(index * 5U);
  }
  {
    patchy::pdf::ImageWriter writer(path);
    patchy::pdf::ImagePage page;
    page.width_points = 16.0;
    page.height_points = 8.0;
    page.image.bytes = samples;
    page.image.color_space = "/DeviceRGB";
    page.image.width = 16;
    page.image.height = 8;
    writer.add_page(page);
    writer.finish();
  }
  std::ifstream input(path, std::ios::binary);
  const std::vector<std::uint8_t> written((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
  CHECK(!written.empty());
  const auto source = sample_document();
  const auto layers = patchy::psd::photoshop_pdf_layers(source);
  patchy::pdf::FinishOptions options;
  options.photoshop_layers = &layers;
  options.open_password = "letmein";
  const auto finished = patchy::pdf::finish_pdf(written, options);
  // Encrypted, the probe does not see the layers (a password is asked first).
  CHECK(!patchy::pdf::has_photoshop_layers(finished));
  const auto opened = patchy::pdf::File::open(finished, nullptr, "letmein");
  CHECK(opened.has_value() && opened->decryption_ok());
  if (!opened.has_value() || !opened->decryption_ok()) {
    return;
  }
  const auto& page = opened->pages().front();
  const auto& piece = opened->get(opened->get(page.dict, "PieceInfo"), "AdobePhotoshop");
  CHECK(piece.dictionary() != nullptr);
  const auto& images = opened->get(page.resources, "XObject");
  bool found = false;
  if (const auto* entries = images.dictionary(); entries != nullptr) {
    for (const auto& [name, value] : *entries) {
      const auto& image = opened->resolve(value);
      if (opened->get(image, "Width").integer(0) == 16) {
        found = opened->stream_data(image).data == samples;
      }
    }
  }
  CHECK(found);
  const auto& fields = opened->get(piece, "Private");
  const auto layer_data = opened->stream_data(opened->get(fields, "StandardImageFileData")).data;
  CHECK(layer_data == layers.layer_data);
}

std::vector<std::uint8_t> file_bytes(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

// A one-page PDF whose page is the layered data's own composite (8 bits, no filter), with the
// layers attached: what a flat PDF save with "Keep layers for reopening" makes.
std::vector<std::uint8_t> layered_pdf_from(const patchy::psd::PhotoshopPdfLayers& layers,
                                           const std::filesystem::path& path) {
  const auto pixels = static_cast<std::size_t>(layers.width) * layers.height;
  const std::size_t step = layers.depth == 16 ? 2U : 1U;
  {
    patchy::pdf::ImageWriter writer(path);
    patchy::pdf::ImagePage page;
    page.width_points = layers.width * 72.0 / 300.0;
    page.height_points = layers.height * 72.0 / 300.0;
    page.image.color_space = "/DeviceRGB";
    page.image.width = static_cast<int>(layers.width);
    page.image.height = static_cast<int>(layers.height);
    page.image.bytes.resize(pixels * 3U);
    for (std::size_t pixel = 0; pixel < pixels; ++pixel) {
      for (std::size_t channel = 0; channel < 3U; ++channel) {
        page.image.bytes[pixel * 3U + channel] = layers.composite_planes[channel][pixel * step];
      }
    }
    writer.add_page(page);
    writer.finish();
  }
  patchy::pdf::FinishOptions options;
  options.photoshop_layers = &layers;
  auto finished = patchy::pdf::finish_pdf(file_bytes(path), options);
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output.write(reinterpret_cast<const char*>(finished.data()), static_cast<std::streamsize>(finished.size()));
  return finished;
}

// Photoshop's own test documents (text, adjustment layers, Smart Objects, masks, effects) at
// 8 and 16 bits, with and without a Background, in RGB, CMYK and grayscale: written with
// their layers kept, each reopens as the same layer tree. The files stay in
// test-artifacts/pdf-finish/photoshop-check for the Photoshop open check
// (docs/pdf-photoshop-layers.md, "Writing").
void pdf_finish_photoshop_documents_reopen_as_their_layers_if_available() {
  const auto fixtures = patchy::test::local_fixtures_root() / "pdf" / "photoshop-editable";
  patchy::test::skip_unless_exists(fixtures / "rgb8.psd");
  const auto out = std::filesystem::path("test-artifacts") / "pdf-finish" / "photoshop-check";
  std::filesystem::create_directories(out);
  for (const auto* stem : {"rgb8", "rgb16", "rgb8-transparent", "cmyk8", "gray8", "channels-rgb8"}) {
    patchy::psd::ReadOptions read;
    read.keep_bit_depth = true;
    const auto source = patchy::psd::DocumentIo::read(file_bytes(fixtures / (std::string(stem) + ".psd")), read);
    const auto layers = patchy::psd::photoshop_pdf_layers(source);
    const auto finished = layered_pdf_from(layers, out / (std::string(stem) + "-patchy-layers.pdf"));
    CHECK(patchy::pdf::has_photoshop_layers(finished));
    std::vector<std::string> notices;
    patchy::psd::ReadOptions reopen;
    reopen.keep_bit_depth = true;
    reopen.notices = &notices;
    const auto reopened = patchy::pdf::read_photoshop_layers(finished, reopen);
    std::vector<const Layer*> left;
    std::vector<const Layer*> right;
    collect(reopened.layers(), left);
    collect(source.layers(), right);
    CHECK(left.size() == right.size());
    for (std::size_t index = 0; index < std::min(left.size(), right.size()); ++index) {
      CHECK(left[index]->name() == right[index]->name());
      CHECK(left[index]->kind() == right[index]->kind());
      CHECK(left[index]->visible() == right[index]->visible());
    }
    CHECK(reopened.width() == source.width() && reopened.height() == source.height());
    CHECK(reopened.color_state().bit_depth == source.color_state().bit_depth);
  }
  // A plain one for the encrypted open check.
  const auto layers = patchy::psd::photoshop_pdf_layers(sample_document());
  patchy::pdf::FinishOptions options;
  options.open_password = "patchy";
  const auto encrypted = patchy::pdf::finish_pdf(layered_pdf_from(layers, out / "sample-layers.pdf"), options);
  std::ofstream output(out / "sample-password-patchy.pdf", std::ios::binary | std::ios::trunc);
  output.write(reinterpret_cast<const char*>(encrypted.data()), static_cast<std::streamsize>(encrypted.size()));
}

}  // namespace

std::vector<patchy::test::TestCase> pdf_finish_tests() {
  return {
      {"pdf_crypt_aes_cbc_encrypt_matches_fips_197_and_round_trips",
       pdf_crypt_aes_cbc_encrypt_matches_fips_197_and_round_trips},
      {"pdf_crypt_aes256_security_opens_with_its_password", pdf_crypt_aes256_security_opens_with_its_password},
      {"pdf_finish_encrypts_with_aes256_and_opens_only_with_its_password",
       pdf_finish_encrypts_with_aes256_and_opens_only_with_its_password},
      {"pdf_finish_keeps_layers_for_reopening", pdf_finish_keeps_layers_for_reopening},
      {"pdf_finish_keeps_sixteen_bit_and_transparent_layers", pdf_finish_keeps_sixteen_bit_and_transparent_layers},
      {"pdf_finish_refuses_layers_beyond_photoshop_limits", pdf_finish_refuses_layers_beyond_photoshop_limits},
      {"pdf_finish_layers_and_password_over_the_image_writer", pdf_finish_layers_and_password_over_the_image_writer},
      {"pdf_finish_photoshop_documents_reopen_as_their_layers_if_available",
       pdf_finish_photoshop_documents_reopen_as_their_layers_if_available},
  };
}
