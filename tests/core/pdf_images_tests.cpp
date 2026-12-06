// A PDF's embedded images read on their own (docs/pdf-import.md, "Images"): the list
// PageReader::images() builds (each image XObject once, in page then paint order) and what
// PageReader::read_image hands back (JPEG bytes untouched, everything else as RGBA with its
// mask in the alpha). The PDFs are built here byte by byte.

#include "formats/pdf_document_io.hpp"
#include "formats/miniz/miniz.h"
#include "test_harness.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

std::string deflated(std::string_view data) {
  mz_ulong bound = mz_compressBound(static_cast<mz_ulong>(data.size()));
  std::string out(bound, '\0');
  const auto status = mz_compress(reinterpret_cast<unsigned char*>(out.data()), &bound,
                                  reinterpret_cast<const unsigned char*>(data.data()),
                                  static_cast<mz_ulong>(data.size()));
  CHECK(status == MZ_OK);
  out.resize(bound);
  return out;
}

// `objects` are the bodies of objects 1..N; the cross-reference offsets are computed.
std::vector<std::uint8_t> pdf_of(const std::vector<std::string>& objects) {
  std::string pdf = "%PDF-1.7\n";
  std::vector<std::size_t> offsets;
  for (std::size_t index = 0; index < objects.size(); ++index) {
    offsets.push_back(pdf.size());
    pdf += std::to_string(index + 1) + " 0 obj\n" + objects[index] + "\nendobj\n";
  }
  const std::size_t xref_offset = pdf.size();
  pdf += "xref\n0 " + std::to_string(objects.size() + 1) + "\n0000000000 65535 f \n";
  for (const auto offset : offsets) {
    char entry[24];
    std::snprintf(entry, sizeof(entry), "%010zu 00000 n \n", offset);
    pdf += entry;
  }
  pdf += "trailer\n<</Size " + std::to_string(objects.size() + 1) + "/Root 1 0 R>>\nstartxref\n" +
         std::to_string(xref_offset) + "\n%%EOF\n";
  return {pdf.begin(), pdf.end()};
}

std::string stream_object(const std::string& dict_entries, const std::string& data) {
  return "<<" + dict_entries + "/Length " + std::to_string(data.size()) + ">>\nstream\n" + data + "\nendstream";
}

std::string image_object(int width, int height, const std::string& entries, const std::string& data) {
  return stream_object("/Type/XObject/Subtype/Image/Width " + std::to_string(width) + "/Height " +
                           std::to_string(height) + entries,
                       data);
}

// Not a decodable JPEG: the reader never decodes one, it hands the bytes on.
std::string fake_jpeg(char seed) {
  return std::string({'\xFF', '\xD8', '\xFF', '\xE0', '\x00', '\x10', 'J', 'F', 'I', 'F', '\x00', seed, '\xFF',
                      '\xD9'});
}

struct Rgba {
  int r;
  int g;
  int b;
  int a;
  bool operator==(const Rgba&) const = default;
};

Rgba pixel(const patchy::pdf::EmbeddedImage& image, int x, int y) {
  const auto at = (static_cast<std::size_t>(y) * static_cast<std::size_t>(image.width) + static_cast<std::size_t>(x)) * 4U;
  if (at + 3U >= image.rgba.size()) {
    return {-1, -1, -1, -1};
  }
  return {image.rgba[at], image.rgba[at + 1U], image.rgba[at + 2U], image.rgba[at + 3U]};
}

