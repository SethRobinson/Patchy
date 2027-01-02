// Brightness/Contrast's Light version (GitHub issue 894): the six sliders against values read
// from Photoshop 2027, and a picture, a mask and a render that never depend on strips, threads
// or what was drawn first.

#include "core/adjustment_deep.hpp"
#include "core/adjustment_layer.hpp"
#include "core/document.hpp"
#include "core/document_depth.hpp"
#include "core/light_adjustment.hpp"
#include "core/pixel_depth.hpp"
#include "formats/document_flatten.hpp"
#include "psd/psd_document_io.hpp"
#include "render/compositor.hpp"
#include "render/light_render.hpp"
#include "core_test_support.hpp"
#include "local_psd_fixtures.hpp"
#include "test_groups.hpp"
#include "test_harness.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr std::int32_t kWidth = 240;
constexpr std::int32_t kHeight = 160;

// A sky with a white cloud over dark ground with four colored boxes, and a little noise: the
// picture the values below were read from in Photoshop.
std::array<int, 3> light_test_color(std::int32_t x, std::int32_t y) {
  const auto ux = static_cast<std::uint32_t>(x);
  const auto uy = static_cast<std::uint32_t>(y);
  const auto n = static_cast<int>(((ux * 1103515245U + uy * 12345U + ux * uy * 7919U) >> 8U) & 31U);
  const auto roof = 80 + std::abs(x % 80 - 40) / 2 + (x / 3) % 5;
  const auto inside = [&](int left, int top, int width, int height) {
    return x >= left && x < left + width && y >= top && y < top + height;
  };
  if (y < roof) {
    if ((x - 70) * (x - 70) / 4 + (y - 35) * (y - 35) < 300) {
      return {248, 248, 250};
    }
    return {120 + y + n / 8, 165 + y * 2 / 3 + n / 8, 225 + y / 4};
  }
  if (inside(150, 115, 25, 25)) {
    return {196 + n / 4, 40 + n / 4, 34 + n / 4};
  }
  if (inside(30, 118, 20, 27)) {
    return {30 + n / 4, 60 + n / 4, 170 + n / 4};
  }
  if (inside(95, 108, 20, 27)) {
    return {210 + n / 4, 160 + n / 4, 130 + n / 4};
  }
  if (inside(200, 112, 25, 38)) {
    return {236 - n / 4, 230 - n / 4, 220 - n / 4};
  }
  const auto depth = y - roof;
  return {34 + depth / 3 + n, 44 + depth / 3 + n, 22 + depth / 4 + n / 2};
}

patchy::PixelBuffer light_test_picture(std::int32_t width = kWidth, std::int32_t height = kHeight) {
  patchy::PixelBuffer pixels(width, height, patchy::PixelFormat::rgba8());
  for (std::int32_t y = 0; y < height; ++y) {
    for (std::int32_t x = 0; x < width; ++x) {
      // Larger than the picture itself: the same picture, enlarged.
      const auto color = light_test_color(x * kWidth / width, y * kHeight / height);
      auto* pixel = pixels.pixel(x, y);
      for (std::size_t channel = 0; channel < 3U; ++channel) {
        pixel[channel] = static_cast<std::uint8_t>(std::min(color[channel], 255));
      }
      pixel[3] = 255;
    }
  }
  return pixels;
}

patchy::AdjustmentSettings light_settings(const patchy::LightAdjustment& light) {
  patchy::AdjustmentSettings settings;
  settings.kind = patchy::AdjustmentKind::BrightnessContrast;
  settings.brightness_contrast.light = light;
  return settings;
}

patchy::Layer light_layer(patchy::Document& document, const patchy::LightAdjustment& light,
                          std::string name = "Light") {
  patchy::Layer layer(document.allocate_layer_id(), std::move(name), patchy::LayerKind::Adjustment);
  layer.set_bounds(patchy::Rect::from_size(document.width(), document.height()));
  patchy::configure_adjustment_layer(layer, light_settings(light));
  return layer;
}

void add_box(patchy::Document& document, std::string name, patchy::PixelBuffer pixels) {
  const auto bounds = patchy::Rect::from_size(pixels.width(), pixels.height());
  patchy::Layer layer(document.allocate_layer_id(), std::move(name), std::move(pixels));
  layer.set_bounds(bounds);
  document.add_layer(std::move(layer));
}

patchy::Document picture_document(std::int32_t width = kWidth, std::int32_t height = kHeight) {
  patchy::Document document(width, height, patchy::PixelFormat::rgba8());
  document.add_pixel_layer("Picture", light_test_picture(width, height));
  return document;
}

patchy::Document light_document(const patchy::LightAdjustment& light, std::int32_t width = kWidth,
                                std::int32_t height = kHeight) {
  auto document = picture_document(width, height);
  document.add_layer(light_layer(document, light));
  return document;
}

int largest_difference(const patchy::PixelBuffer& left, const patchy::PixelBuffer& right) {
  CHECK(left.width() == right.width() && left.height() == right.height());
  int worst = 0;
  for (std::int32_t y = 0; y < left.height(); ++y) {
    for (std::int32_t x = 0; x < left.width(); ++x) {
      for (int channel = 0; channel < 3; ++channel) {
        worst = std::max(worst, std::abs(static_cast<int>(left.pixel(x, y)[channel]) -
                                         static_cast<int>(right.pixel(x, y)[channel])));
      }
    }
  }
  return worst;
}

