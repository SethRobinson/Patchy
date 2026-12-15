#include "test_harness.hpp"
#include <iterator>
#include <vector>

std::vector<patchy::test::TestCase> import_print_resolution_tests_part1();
std::vector<patchy::test::TestCase> import_print_resolution_tests_part2();
std::vector<patchy::test::TestCase> import_print_resolution_tests_part3();
std::vector<patchy::test::TestCase> import_print_resolution_tests_part4();
// Import PDF's Images choice (pdf_image_import_tests.cpp), gathered here so the suite's
// group list needs no new entry.
std::vector<patchy::test::TestCase> pdf_image_import_ui_tests();
// Where the editable PDF import puts text, and the Character panel's Baseline shift field
// (pdf_text_placement_tests.cpp).
std::vector<patchy::test::TestCase> pdf_text_placement_ui_tests();
// What Import PDF's notes and page thumbnails show (pdf_import_notes_tests.cpp, #849, #852).
std::vector<patchy::test::TestCase> pdf_import_notes_ui_tests();

// Keep the original registration order: later tests consume settings and artifacts.
std::vector<patchy::test::TestCase> import_print_resolution_tests() {
  std::vector<patchy::test::TestCase> tests;
  {
    auto part = import_print_resolution_tests_part1();
    tests.insert(tests.end(), std::make_move_iterator(part.begin()), std::make_move_iterator(part.end()));
  }
  {
    auto part = import_print_resolution_tests_part2();
    tests.insert(tests.end(), std::make_move_iterator(part.begin()), std::make_move_iterator(part.end()));
  }
  {
    auto part = import_print_resolution_tests_part3();
    tests.insert(tests.end(), std::make_move_iterator(part.begin()), std::make_move_iterator(part.end()));
  }
  {
    auto part = import_print_resolution_tests_part4();
    tests.insert(tests.end(), std::make_move_iterator(part.begin()), std::make_move_iterator(part.end()));
  }
  {
    auto part = pdf_image_import_ui_tests();
    tests.insert(tests.end(), std::make_move_iterator(part.begin()), std::make_move_iterator(part.end()));
  }
  {
    auto part = pdf_text_placement_ui_tests();
    tests.insert(tests.end(), std::make_move_iterator(part.begin()), std::make_move_iterator(part.end()));
  }
  {
    auto part = pdf_import_notes_ui_tests();
    tests.insert(tests.end(), std::make_move_iterator(part.begin()), std::make_move_iterator(part.end()));
  }
  return tests;
}