void pdf_images_list_each_image_once_in_page_order() {
  const std::string rgb(12, '\x40');
  const std::string gray(4, '\x80');
  // Page 1 paints Im1 (it has a soft mask), then Im0, then Im1 again, then an inline image.
  const std::string page_one = "q 10 0 0 10 0 0 cm /Im1 Do Q\n"
                               "q 10 0 0 10 20 0 cm /Im0 Do Q\n"
                               "q 10 0 0 10 40 0 cm /Im1 Do Q\n"
                               "q 4 0 0 4 60 0 cm BI /W 1 /H 1 /CS /G /BPC 8 ID \x55 EI Q\n";
  // Page 2 paints Im0 again (the same object under another name), a JPEG inside a form, a
  // JPEG 2000 image the reader cannot decode, and the form a second time.
  const std::string page_two = "q 10 0 0 10 0 0 cm /Logo Do Q\n"
                               "/Fm0 Do\n"
                               "q 10 0 0 10 40 0 cm /Jp2 Do Q\n"
                               "/Fm0 Do\n";
  const std::string form = "q 10 0 0 10 20 0 cm /Photo Do Q\n";
  const auto bytes = pdf_of({
      "<</Type/Catalog/Pages 2 0 R>>",
      "<</Type/Pages/Kids[3 0 R 5 0 R]/Count 2>>",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 100 100]/Contents 4 0 R"
      "/Resources<</XObject<</Im0 7 0 R/Im1 8 0 R>>>>>>",
      stream_object("", page_one),
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 100 100]/Contents 6 0 R"
      "/Resources<</XObject<</Logo 7 0 R/Fm0 10 0 R/Jp2 12 0 R>>>>>>",
      stream_object("", page_two),
      image_object(2, 2, "/ColorSpace/DeviceRGB/BitsPerComponent 8", rgb),
      image_object(2, 2, "/ColorSpace/DeviceGray/BitsPerComponent 8/SMask 9 0 R", gray),
      image_object(2, 2, "/ColorSpace/DeviceGray/BitsPerComponent 8", gray),
      stream_object("/Type/XObject/Subtype/Form/BBox[0 0 100 100]/Resources<</XObject<</Photo 11 0 R>>>>", form),
      image_object(8, 4, "/ColorSpace/DeviceRGB/BitsPerComponent 8/Filter/DCTDecode", fake_jpeg('\x01')),
      image_object(3, 3, "/Filter/JPXDecode", std::string("\x00\x00\x00\x0CjP  ", 8)),
  });

  const patchy::pdf::PageReader reader(bytes);
  const auto& list = reader.images();
  // Im1, Im0, the form's JPEG: the repeats, the soft mask (object 9), the inline image and
  // the JPEG 2000 image are not entries.
  CHECK(list.images.size() == 3U);
  CHECK(list.unreadable == 1);
  if (list.images.size() != 3U) {
    return;
  }
  CHECK(list.images[0].page == 0 && list.images[0].has_mask && !list.images[0].jpeg);
  CHECK(list.images[0].width == 2 && list.images[0].height == 2);
  CHECK(list.images[1].page == 0 && !list.images[1].has_mask && !list.images[1].jpeg);
  CHECK(list.images[2].page == 1 && list.images[2].jpeg && !list.images[2].has_mask);
  CHECK(list.images[2].width == 8 && list.images[2].height == 4);
  // The list is built once.
  CHECK(&reader.images() == &list);

  // The first entry really is the masked gray image, the second the RGB one.
  const auto masked = reader.read_image(0);
  CHECK(masked.jpeg.empty() && masked.has_alpha);
  CHECK(pixel(masked, 0, 0) == (Rgba{128, 128, 128, 128}));
  const auto plain = reader.read_image(1);
  CHECK(!plain.has_alpha);
  CHECK(pixel(plain, 1, 1) == (Rgba{64, 64, 64, 255}));

  bool threw = false;
  try {
    (void)reader.read_image(3);
  } catch (const std::out_of_range&) {
    threw = true;
  }
  CHECK(threw);
}

void pdf_images_read_flate_rgb_with_its_soft_mask() {
  // Red, green / blue, white, behind a soft mask of 255, 128 / 0, 255.
  const std::string rgb({'\xFF', '\x00', '\x00', '\x00', '\xFF', '\x00', '\x00', '\x00', '\xFF', '\xFF', '\xFF',
                         '\xFF'});
  const std::string mask({'\xFF', '\x80', '\x00', '\xFF'});
  const std::string content = "q 50 0 0 50 0 0 cm /Im0 Do Q\n";
  const auto bytes = pdf_of({
      "<</Type/Catalog/Pages 2 0 R>>",
      "<</Type/Pages/Kids[3 0 R]/Count 1>>",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 100 100]/Contents 4 0 R/Resources<</XObject<</Im0 5 0 R>>>>>>",
      stream_object("", content),
      image_object(2, 2, "/ColorSpace/DeviceRGB/BitsPerComponent 8/Filter/FlateDecode/SMask 6 0 R", deflated(rgb)),
      image_object(2, 2, "/ColorSpace/DeviceGray/BitsPerComponent 8/Filter/FlateDecode", deflated(mask)),
  });

  const patchy::pdf::PageReader reader(bytes);
  CHECK(reader.images().images.size() == 1U);
  if (reader.images().images.size() != 1U) {
    return;
  }
  CHECK(reader.images().images[0].has_mask);
  const auto image = reader.read_image(0);
  CHECK(image.width == 2 && image.height == 2);
  CHECK(image.jpeg.empty() && image.jpeg_alpha.empty());
  CHECK(image.rgba.size() == 16U);
  CHECK(image.has_alpha);
  CHECK(pixel(image, 0, 0) == (Rgba{255, 0, 0, 255}));
  CHECK(pixel(image, 1, 0) == (Rgba{0, 255, 0, 128}));
  CHECK(pixel(image, 0, 1) == (Rgba{0, 0, 255, 0}));
  CHECK(pixel(image, 1, 1) == (Rgba{255, 255, 255, 255}));
}