// Photoshop 2027's own 16-bit result at 24 points, in tenths of an 8-bit level.
constexpr std::array<std::array<std::int32_t, 2>, 24> kPoints{{
    {12, 8}, {70, 30}, {78, 38}, {112, 14}, {150, 50}, {232, 22}, {20, 66}, {196, 70},
    {8, 110}, {24, 150}, {60, 112}, {84, 146}, {86, 98}, {130, 120}, {140, 156}, {190, 104},
    {190, 150}, {234, 128}, {40, 130}, {104, 120}, {162, 126}, {168, 118}, {212, 130}, {204, 146},
}};
struct PinnedCase {
  patchy::LightAdjustment light;
  float mean;  // the mean difference allowed over the points, in 8-bit levels
  std::array<std::int16_t, 72> photoshop;
};
// Order of LightAdjustment: exposure, contrast, highlights, shadows, whites, blacks.
constexpr std::array<PinnedCase, 14> kPinned{{
    {{150, 0, 0, 0, 0, 0},
     1.7F,
     {2138, 2276, 2516, 2541, 2541, 2543, 2541, 2541, 2543, 2167, 2297, 2517, 2324, 2402, 2530, 2209, 2327,
      2519, 2389, 2446, 2535, 2406, 2457, 2536, 833, 1011, 585, 1514, 1672, 1043, 1337, 1504, 882, 1091, 1261,
      774, 2489, 2511, 2543, 1225, 1395, 844, 1306, 1473, 929, 1290, 1458, 846, 1542, 1698, 1062, 1023, 1194,
      721, 1207, 1363, 2368, 2536, 2247, 2101, 2550, 1079, 1039, 2550, 1111, 1071, 2523, 2508, 2483, 2517,
      2501, 2475}},
    {{-150, 0, 0, 0, 0, 0},
     1.6F,
     {272, 976, 1561, 2021, 2021, 2078, 2021, 2021, 2078, 348, 1010, 1579, 728, 1230, 1746, 447, 1063, 1615,
      938, 1373, 1831, 1009, 1411, 1854, 166, 211, 108, 377, 431, 209, 311, 362, 171, 235, 282, 149, 1425,
      1697, 2030, 274, 324, 165, 300, 351, 185, 295, 345, 164, 388, 442, 214, 216, 262, 137, 30, 272, 962,
      1314, 932, 679, 1091, 164, 123, 1106, 173, 132, 1746, 1654, 1491, 1693, 1604, 1448}},
    {{0, 50, 0, 0, 0, 0},
     2.2F,
     {1378, 1799, 2366, 2505, 2505, 2518, 2505, 2505, 2518, 1452, 1845, 2373, 1846, 2090, 2437, 1559, 1912,
      2387, 2016, 2204, 2463, 2062, 2231, 2469, 267, 357, 141, 685, 794, 351, 557, 660, 270, 406, 503, 224,
      2304, 2390, 2514, 485, 585, 257, 536, 639, 302, 526, 627, 253, 707, 817, 359, 368, 463, 199, 0, 491,
      1854, 2317, 1736, 1383, 2124, 0, 168, 2151, 6, 192, 2423, 2375, 2295, 2401, 2352, 2270}},
    {{0, -50, 0, 0, 0, 0},
     1.6F,
     {1228, 1634, 2175, 2454, 2454, 2481, 2454, 2454, 2481, 1274, 1669, 2188, 1572, 1881, 2302, 1346, 1722,
      2213, 1736, 2003, 2355, 1787, 2034, 2369, 505, 612, 353, 917, 1007, 632, 807, 902, 537, 661, 762, 468,
      2096, 2250, 2465, 740, 838, 513, 788, 884, 566, 779, 875, 515, 935, 1024, 643, 620, 723, 435, 666, 785,
      1661, 2018, 1595, 1344, 1908, 649, 556, 1922, 667, 575, 2295, 2225, 2108, 2258, 2189, 2074}},
    {{0, 0, -100, 0, 0, 0},
     4.2F,
     {949, 1465, 2074, 2356, 2357, 2386, 2360, 2360, 2389, 1028, 1514, 2093, 1371, 1722, 2174, 1132, 1580,
      2120, 1515, 1816, 2193, 1574, 1850, 2206, 390, 490, 249, 800, 899, 493, 684, 783, 406, 538, 637, 348,
      1876, 2049, 2283, 616, 715, 387, 664, 764, 435, 655, 754, 386, 820, 919, 502, 499, 598, 319, 338, 640,
      1734, 2127, 1625, 1321, 1985, 439, 379, 2004, 459, 399, 1999, 1920, 1785, 2046, 1971, 1844}},
    {{0, 0, 50, 0, 0, 0},
     1.9F,
     {1453, 1829, 2356, 2538, 2537, 2549, 2537, 2537, 2549, 1504, 1864, 2362, 1857, 2101, 2452, 1588, 1921,
      2379, 2039, 2230, 2497, 2085, 2258, 2505, 390, 490, 249, 815, 916, 504, 693, 794, 412, 541, 642, 351,
      2366, 2446, 2550, 622, 723, 392, 673, 774, 442, 663, 763, 392, 836, 936, 514, 501, 601, 321, 356, 655,
      1758, 2177, 1678, 1380, 2023, 456, 396, 2043, 476, 416, 2505, 2461, 2388, 2455, 2405, 2324}},
    {{0, 0, 0, 100, 0, 0},
     3.9F,
     {1323, 1734, 2288, 2480, 2480, 2500, 2480, 2480, 2500, 1381, 1773, 2297, 1720, 1996, 2381, 1468, 1831,
      2316, 1885, 2112, 2418, 1934, 2141, 2428, 548, 680, 363, 1240, 1380, 809, 1109, 1253, 711, 786, 918,
      539, 2206, 2325, 2493, 950, 1087, 638, 992, 1127, 686, 1063, 1208, 680, 1209, 1344, 781, 726, 857, 492,
      858, 1077, 2230, 2236, 1743, 1453, 2538, 760, 707, 2550, 800, 747, 2365, 2306, 2207, 2336, 2277, 2178}},
    {{0, 0, 0, -50, 0, 0},
     1.4F,
     {1274, 1698, 2262, 2480, 2480, 2500, 2480, 2480, 2500, 1335, 1739, 2272, 1690, 1973, 2365, 1426, 1800,
      2293, 1863, 2095, 2406, 1914, 2125, 2417, 272, 343, 176, 633, 716, 372, 512, 591, 288, 408, 488, 258,
      2197, 2318, 2489, 466, 546, 282, 523, 607, 331, 484, 563, 271, 670, 755, 395, 369, 446, 231, 178, 489,
      1460, 2121, 1618, 1314, 1711, 338, 281, 1722, 352, 295, 2358, 2298, 2197, 2327, 2267, 2167}},
    {{0, 0, 0, 0, 50, 0},
     2.1F,
     {1457, 1886, 2469, 2550, 2550, 2549, 2550, 2550, 2549, 1524, 1929, 2478, 1912, 2173, 2547, 1625, 1994,
      2494, 2097, 2294, 2550, 2149, 2324, 2550, 401, 506, 252, 858, 968, 512, 725, 832, 418, 561, 667, 356,
      2433, 2484, 2550, 648, 755, 398, 702, 810, 451, 692, 799, 397, 881, 990, 523, 518, 624, 325, 283, 678,
      1929, 2378, 1828, 1498, 2215, 458, 382, 2237, 480, 406, 2533, 2482, 2397, 2511, 2457, 2368}},
    {{0, 0, 0, 0, -50, 0},
     0.9F,
     {1121, 1588, 2176, 2428, 2428, 2453, 2428, 2428, 2453, 1181, 1626, 2184, 1527, 1845, 2271, 1269, 1682,
      2203, 1701, 1966, 2311, 1754, 1997, 2322, 384, 483, 245, 785, 883, 482, 672, 770, 397, 529, 627, 342,
      2065, 2210, 2411, 605, 704, 379, 653, 751, 427, 644, 742, 378, 804, 902, 491, 490, 589, 313, 312, 616,
      1696, 2059, 1554, 1244, 1951, 425, 365, 1969, 444, 384, 2250, 2183, 2069, 2216, 2149, 2036}},
    {{0, 0, 0, 0, 0, 50},
     0.5F,
     {1347, 1751, 2301, 2481, 2481, 2501, 2481, 2481, 2501, 1402, 1789, 2308, 1729, 2003, 2386, 1486, 1845,
      2325, 1890, 2116, 2421, 1938, 2144, 2430, 475, 593, 308, 918, 1028, 578, 795, 906, 486, 638, 751, 424,
      2207, 2325, 2494, 722, 834, 467, 774, 885, 519, 764, 875, 465, 938, 1048, 587, 595, 709, 391, 445, 731,
      1869, 2209, 1713, 1419, 2168, 524, 464, 2184, 544, 485, 2368, 2308, 2209, 2339, 2280, 2181}},
    {{0, 0, 0, 0, 0, -50},
     3.5F,
     {1191, 1662, 2262, 2479, 2479, 2499, 2479, 2479, 2499, 1261, 1706, 2272, 1654, 1954, 2366, 1364, 1771,
      2293, 1839, 2082, 2407, 1892, 2114, 2417, 126, 257, 0, 660, 772, 242, 518, 629, 101, 332, 442, 45, 2189,
      2313, 2489, 432, 543, 88, 492, 606, 162, 482, 593, 74, 683, 795, 256, 282, 391, 15, 0, 442, 1701, 2147,
      1608, 1271, 1956, 65, 0, 1978, 121, 0, 2355, 2292, 2188, 2324, 2261, 2157}},
    {{70, 20, -60, 40, 15, -10},
     3.1F,
     {1654, 1974, 2446, 2535, 2535, 2541, 2536, 2536, 2541, 1716, 2016, 2453, 2005, 2201, 2492, 1801, 2072,
      2465, 2125, 2281, 2503, 2165, 2304, 2507, 558, 709, 342, 1263, 1429, 755, 1085, 1248, 633, 797, 948,
      512, 2362, 2430, 2531, 945, 1102, 588, 1011, 1169, 653, 1035, 1197, 602, 1268, 1431, 752, 735, 885, 465,
      813, 1076, 2317, 2500, 2057, 1813, 2550, 720, 690, 2550, 761, 729, 2435, 2388, 2311, 2440, 2396, 2323}},
    {{-50, -30, 30, -30, -40, 40},
     2.5F,
     {965, 1433, 1997, 2435, 2436, 2479, 2432, 2433, 2476, 1010, 1463, 2006, 1310, 1669, 2125, 1080, 1511,
      2027, 1488, 1804, 2196, 1543, 1837, 2214, 344, 425, 234, 683, 764, 428, 581, 662, 351, 475, 558, 317,
      1910, 2113, 2384, 534, 616, 343, 581, 664, 387, 557, 638, 336, 708, 789, 443, 439, 521, 292, 367, 535,
      1385, 1770, 1349, 1082, 1621, 414, 336, 1630, 427, 350, 2185, 2106, 1973, 2103, 2026, 1897}},
}};

// A channel as an 8-bit level, whatever the depth.
double level_at(const patchy::PixelBuffer& pixels, std::int32_t x, std::int32_t y, std::size_t channel) {
  if (pixels.format().bit_depth == patchy::BitDepth::UInt8) {
    return static_cast<double>(pixels.pixel(x, y)[channel]);
  }
  std::uint16_t value = 0;
  std::memcpy(&value, pixels.pixel(x, y) + channel * sizeof(value), sizeof(value));
  return static_cast<double>(value) / 257.0;
}

void light_sliders_match_photoshop() {
  auto source = light_test_picture();
  bool all = true;
  for (const auto depth : {patchy::BitDepth::UInt8, patchy::BitDepth::UInt16}) {
    const auto picture = patchy::convert_pixel_buffer_depth(source, depth, patchy::SampleKind::Color);
    for (const auto& entry : kPinned) {
      auto pixels = picture;
      patchy::apply_light_to_pixels(pixels, entry.light);
      double sum = 0.0;
      double change = 0.0;
      for (std::size_t point = 0; point < kPoints.size(); ++point) {
        const auto [x, y] = kPoints[point];
        const auto in = light_test_color(x, y);
        for (std::size_t channel = 0; channel < 3U; ++channel) {
          const auto value = level_at(pixels, x, y, channel);
          const auto expected = static_cast<double>(entry.photoshop[point * 3U + channel]) / 10.0;
          sum += std::abs(value - expected);
          change += std::abs(static_cast<double>(in[channel]) - expected);
        }
      }
      const auto mean = sum / static_cast<double>(entry.photoshop.size());
      change /= static_cast<double>(entry.photoshop.size());
      if (mean > entry.mean || mean > change * 0.4) {
        std::cerr << "light " << entry.light.exposure_hundredths << ' ' << entry.light.contrast << ' '
                  << entry.light.highlights << ' ' << entry.light.shadows << ' ' << entry.light.whites << ' '
                  << entry.light.blacks << ": " << mean << " levels from Photoshop, " << change << " changed\n";
        all = false;
      }
    }
  }
  CHECK(all);
}