void pdf_images_keep_jpeg_bytes_and_hand_over_the_mask() {
  const auto jpeg_plain = fake_jpeg('\x11');
  const auto jpeg_masked = fake_jpeg('\x22');
  // A 4 x 2 mask for a 2 x 2 image: sampled nearest, columns 0 and 2.
  const std::string mask({'\x00', '\x11', '\x80', '\x22', '\xFF', '\x33', '\x40', '\x44'});
  const std::string content = "q 50 0 0 50 0 0 cm /A Do Q q 50 0 0 50 50 0 cm /B Do Q\n";
  const auto bytes = pdf_of({
      "<</Type/Catalog/Pages 2 0 R>>",
      "<</Type/Pages/Kids[3 0 R]/Count 1>>",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 100 100]/Contents 4 0 R"
      "/Resources<</XObject<</A 5 0 R/B 6 0 R>>>>>>",
      stream_object("", content),
      image_object(2, 2, "/ColorSpace/DeviceRGB/BitsPerComponent 8/Filter/DCTDecode", jpeg_plain),
      image_object(2, 2, "/ColorSpace/DeviceRGB/BitsPerComponent 8/Filter/DCTDecode/SMask 7 0 R", jpeg_masked),
      image_object(4, 2, "/ColorSpace/DeviceGray/BitsPerComponent 8", mask),
  });

  const patchy::pdf::PageReader reader(bytes);
  const auto& list = reader.images();
  CHECK(list.images.size() == 2U);
  if (list.images.size() != 2U) {
    return;
  }
  CHECK(list.images[0].jpeg && !list.images[0].has_mask);
  CHECK(list.images[1].jpeg && list.images[1].has_mask);

  const auto same_bytes = [](const std::vector<std::uint8_t>& stored, const std::string& expected) {
    return stored.size() == expected.size() &&
           std::equal(stored.begin(), stored.end(), expected.begin(),
                      [](std::uint8_t left, char right) { return left == static_cast<std::uint8_t>(right); });
  };
  const auto plain = reader.read_image(0);
  CHECK(same_bytes(plain.jpeg, jpeg_plain));
  CHECK(plain.rgba.empty() && plain.jpeg_alpha.empty() && !plain.has_alpha);
  CHECK(plain.width == 2 && plain.height == 2);

  const auto masked = reader.read_image(1);
  CHECK(same_bytes(masked.jpeg, jpeg_masked));
  CHECK(masked.rgba.empty() && masked.has_alpha);
  CHECK(masked.jpeg_alpha == (std::vector<std::uint8_t>{0x00, 0x80, 0xFF, 0x40}));
}

void pdf_images_apply_stencil_and_color_key_masks() {
  // A: gray 2 x 2 behind an explicit mask (a 1-bit stencil; sample 1 masks the pixel out).
  // B: the same mask with /Decode [1 0], which flips it.
  // C: gray 2 x 1 with a colour key: samples 0 to 10 are transparent.
  // D: a stencil mask painted as an image: black where it paints, clear elsewhere.
  const std::string gray(4, '\x64');
  const std::string stencil({'\x80', '\x40'});  // rows: 1 0 / 0 1
  const std::string keyed({'\x05', '\xC8'});
  const std::string content = "q 20 0 0 20 0 0 cm /A Do Q q 20 0 0 20 20 0 cm /B Do Q "
                              "q 20 0 0 20 40 0 cm /C Do Q q 20 0 0 20 60 0 cm /D Do Q\n";
  const auto bytes = pdf_of({
      "<</Type/Catalog/Pages 2 0 R>>",
      "<</Type/Pages/Kids[3 0 R]/Count 1>>",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 100 100]/Contents 4 0 R"
      "/Resources<</XObject<</A 5 0 R/B 6 0 R/C 7 0 R/D 8 0 R>>>>>>",
      stream_object("", content),
      image_object(2, 2, "/ColorSpace/DeviceGray/BitsPerComponent 8/Mask 8 0 R", gray),
      image_object(2, 2, "/ColorSpace/DeviceGray/BitsPerComponent 8/Mask 9 0 R", gray),
      image_object(2, 1, "/ColorSpace/DeviceGray/BitsPerComponent 8/Mask[0 10]", keyed),
      image_object(2, 2, "/ImageMask true/BitsPerComponent 1", stencil),
      image_object(2, 2, "/ImageMask true/BitsPerComponent 1/Decode[1 0]", stencil),
  });

  const patchy::pdf::PageReader reader(bytes);
  const auto& list = reader.images();
  // Object 9 is only ever a mask; object 8 is a mask and is also painted by the page.
  CHECK(list.images.size() == 4U);
  if (list.images.size() != 4U) {
    return;
  }
  CHECK(list.images[0].has_mask && list.images[1].has_mask && list.images[2].has_mask && !list.images[3].has_mask);

  const auto a = reader.read_image(0);
  CHECK(a.has_alpha);
  CHECK(pixel(a, 0, 0) == (Rgba{100, 100, 100, 0}));
  CHECK(pixel(a, 1, 0) == (Rgba{100, 100, 100, 255}));
  CHECK(pixel(a, 0, 1) == (Rgba{100, 100, 100, 255}));
  CHECK(pixel(a, 1, 1) == (Rgba{100, 100, 100, 0}));

  const auto b = reader.read_image(1);
  CHECK(pixel(b, 0, 0).a == 255 && pixel(b, 1, 0).a == 0 && pixel(b, 0, 1).a == 0 && pixel(b, 1, 1).a == 255);

  const auto c = reader.read_image(2);
  CHECK(c.has_alpha);
  CHECK(pixel(c, 0, 0) == (Rgba{5, 5, 5, 0}));
  CHECK(pixel(c, 1, 0) == (Rgba{200, 200, 200, 255}));

  const auto d = reader.read_image(3);
  CHECK(d.has_alpha);
  CHECK(pixel(d, 0, 0) == (Rgba{0, 0, 0, 0}));
  CHECK(pixel(d, 1, 0) == (Rgba{0, 0, 0, 255}));
}