// The stages run in Photoshop's order, and each reads the picture the one before it left: settings
// split at a stage give the same result when the first half is applied first, and another one the
// other way round.
void light_stages_run_in_photoshops_order() {
  const auto picture =
      patchy::convert_pixel_buffer_depth(light_test_picture(), patchy::BitDepth::UInt16, patchy::SampleKind::Color);
  struct Split {
    patchy::LightAdjustment first;
    patchy::LightAdjustment second;
  };
  const std::array<Split, 5> splits{{
      {{0, 0, 40, -40, 0, 0}, {60, 0, 0, 0, 0, 0}},  // Highlights and Shadows before Exposure above 0
      {{60, 0, 0, 0, 0, 0}, {0, 0, 0, 0, -60, 0}},   // Exposure above 0 before Whites
      {{0, 0, 0, 0, -60, 0}, {0, 0, 0, 0, 0, 60}},   // Whites before Blacks
      {{0, 0, 0, 0, 0, 60}, {-90, 0, 0, 0, 0, 0}},   // Blacks before Exposure below 0
      {{-90, 0, 0, 0, 0, 0}, {0, 60, 0, 0, 0, 0}},   // Exposure below 0 before Contrast
  }};
  const auto applied = [&picture](const std::vector<patchy::LightAdjustment>& steps) {
    auto pixels = picture;
    for (const auto& step : steps) {
      patchy::apply_light_to_pixels(pixels, step);
    }
    return pixels;
  };
  const auto apart = [](const patchy::PixelBuffer& left, const patchy::PixelBuffer& right) {
    double worst = 0.0;
    for (std::int32_t y = 0; y < kHeight; ++y) {
      for (std::int32_t x = 0; x < kWidth; ++x) {
        for (std::size_t channel = 0; channel < 3U; ++channel) {
          worst = std::max(worst, std::abs(level_at(left, x, y, channel) - level_at(right, x, y, channel)));
        }
      }
    }
    return worst;
  };
  for (const auto& [first, second] : splits) {
    const auto together = applied({{first.exposure_hundredths + second.exposure_hundredths,
                                    first.contrast + second.contrast, first.highlights + second.highlights,
                                    first.shadows + second.shadows, first.whites + second.whites,
                                    first.blacks + second.blacks}});
    const auto in_order = apart(together, applied({first, second}));
    const auto swapped = apart(together, applied({second, first}));
    if (in_order > 1.0 || swapped < 2.0) {
      std::cerr << "order: " << in_order << " in order, " << swapped << " swapped, from "
                << first.exposure_hundredths << ' ' << first.highlights << ' ' << first.whites << ' ' << first.blacks
                << '\n';
    }
    CHECK(in_order <= 1.0);  // the second picture is read from samples of the first
    CHECK(swapped >= 2.0);
  }
}

// Black, white and grays stay in order, a setting of zeros is the picture itself, and values
// outside the sliders are held to them.
void light_keeps_grays_gray_and_in_order() {
  const auto picture = patchy::light_picture_from_pixels(light_test_picture());
  const std::vector<patchy::LightAdjustment> settings{
      {500, 0, 0, 0, 0, 0},  {-500, 0, 0, 0, 0, 0}, {0, 100, 0, 0, 0, 0}, {0, -100, 0, 0, 0, 0},
      {0, 0, 0, 0, 100, 0},  {0, 0, 0, 0, -100, 0}, {0, 0, 0, 0, 0, 100}, {0, 0, 0, 0, 0, -100},
      {0, 0, -100, 100, 0, 0}, {0, 0, 100, -100, 0, 0}, {120, 40, -60, 50, 30, -20}};
  for (const auto& light : settings) {
    const patchy::LightTransfer transfer(light, picture.get());
    int before = -1;
    for (int value = 0; value < 256; ++value) {
      const auto gray = static_cast<std::uint8_t>(value);
      const auto out = transfer.apply({gray, gray, gray}, {0.0F, -2.0F});
      CHECK(std::abs(static_cast<int>(out.red) - static_cast<int>(out.green)) <= 1);
      CHECK(std::abs(static_cast<int>(out.blue) - static_cast<int>(out.green)) <= 1);
      CHECK(static_cast<int>(out.green) >= before);
      before = out.green;
    }
  }
  const auto source = light_test_picture();
  auto unchanged = source;
  patchy::apply_light_to_pixels(unchanged, {});
  CHECK(std::ranges::equal(std::as_const(unchanged).data(), std::as_const(source).data()));
  CHECK((patchy::clamp_light({9000, 400, -400, 101, -101, 7}) ==
         patchy::LightAdjustment{500, 100, -100, 100, -100, 7}));
}

// The picture is summed in integers: backwards, in strips or all at once, it is the same. A row
// of the mask read in pieces is the row read whole.
void light_picture_ignores_order_and_pieces() {
  constexpr std::int32_t kWide = 700;
  constexpr std::int32_t kHigh = 430;
  const auto pixels = light_test_picture(kWide, kHigh);
  const auto add = [&pixels](patchy::LightPictureBuilder& builder, std::int32_t x, std::int32_t y) {
    if (!builder.grid().samples(x) || !builder.grid().samples(y)) {
      return;
    }
    const auto* pixel = pixels.pixel(x, y);
    builder.add(x, y, {pixel[0] / 255.0F, pixel[1] / 255.0F, pixel[2] / 255.0F}, x % 7 == 0 ? 0.25F : 1.0F);
  };
  patchy::LightPictureBuilder forward(kWide, kHigh);
  patchy::LightPictureBuilder backward(kWide, kHigh);
  for (std::int32_t y = 0; y < kHigh; ++y) {
    for (std::int32_t x = 0; x < kWide; ++x) {
      add(forward, x, y);
      add(backward, kWide - 1 - x, kHigh - 1 - y);
    }
  }
  const auto picture = forward.finish();
  const auto other = backward.finish();
  CHECK(*picture == *other);
  CHECK(picture->serial() != other->serial());

  std::vector<patchy::LightMaskAt> whole(static_cast<std::size_t>(kWide));
  std::vector<patchy::LightMaskAt> pieces(static_cast<std::size_t>(kWide));
  const auto same = [](const patchy::LightMaskAt& a, const patchy::LightMaskAt& b) {
    return a.slope == b.slope && a.offset == b.offset;
  };
  bool equal = true;
  for (std::int32_t y = 0; y < kHigh; y += 13) {
    picture->mask_row(0.5, 1.0, y + 0.5, whole);
    for (std::int32_t x = 0, width = 1 + y % 50; x < kWide; x += width) {
      const auto count = std::min(width, kWide - x);
      picture->mask_row(x + 0.5, 1.0, y + 0.5,
                        std::span(pieces).subspan(static_cast<std::size_t>(x), static_cast<std::size_t>(count)));
    }
    equal = equal && std::ranges::equal(whole, pieces, same);
  }
  CHECK(equal);
}

void single_threaded(bool on) {
#if defined(_WIN32)
  _putenv_s("PATCHY_RENDER_SINGLE_THREADED", on ? "1" : "");
#else
  if (on) {
    setenv("PATCHY_RENDER_SINGLE_THREADED", "1", 1);
  } else {
    unsetenv("PATCHY_RENDER_SINGLE_THREADED");
  }
#endif
}