void pdf_images_convert_colors_as_a_page_import_does() {
  // Indexed through a three-entry RGB palette, DeviceCMYK, and a colour space named in the
  // page's resources (the reason read_image keeps the resources the image was painted with).
  const std::string indexed({'\x00', '\x01', '\x02', '\x01'});
  const std::string cmyk({'\xFF', '\x00', '\x00', '\x00', '\x00', '\x00', '\x00', '\xFF'});
  const std::string named({'\x00', '\xFF', '\x00'});
  const std::string content = "q 20 0 0 20 0 0 cm /I Do Q q 20 0 0 20 20 0 cm /K Do Q q 20 0 0 20 40 0 cm /N Do Q\n";
  const auto bytes = pdf_of({
      "<</Type/Catalog/Pages 2 0 R>>",
      "<</Type/Pages/Kids[3 0 R]/Count 1>>",
      "<</Type/Page/Parent 2 0 R/MediaBox[0 0 100 100]/Contents 4 0 R"
      "/Resources<</ColorSpace<</Cs1/DeviceRGB>>/XObject<</I 5 0 R/K 6 0 R/N 7 0 R>>>>>>",
      stream_object("", content),
      image_object(2, 2, "/ColorSpace[/Indexed/DeviceRGB 2<FF0000 00FF00 0000FF>]/BitsPerComponent 8", indexed),
      image_object(2, 1, "/ColorSpace/DeviceCMYK/BitsPerComponent 8", cmyk),
      image_object(1, 1, "/ColorSpace/Cs1/BitsPerComponent 8", named),
  });

  const patchy::pdf::PageReader reader(bytes);
  CHECK(reader.images().images.size() == 3U);
  if (reader.images().images.size() != 3U) {
    return;
  }
  const auto palette = reader.read_image(0);
  CHECK(!palette.has_alpha);
  CHECK(pixel(palette, 0, 0) == (Rgba{255, 0, 0, 255}));
  CHECK(pixel(palette, 1, 0) == (Rgba{0, 255, 0, 255}));
  CHECK(pixel(palette, 0, 1) == (Rgba{0, 0, 255, 255}));
  CHECK(pixel(palette, 1, 1) == (Rgba{0, 255, 0, 255}));

  const auto ink = reader.read_image(1);
  CHECK(pixel(ink, 0, 0) == (Rgba{0, 255, 255, 255}));  // full cyan
  CHECK(pixel(ink, 1, 0) == (Rgba{0, 0, 0, 255}));      // full black

  const auto from_resources = reader.read_image(2);
  CHECK(pixel(from_resources, 0, 0) == (Rgba{0, 255, 0, 255}));
}

}  // namespace

std::vector<patchy::test::TestCase> pdf_images_tests() {
  return {
      {"pdf_images_list_each_image_once_in_page_order", pdf_images_list_each_image_once_in_page_order},
      {"pdf_images_read_flate_rgb_with_its_soft_mask", pdf_images_read_flate_rgb_with_its_soft_mask},
      {"pdf_images_keep_jpeg_bytes_and_hand_over_the_mask", pdf_images_keep_jpeg_bytes_and_hand_over_the_mask},
      {"pdf_images_apply_stencil_and_color_key_masks", pdf_images_apply_stencil_and_color_key_masks},
      {"pdf_images_convert_colors_as_a_page_import_does", pdf_images_convert_colors_as_a_page_import_does},
  };
}