constexpr patchy::LightAdjustment kAllSix{70, 20, -60, 40, 15, -10};

// One thread or many, whole or in strips, every writer: the same bytes as the adjustment on
// the pixels themselves.
void light_layer_renders_alike_everywhere() {
  constexpr std::int32_t kWide = 1900;
  constexpr std::int32_t kHigh = 1300;
  const auto pixels = light_test_picture(kWide, kHigh);
  auto expected = pixels;
  patchy::apply_light_to_pixels(expected, kAllSix);
  const auto render = [&pixels] {
    // A document of its own each time: nothing kept from the render before is found.
    patchy::Document document(kWide, kHigh, patchy::PixelFormat::rgba8());
    document.add_pixel_layer("Picture", pixels);
    document.add_layer(light_layer(document, kAllSix));
    return document;
  };
  const auto document = render();
  const auto flat = patchy::Compositor{}.flatten_rgb8(document);
  CHECK(largest_difference(flat, expected) == 0);
  CHECK(largest_difference(patchy::flatten_document_rgba8(document), expected) == 0);
  single_threaded(true);
  const auto alone = patchy::Compositor{}.flatten_rgb8(render());
  single_threaded(false);
  CHECK(std::ranges::equal(alone.data(), flat.data()));
  CHECK(largest_difference(flat, pixels) > 20);
}

void light_layer_reads_what_lies_below_it() {
  const auto reference = patchy::Compositor{}.flatten_rgb8(light_document(kAllSix));
  // A layer above, a hidden one below and a group around it change nothing.
  {
    auto document = picture_document();
    patchy::Layer hidden(document.allocate_layer_id(), "Hidden",
                         patchy::test::solid_rgba(kWidth, kHeight, 255, 0, 0, 255));
    hidden.set_visible(false);
    document.add_layer(std::move(hidden));
    patchy::Layer group(document.allocate_layer_id(), "Group", patchy::LayerKind::Group);
    group.set_blend_mode(patchy::BlendMode::PassThrough);
    group.add_child(light_layer(document, kAllSix));
    document.add_layer(std::move(group));
    add_box(document, "Above", patchy::test::solid_rgba(20, 20, 0, 255, 0, 255));
    const auto flat = patchy::Compositor{}.flatten_rgb8(document);
    bool same = true;
    for (std::int32_t y = 20; y < kHeight; ++y) {
      same = same && std::equal(flat.pixel(0, y), flat.pixel(0, y) + kWidth * 3, reference.pixel(0, y));
    }
    CHECK(same);
    CHECK(flat.pixel(5, 5)[1] == 255 && flat.pixel(5, 5)[0] == 0);
  }
  // Opacity and a layer mask hold it back; the picture it reads stays whole.
  {
    auto document = light_document(kAllSix);
    auto& layer = document.layers().back();
    layer.set_opacity(0.5F);
    patchy::PixelBuffer mask(kWidth / 2, kHeight, patchy::PixelFormat::gray8());
    mask.clear(255);
    layer.set_mask(patchy::LayerMask{patchy::Rect{0, 0, kWidth / 2, kHeight}, std::move(mask), 0, false});
    const auto flat = patchy::Compositor{}.flatten_rgb8(document);
    int worst = 0;
    for (std::int32_t y = 0; y < kHeight; ++y) {
      for (std::int32_t x = 0; x < kWidth; ++x) {
        const auto in = light_test_color(x, y);
        for (std::size_t channel = 0; channel < 3U; ++channel) {
          const auto plain = std::min(in[channel], 255);
          const auto wanted = x < kWidth / 2 ? (plain + reference.pixel(x, y)[channel]) / 2 : plain;
          worst = std::max(worst, std::abs(wanted - static_cast<int>(flat.pixel(x, y)[channel])));
        }
      }
    }
    CHECK(worst <= 1);
  }
  // Two of them: the upper one reads the picture the lower one made.
  {
    constexpr patchy::LightAdjustment kSecond{-40, 30, 40, -20, 30, 10};
    auto document = light_document(kAllSix);
    document.add_layer(light_layer(document, kSecond, "Second"));
    auto expected = light_test_picture();
    patchy::apply_light_to_pixels(expected, kAllSix);
    patchy::apply_light_to_pixels(expected, kSecond);
    CHECK(largest_difference(patchy::Compositor{}.flatten_rgb8(document), expected) <= 1);
  }
  // Clipped to a layer it changes that layer alone.
  {
    auto document = picture_document();
    add_box(document, "Box", patchy::test::solid_rgba(60, 50, 90, 110, 140, 255));
    auto clipped = light_layer(document, {100, 0, 0, 0, 0, 0});
    clipped.set_clipped(true);
    document.add_layer(std::move(clipped));
    const auto flat = patchy::Compositor{}.flatten_rgb8(document);
    CHECK(flat.pixel(10, 10)[0] > 110 && flat.pixel(10, 10)[1] > 130);
    const auto outside = light_test_color(100, 100);
    CHECK(flat.pixel(100, 100)[0] == outside[0] && flat.pixel(100, 100)[1] == outside[1]);
  }
}

// Painting below asks for a new picture; the layer's own sliders and anything above do not.
// Held pictures are used as they are.
void light_picture_state_follows_the_layers_below() {
  auto document = light_document(kAllSix);
  const auto picture_id = document.layers().front().id();
  const auto light_id = document.layers().back().id();
  const auto state = patchy::light_picture_state(document);
  CHECK(state != 0);
  CHECK(patchy::document_has_light_layer(document));
  auto pictures = patchy::light_pictures(document);
  CHECK(pictures != nullptr && pictures->pictures.size() == 1U && pictures->pictures.front().first == light_id);

  patchy::configure_adjustment_layer(*document.find_layer(light_id), light_settings({0, 0, 30, 0, 0, 0}));
  add_box(document, "Above", patchy::test::solid_rgba(20, 20, 0, 255, 0, 255));
  CHECK(patchy::light_picture_state(document) == state);

  const auto before = patchy::Compositor{}.flatten_rgb8(document);
  {
    auto& pixels = document.find_layer(picture_id)->pixels();
    for (std::int32_t y = 90; y < 150; ++y) {
      for (std::int32_t x = 0; x < 200; ++x) {
        std::fill_n(pixels.pixel(x, y), 3, std::uint8_t{250});
      }
    }
  }
  CHECK(patchy::light_picture_state(document) != state);
  const auto after = patchy::Compositor{}.flatten_rgb8(document);
  auto held = document;
  held.hold_light_pictures(pictures);
  const auto with_held = patchy::Compositor{}.flatten_rgb8(held);
  // The sky was not painted on. It follows the new picture, and with the old one held it stays.
  bool same = true;
  int moved = 0;
  for (std::int32_t y = 25; y < 60; ++y) {
    same = same && std::equal(with_held.pixel(0, y), with_held.pixel(0, y) + kWidth * 3, before.pixel(0, y));
    for (std::int32_t x = 0; x < kWidth; ++x) {
      moved += std::equal(after.pixel(x, y), after.pixel(x, y) + 3, before.pixel(x, y)) ? 0 : 1;
    }
  }
  CHECK(same);
  CHECK(moved > 0);

  // Sliders that read no picture ask for none.
  CHECK(patchy::light_picture_state(light_document({150, 0, 0, 0, 0, 0})) == 0);
  CHECK(patchy::light_pictures(light_document({0, 0, 0, 0, -50, 50})) == nullptr ||
        patchy::light_reads_picture({0, 0, 0, 0, -50, 50}));
}

void light_draws_in_8_and_16_bits_only() {
  const auto document = light_document(kAllSix);
  const auto flat = patchy::Compositor{}.flatten_rgb8(document);
  auto sixteen = document;
  patchy::convert_document_depth(sixteen, patchy::BitDepth::UInt16);
  CHECK(patchy::document_draws_light(sixteen));
  const auto deep = patchy::Compositor{}.flatten_rgba_deep(sixteen);
  CHECK(largest_difference(patchy::convert_pixel_buffer_depth(deep, patchy::BitDepth::UInt8, patchy::SampleKind::Color),
                           flat) <= 1);

  // 32-bit: the layer keeps its settings and changes nothing. Back at 16 it works again.
  auto linear = document;
  patchy::convert_document_depth(linear, patchy::BitDepth::Float32);
  CHECK(!patchy::document_draws_light(linear));
  CHECK(patchy::light_picture_state(linear) == 0);
  const auto kept = patchy::adjustment_settings_from_layer(std::as_const(linear).layers().back());
  CHECK(kept.has_value() && kept->brightness_contrast.light == kAllSix);
  auto bare = picture_document();
  patchy::convert_document_depth(bare, patchy::BitDepth::Float32);
  CHECK(std::ranges::equal(patchy::Compositor{}.flatten_rgba_deep(linear).data(),
                           patchy::Compositor{}.flatten_rgba_deep(bare).data()));
  patchy::convert_document_depth(linear, patchy::BitDepth::UInt16);
  CHECK(largest_difference(
            patchy::convert_pixel_buffer_depth(patchy::Compositor{}.flatten_rgba_deep(linear), patchy::BitDepth::UInt8,
                                               patchy::SampleKind::Color),
            flat) <= 1);
}

// The layer's private settings: a plain Brightness/Contrast layer carries no Light entry, and
// one switched back loses it.
void light_settings_live_in_their_own_entry() {
  auto document = light_document(kAllSix);
  auto& layer = document.layers().back();
  const auto stored = patchy::adjustment_settings_from_layer(std::as_const(layer));
  CHECK(stored.has_value() && patchy::adjustment_is_light(*stored) && stored->brightness_contrast.light == kAllSix);
  patchy::AdjustmentSettings plain;
  plain.kind = patchy::AdjustmentKind::BrightnessContrast;
  plain.brightness_contrast.brightness = 25;
  plain.brightness_contrast.contrast = -10;
  patchy::configure_adjustment_layer(layer, plain);
  const auto back = patchy::adjustment_settings_from_layer(std::as_const(layer));
  CHECK(back.has_value() && !patchy::adjustment_is_light(*back));
  CHECK(back->brightness_contrast == plain.brightness_contrast);
}

const patchy::psd::ReadOptions kKeepDepth{.keep_bit_depth = true};

// Layers made in Patchy, at 8 and 16 bits: they reopen with their settings and render the same.
// The files are left for a check in Photoshop.
void light_layer_reopens_from_psd() {
  std::filesystem::create_directories("test-artifacts");
  for (const auto depth : {patchy::BitDepth::UInt8, patchy::BitDepth::UInt16}) {
    auto document = light_document(kAllSix);
    document.layers().back().set_name("Patchy Light 0.7 20 -60 40 15 -10");
    if (depth == patchy::BitDepth::UInt16) {
      patchy::convert_document_depth(document, depth);
    }
    const auto path = std::filesystem::path("test-artifacts") /
                      (depth == patchy::BitDepth::UInt8 ? "light-894.psd" : "light-894-16.psd");
    patchy::psd::DocumentIo::write_layered_rgb8_file(document, path);
    const auto reopened = patchy::psd::DocumentIo::read_file(path, kKeepDepth);
    CHECK(reopened.color_state().bit_depth == depth);
    const auto settings = patchy::adjustment_settings_from_layer(reopened.layers().back());
    CHECK(settings.has_value() && settings->brightness_contrast.light == kAllSix);
    const auto difference = largest_difference(patchy::Compositor{}.flatten_rgb8(reopened),
                                               patchy::Compositor{}.flatten_rgb8(document));
    if (difference != 0) {
      std::cerr << path.string() << ": " << difference << " levels apart\n";
    }
    CHECK(difference == 0);
  }
}

// Files saved by Photoshop 2027, one Light layer over a picture (local-test-fixtures/light-psd,
// any number). Each opens with an editable layer and comes back three ways for the check in
// Photoshop (docs/photoshop-com.md): untouched, with every slider moved, and with the layer
// replaced by one made here; the first also as a 32-bit file. The merged image in each is Patchy's own render.
void light_photoshop_files_resave_if_available() {
  const auto folder = patchy::test::local_format_fixture_path("light-psd", "");
  patchy::test::skip_unless_exists(folder);
  const auto out = std::filesystem::path("test-artifacts") / "light-psd";
  std::filesystem::create_directories(out);
  int files = 0;
  for (const auto& entry : std::filesystem::directory_iterator(folder)) {
    if (entry.path().extension() != ".psd") {
      continue;
    }
    ++files;
    const auto stem = entry.path().stem().string();
    auto document = patchy::psd::DocumentIo::read_file(entry.path(), kKeepDepth);
    const auto light_id = document.layers().back().id();
    const auto settings = patchy::adjustment_settings_from_layer(std::as_const(document).layers().back());
    CHECK(settings.has_value() && patchy::adjustment_is_light(*settings) &&
          settings->brightness_contrast.light->has_effect());
    patchy::psd::DocumentIo::write_layered_rgb8_file(document, out / (stem + "-untouched.psd"));

    auto made = document;
    made.remove_layer(light_id);
    made.add_layer(light_layer(made, *settings->brightness_contrast.light, "Light made in Patchy"));
    patchy::psd::DocumentIo::write_layered_rgb8_file(made, out / (stem + "-made.psd"));
    CHECK(largest_difference(patchy::Compositor{}.flatten_rgb8(made),
                             patchy::Compositor{}.flatten_rgb8(document)) == 0);

    patchy::configure_adjustment_layer(*document.find_layer(light_id), light_settings({-35, 40, -45, 25, 30, -20}));
    document.find_layer(light_id)->set_name("Light edited in Patchy");
    patchy::psd::DocumentIo::write_layered_rgb8_file(document, out / (stem + "-edited.psd"));

    // Kept in a 32-bit document, where neither program draws it.
    if (files == 1) {
      patchy::convert_document_depth(made, patchy::BitDepth::Float32);
      patchy::psd::DocumentIo::write_layered_rgb8_file(made, out / (stem + "-32-bit.psd"));
    }
  }
  CHECK(files > 0);
}

}  // namespace

std::vector<patchy::test::TestCase> light_adjustment_tests() {
  return {
      {"light_sliders_match_photoshop", light_sliders_match_photoshop},
      {"light_stages_run_in_photoshops_order", light_stages_run_in_photoshops_order},
      {"light_keeps_grays_gray_and_in_order", light_keeps_grays_gray_and_in_order},
      {"light_picture_ignores_order_and_pieces", light_picture_ignores_order_and_pieces},
      {"light_layer_renders_alike_everywhere", light_layer_renders_alike_everywhere},
      {"light_layer_reads_what_lies_below_it", light_layer_reads_what_lies_below_it},
      {"light_picture_state_follows_the_layers_below", light_picture_state_follows_the_layers_below},
      {"light_draws_in_8_and_16_bits_only", light_draws_in_8_and_16_bits_only},
      {"light_settings_live_in_their_own_entry", light_settings_live_in_their_own_entry},
      {"light_layer_reopens_from_psd", light_layer_reopens_from_psd},
      {"light_photoshop_files_resave_if_available", light_photoshop_files_resave_if_available},
  };
}
