#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <iostream>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#ifndef __EMSCRIPTEN__
#include <thread>
#endif

#include "unicode_path_names.hpp"

namespace patchy::test {

using TestFn = std::function<void()>;

struct TestCase {
  std::string name;
  TestFn run;
};

// Why a test skipped, for the [SUMMARY] split (docs/testing-skips.md). `fixture` is an
// absent untracked input (local-test-fixtures, staged models or plug-ins); PATCHY_REQUIRE_FIXTURES=1
// fails those instead. `platform` is the host (OS, window system, installed fonts, codecs);
// `feature` is a build without the feature.
enum class SkipKind { fixture, platform, feature, other };

inline const char* skip_kind_name(SkipKind kind) {
  switch (kind) {
    case SkipKind::fixture:
      return "fixture";
    case SkipKind::platform:
      return "platform";
    case SkipKind::feature:
      return "feature";
    case SkipKind::other:
      break;
  }
  return "other";
}

// The class of a plain skip(reason), from the wording the suites use. Tests that know
// better pass the kind to skip(kind, reason).
inline SkipKind classify_skip_reason(std::string_view reason) {
  std::string text(reason);
  for (auto& character : text) {
    if (character >= 'A' && character <= 'Z') {
      character = static_cast<char>(character - 'A' + 'a');
    }
  }
  const auto has = [&text](std::initializer_list<std::string_view> needles) {
    for (const auto needle : needles) {
      if (text.find(needle) != std::string::npos) {
        return true;
      }
    }
    return false;
  };
  if (has({"local-test-fixtures", "optional fixture", "fixture missing", "fixture font missing", "not staged",
           "fetch-test-plugins"})) {
    return SkipKind::fixture;
  }
  if (has({"build without", "this build", "build includes", "qt build", "not built", "patchy_enable"})) {
    return SkipKind::feature;
  }
  if (has({"windows", "macos", "linux", "unix", "wayland", "flatpak", "directwrite", "fontconfig", "platform",
           "64-bit", "interactive desktop", "codec", "decoder", "symlink", "font", "face", "installed", "registered",
           "this machine", "this host", "arial", "verdana", "helvetica", "calibri"})) {
    return SkipKind::platform;
  }
  return SkipKind::other;
}

// Thrown by skip(). Deliberately not a std::exception, so a test's own
// catch (const std::exception&) cannot swallow it.
struct TestSkipped {
  std::string reason;
  SkipKind kind = SkipKind::other;
};

// Ends the running test as skipped: the runner prints "[SKIP] <name>: <reason>" instead
// of [PASS], because the test checked nothing. For an absent optional input (an untracked
// local fixture, a font the machine lacks, a platform or build without the feature), never
// to hide a failure. A test that checked part of its work before running out of inputs
// passes instead.
[[noreturn]] inline void skip(SkipKind kind, std::string reason) {
  throw TestSkipped{std::move(reason), kind};
}

[[noreturn]] inline void skip(std::string reason) {
  const auto kind = classify_skip_reason(reason);
  throw TestSkipped{std::move(reason), kind};
}

// A fixture path for a skip reason: from its test-fixtures or local-test-fixtures folder
// on, so the line does not carry the checkout's location.
inline std::string fixture_display_path(const std::filesystem::path& path) {
  std::filesystem::path shown;
  bool found = false;
  for (const auto& part : path) {
    found = found || part == "local-test-fixtures" || part == "test-fixtures";
    if (found) {
      shown /= part;
    }
  }
  const auto text = (found ? shown : path).generic_u8string();
  return std::string(text.begin(), text.end());
}

// An environment variable's value, empty when unset (MSVC deprecates std::getenv).
inline std::string environment_value(const char* name) {
#ifdef _MSC_VER
  char* buffer = nullptr;
  std::size_t length = 0;
  std::string value;
  if (_dupenv_s(&buffer, &length, name) == 0 && buffer != nullptr) {
    value = buffer;
  }
  std::free(buffer);
  return value;
#else
  const char* value = std::getenv(name);
  return value != nullptr ? std::string(value) : std::string();
#endif
}

// PATCHY_REQUIRE_FIXTURES=1: a machine that is meant to hold every local fixture (the
// release box) fails a fixture skip instead of passing over it.
inline bool fixtures_required() {
  const auto value = environment_value("PATCHY_REQUIRE_FIXTURES");
  return !value.empty() && value != "0";
}

// Skips the test unless the optional fixture at `path` exists (fails it under
// PATCHY_REQUIRE_FIXTURES=1).
inline void skip_unless_exists(const std::filesystem::path& path) {
  if (!std::filesystem::exists(path)) {
    if (fixtures_required()) {
      throw std::runtime_error("required fixture missing (PATCHY_REQUIRE_FIXTURES=1): " + fixture_display_path(path));
    }
    skip(SkipKind::fixture, "optional fixture missing: " + fixture_display_path(path));
  }
}

inline void check(bool condition, const char* expression, const char* file, int line) {
  if (!condition) {
    throw std::runtime_error(std::string(file) + ":" + std::to_string(line) + " check failed: " + expression);
  }
}

// Failures recorded without throwing, for code that runs inside Qt's event dispatch
// (a capture inside run_non_modal_dialog, a driver lambda): an exception there aborts
// the process on macOS. The runner fails the test with these messages once it returns.
inline std::vector<std::string>& deferred_failures() {
  static std::vector<std::string> failures;
  return failures;
}

inline void report_failure(std::string message) {
  deferred_failures().push_back(std::move(message));
}

// Defined in test_harness.cpp: it is the one place the harness needs <windows.h>, which
// would otherwise ride into every test translation unit.
void suppress_crash_dialogs() noexcept;

// CPU time the calling thread has used, in milliseconds, or a negative value where the platform
// cannot tell. Timing checks use it to tell work on a thread from time the thread spent waiting:
// a host that does not schedule the GUI thread for 150 ms stalls wall time but adds no CPU time.
// Windows counts it in 15.625 ms clock ticks, so a short span reads up to one tick high or low.
double current_thread_cpu_ms() noexcept;

// True when Windows lifts MAX_PATH for this process: its manifest declares longPathAware and
// the LongPathsEnabled policy is on (ntdll's RtlAreLongPathsEnabled). False on other platforms
// and when Windows cannot tell.
bool process_is_long_path_aware() noexcept;

// Exit code of a run a test timeout ended (the same value as coreutils `timeout`).
inline constexpr int kTestTimeoutExitCode = 124;

// The per-test limit in seconds: PATCHY_TEST_TIMEOUT_SECONDS when set (0 turns the
// watchdog off), else `fallback`. Debug builds get four times the fallback.
inline long long test_timeout_seconds(long long fallback) {
  if (const auto text = environment_value("PATCHY_TEST_TIMEOUT_SECONDS"); !text.empty()) {
    char* end = nullptr;
    const long long value = std::strtoll(text.c_str(), &end, 10);
    if (end != text.c_str() && value >= 0) {
      return value;
    }
  }
#ifndef NDEBUG
  fallback *= 4;
#endif
  return fallback;
}

// The wall-clock limit a test may assert: a hang guard, never a performance bound
// (docs/testing.md, "Failure and lifetime traps"). Throughput budgets live in
// patchy_perf_tests (its "toolbudgets" scenario holds the core tool strokes).
inline constexpr long long kWallClockBackstopMs = 120000;

// PATCHY_TEST_TIME_SCALE (a positive number; default 1, and 4 in Debug builds) multiplies
// time_budget_ms. Only the throughput budgets that predate scripts/lint-test-sources.py use
// it: new tests assert structure and keep minutes as the backstop (docs/testing.md).
inline double test_time_scale() {
  if (const auto text = environment_value("PATCHY_TEST_TIME_SCALE"); !text.empty()) {
    char* end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (end != text.c_str() && value > 0.0) {
      return value;
    }
  }
#ifndef NDEBUG
  return 4.0;
#else
  return 1.0;
#endif
}

inline long long time_budget_ms(double budget_ms) {
  return static_cast<long long>(budget_ms * test_time_scale() + 0.5);
}

// Fails a test that runs past its limit instead of letting the run hang (a modal
// dialog nobody answers sat for an hour on a build machine, October 2026). A thread
// waits on a deadline the runner arms per test; on expiry it prints a [FAIL] line
// naming the test, runs `report` for extra context, and ends the process at once
// with kTestTimeoutExitCode: the stuck test owns the main thread, so nothing could
// unwind it. `report` runs on the watchdog thread and must not touch GUI objects
// directly. Off under Emscripten (no threads there) and when the limit is 0.
class TestWatchdog {
public:
  using Report = std::function<void()>;

  TestWatchdog(long long limit_seconds, Report report = {}) : limit_seconds_(limit_seconds), report_(std::move(report)) {
#ifndef __EMSCRIPTEN__
    if (limit_seconds_ > 0) {
      thread_ = std::thread([this] { watch(); });
    }
#endif
  }

  ~TestWatchdog() {
#ifndef __EMSCRIPTEN__
    {
      std::lock_guard lock(mutex_);
      stopping_ = true;
    }
    changed_.notify_all();
    if (thread_.joinable()) {
      thread_.join();
    }
#endif
  }

  TestWatchdog(const TestWatchdog&) = delete;
  TestWatchdog& operator=(const TestWatchdog&) = delete;

  void begin(const std::string& name) {
    {
      std::lock_guard lock(mutex_);
      name_ = name;
      deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(limit_seconds_);
      armed_ = true;
    }
    changed_.notify_all();
  }

  void end() {
    {
      std::lock_guard lock(mutex_);
      armed_ = false;
    }
    changed_.notify_all();
  }

private:
#ifndef __EMSCRIPTEN__
  void watch() {
    std::unique_lock lock(mutex_);
    while (!stopping_) {
      if (!armed_) {
        changed_.wait(lock);
        continue;
      }
      const auto deadline = deadline_;
      if (changed_.wait_until(lock, deadline) != std::cv_status::timeout || !armed_ || deadline_ != deadline) {
        continue;
      }
      const auto name = name_;
      lock.unlock();
      std::fprintf(stderr, "[FAIL] %s: timed out after %lld s (PATCHY_TEST_TIMEOUT_SECONDS; 0 disables)\n",
                   name.c_str(), limit_seconds_);
      std::fflush(stderr);
      if (report_) {
        report_();
      }
      std::fflush(stdout);
      std::fflush(stderr);
      std::_Exit(kTestTimeoutExitCode);
    }
  }

  std::thread thread_;
  // Only the watcher thread reads it; wasm runs no watcher.
  bool stopping_ = false;
#endif
  long long limit_seconds_;
  Report report_;
  std::mutex mutex_;
  std::condition_variable changed_;
  std::chrono::steady_clock::time_point deadline_{};
  std::string name_;
  bool armed_ = false;
};

// Exit code of a run whose command line is wrong or whose filter selects no test.
inline constexpr int kTestUsageExitCode = 2;

// Working folder depth (docs/testing.md#working-folder-depth). A process that is not long-path
// aware cannot use a file path of MAX_PATH (260) UTF-16 code units or more, the NUL included.
// Every path a test writes below its working folder is relative to it, so the folder's own
// length decides whether the longest fits; past the limit a write fails with nothing but
// "Could not open ... for writing", or a message box nobody answers.
inline constexpr std::size_t kWindowsMaxPathCharacters = 259;
// The longest path either suite creates below its working folder, temporaries included. Full
// runs of both suites in November 2026 measured 156: a Recent-thumbnail cache file and a saved
// adjustment preset below test-artifacts, each 120 characters, while their atomic-write temporary
// with a 5-digit pid exists. 157 allows a 6-digit pid. check_test_artifact_path_lengths keeps it
// honest.
inline constexpr std::size_t kLongestTestRelativePath = 157;
// What a writer's temporary adds to its target's name: the atomic writer's
// ".<pid>-<attempt>-<16 hex digits>.patchy-tmp" (src/support/atomic_file_write.cpp) with a
// 6-digit pid and a 1-digit attempt. QSaveFile's ".XXXXXX" is shorter.
inline constexpr std::size_t kTemporaryNameGrowth = 37;

struct WorkingFolderDepth {
  std::size_t folder_length = 0;
  // The longest working folder whose paths all fit.
  std::size_t deepest_allowed = 0;
  bool fits = true;
  [[nodiscard]] std::size_t excess() const { return fits ? 0 : folder_length - deepest_allowed; }
};

// The decision alone: a test's path is the folder, one separator and the relative path.
inline WorkingFolderDepth working_folder_depth(std::size_t folder_length,
                                               std::size_t longest_relative = kLongestTestRelativePath,
                                               std::size_t limit = kWindowsMaxPathCharacters) {
  WorkingFolderDepth depth;
  depth.folder_length = folder_length;
  depth.deepest_allowed = limit > longest_relative + 1 ? limit - longest_relative - 1 : 0;
  depth.fits = folder_length <= depth.deepest_allowed;
  return depth;
}

inline std::string working_folder_depth_message(const std::string& folder, const WorkingFolderDepth& depth,
                                                std::size_t longest_relative = kLongestTestRelativePath) {
  const auto number = [](std::size_t value) { return std::to_string(value); };
  std::string text;
  text += "[FAIL] working folder too deep: this run would write paths past the Windows path limit\n";
  text += "  working folder:  " + folder + "\n";
  text += "  its length:      " + number(depth.folder_length) + " characters\n";
  text += "  limit:           " + number(depth.deepest_allowed) + " characters (the suite writes paths up to " +
          number(longest_relative) + " characters below its working folder, and a whole path must stay under " +
          number(kWindowsMaxPathCharacters + 1) + ")\n";
  text += "  too deep by:     " + number(depth.excess()) + " characters\n";
  text += "  what to do:      run from a shallower checkout or build folder: a shorter path to the build\n";
  text += "                   directory, or a checkout or worktree nearer the drive root\n";
  text += "  Nothing ran (exit " + std::to_string(kTestUsageExitCode) + ").\n";
  return text;
}

// First thing in each suite's main, before anything is written. `--path-headroom` as the only
// argument prints what scripts\run-ui-suite-sharded.ps1 checks its shard folders against
// ("longest-relative-path N", "path-limit N", "long-path-aware 0|1") and exits 0. Otherwise, on
// Windows unless the process is long-path aware, a working folder too deep for the suite's
// paths prints the message above on stderr and exits kTestUsageExitCode. Empty: run the suite.
inline std::optional<int> working_folder_startup_check(int argc, char** argv) {
  if (argc == 2 && argv[1] != nullptr && std::string_view(argv[1]) == "--path-headroom") {
    std::cout << "longest-relative-path " << kLongestTestRelativePath << "\npath-limit " << kWindowsMaxPathCharacters
              << "\nlong-path-aware " << (process_is_long_path_aware() ? 1 : 0) << std::endl;
    return 0;
  }
#ifdef _WIN32
  if (process_is_long_path_aware()) {
    return std::nullopt;
  }
  std::error_code error;
  const auto folder = std::filesystem::current_path(error);
  if (error) {
    return std::nullopt;
  }
  const auto depth = working_folder_depth(folder.native().size());
  if (depth.fits) {
    return std::nullopt;
  }
  const auto shown = folder.u8string();
  std::cerr << working_folder_depth_message(std::string(shown.begin(), shown.end()), depth) << std::flush;
  return kTestUsageExitCode;
#else
  return std::nullopt;
#endif
}

struct LongestPath {
  std::filesystem::path path;
  // In the platform's path units: UTF-16 code units on Windows.
  std::size_t length = 0;
};

// The longest file path under `root`, spelled as the walk spells it (relative when `root` is),
// each file's length plus `extra(path)`. Directory links are not followed.
template <typename Extra>
LongestPath longest_file_path_under(const std::filesystem::path& root, Extra extra) {
  LongestPath longest;
  std::error_code error;
  std::filesystem::recursive_directory_iterator it(root, std::filesystem::directory_options::skip_permission_denied,
                                                   error);
  for (const std::filesystem::recursive_directory_iterator end; !error && it != end; it.increment(error)) {
    std::error_code type_error;
    if (it->is_directory(type_error)) {
      continue;
    }
    if (const auto length = it->path().native().size() + extra(it->path()); length > longest.length) {
      longest = {it->path(), length};
    }
  }
  return longest;
}

inline LongestPath longest_file_path_under(const std::filesystem::path& root) {
  return longest_file_path_under(root, [](const std::filesystem::path&) { return std::size_t{0}; });
}

// True for a file the Unicode path tests wrote: below their folder, or named with one of their
// stems. They write through atomic temporaries, so their names exist kTemporaryNameGrowth longer
// while they are written.
inline bool is_unicode_path_test_file(const std::filesystem::path& path) {
  const auto text = path.u8string();
  const auto holds = [&text](std::u8string_view part) { return text.find(part) != std::u8string::npos; };
  if (holds(kUnicodeDirName) || holds(kUnicodeCombinedStem)) {
    return true;
  }
  for (const auto stem : kUnicodePathStems) {
    if (holds(stem)) {
      return true;
    }
  }
  return false;
}

// Keeps kLongestTestRelativePath honest at the end of a run (Windows only, where the limit
// applies): every file left in the working folder's test-artifacts must fit it, a Unicode path
// test's file with its write temporary's kTemporaryNameGrowth added. False, with a [FAIL] line on
// stderr naming the file and the number to raise the constant to.
inline bool check_test_artifact_path_lengths() {
#ifdef _WIN32
  const auto longest = longest_file_path_under("test-artifacts", [](const std::filesystem::path& path) {
    return is_unicode_path_test_file(path) ? kTemporaryNameGrowth : std::size_t{0};
  });
  if (longest.length <= kLongestTestRelativePath) {
    return true;
  }
  const auto shown = longest.path.u8string();
  std::cerr << "[FAIL] harness: " << std::string(shown.begin(), shown.end()) << " needs " << longest.length
            << " characters below the working folder (a Unicode path test's file counts its write temporary)"
            << ", past kLongestTestRelativePath (" << kLongestTestRelativePath
            << ") in tests/test_harness.hpp: raise it to at least " << longest.length
            << " so the startup depth check covers the suite's paths (docs/testing.md#working-folder-depth)"
            << std::endl;
  return false;
#else
  return true;
#endif
}

struct TestSuiteOptions {
  // Used when the command line names no filter (the UI suite's PATCHY_UI_TEST_FILTER).
  std::string default_filter;
  long long timeout_seconds = 300;
  TestWatchdog::Report timeout_report;
  // Runs before and after every test (the UI suite's window and settings cleanup).
  std::function<void()> around_each;
  // Names test-artifacts/skipped-<suite_name>.txt; empty takes argv[0]'s stem.
  std::string suite_name;
  // A suite's own runs: after the tests, check_test_artifact_path_lengths (a failure exits 1).
  bool check_artifact_path_lengths = false;
};

struct SkippedTestRecord {
  std::string name;
  std::string reason;
};

// Writes test-artifacts/skipped-<suite>.txt (under the working directory): one
// "<test name>\t<reason>" line per skipped test, sorted by name, empty when nothing
// skipped. The release verifiers diff these names against an expected list per host
// (docs/testing-skips.md); the file is a valid expected list as it stands.
inline void write_skipped_tests_file(const std::string& suite, std::vector<SkippedTestRecord> records) {
  std::sort(records.begin(), records.end(),
            [](const SkippedTestRecord& left, const SkippedTestRecord& right) { return left.name < right.name; });
  std::error_code error;
  const auto folder = std::filesystem::current_path(error) / "test-artifacts";
  std::filesystem::create_directories(folder, error);
  const auto path = folder / ("skipped-" + suite + ".txt");
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  for (const auto& record : records) {
    std::string reason = record.reason;
    for (auto& character : reason) {
      if (character == '\n' || character == '\r' || character == '\t') {
        character = ' ';
      }
    }
    out << record.name << '\t' << reason << '\n';
  }
  if (!out) {
    std::cout << "  note: could not write test-artifacts/skipped-" << suite << ".txt\n";
  }
}

struct TestTiming {
  std::string name;
  double seconds = 0.0;
  std::string result;  // pass, fail, skip, or timeout
};

// Per-test wall times for test-artifacts/timings-<suite>.tsv (docs/testing.md, "Running and
// filtering"): a "test\tseconds\tresult" header, then one row per test. Rows are appended and
// flushed as each test ends, so a killed run leaves the finished tests in run order; the
// watchdog adds the stuck test as "timeout" before it ends the process. finish() rewrites the
// file sorted slowest first. An empty suite name keeps the times in memory only. The mutex
// covers the one cross-thread case: the watchdog thread recording a timeout.
class TestTimingLog {
public:
  explicit TestTimingLog(const std::string& suite) {
    if (suite.empty()) {
      return;
    }
    std::error_code error;
    const auto folder = std::filesystem::current_path(error) / "test-artifacts";
    std::filesystem::create_directories(folder, error);
    path_ = folder / ("timings-" + suite + ".tsv");
    display_name_ = "test-artifacts/timings-" + suite + ".tsv";
    out_.open(path_, std::ios::binary | std::ios::trunc);
    write_header(out_);
    out_.flush();
  }

  TestTimingLog(const TestTimingLog&) = delete;
  TestTimingLog& operator=(const TestTimingLog&) = delete;

  void begin(const std::string& name) {
    std::lock_guard lock(mutex_);
    current_ = name;
    started_ = std::chrono::steady_clock::now();
    running_ = true;
  }

  // Ends the test begin() started with `result` (pass, fail or skip).
  void end(const char* result) {
    std::lock_guard lock(mutex_);
    const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - started_;
    append(TestTiming{current_, elapsed.count(), result});
    running_ = false;
  }

  // The watchdog's path: records the running test as "timeout" while its thread is stuck.
  void record_timeout() {
    std::lock_guard lock(mutex_);
    if (running_) {
      const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - started_;
      append(TestTiming{current_, elapsed.count(), "timeout"});
      running_ = false;
    }
  }

  void record(TestTiming timing) {
    std::lock_guard lock(mutex_);
    append(std::move(timing));
  }

  // Rewrites the file slowest first (ties by name) and returns the sorted times.
  std::vector<TestTiming> finish() {
    std::lock_guard lock(mutex_);
    auto sorted = timings_;
    std::stable_sort(sorted.begin(), sorted.end(), [](const TestTiming& left, const TestTiming& right) {
      return left.seconds != right.seconds ? left.seconds > right.seconds : left.name < right.name;
    });
    if (!path_.empty()) {
      out_.close();
      std::ofstream out(path_, std::ios::binary | std::ios::trunc);
      write_header(out);
      for (const auto& timing : sorted) {
        write_row(out, timing);
      }
      if (!out) {
        std::cout << "  note: could not write " << display_name_ << "\n";
      }
    }
    return sorted;
  }

  // "name 12.3 s, other 4.0 s" for the first `count` of `sorted`.
  static std::string slowest_text(const std::vector<TestTiming>& sorted, std::size_t count) {
    std::string text;
    for (std::size_t index = 0; index < sorted.size() && index < count; ++index) {
      char seconds[32] = {};
      std::snprintf(seconds, sizeof(seconds), "%.1f", sorted[index].seconds);
      text += (text.empty() ? "" : ", ") + sorted[index].name + " " + seconds + " s";
    }
    return text;
  }

private:
  static void write_header(std::ostream& out) { out << "test\tseconds\tresult\n"; }

  static void write_row(std::ostream& out, const TestTiming& timing) {
    char seconds[32] = {};
    std::snprintf(seconds, sizeof(seconds), "%.3f", timing.seconds);
    out << timing.name << '\t' << seconds << '\t' << timing.result << '\n';
  }

  void append(TestTiming timing) {
    if (out_.is_open()) {
      write_row(out_, timing);
      out_.flush();
    }
    timings_.push_back(std::move(timing));
  }

  std::filesystem::path path_;
  std::string display_name_;
  std::ofstream out_;
  std::mutex mutex_;
  std::vector<TestTiming> timings_;
  std::string current_;
  std::chrono::steady_clock::time_point started_{};
  bool running_ = false;
};

inline void print_test_suite_usage(const char* program) {
  std::cerr << "usage: " << (program != nullptr ? program : "tests")
            << " [--list] [--exact] [filter | --filter-file <path>]\n"
            << "  filter         comma-separated name substrings; a test runs when its name contains any of them\n"
            << "  --exact        each filter item is a whole test name instead of a substring\n"
            << "  --filter-file  one whole test name per line (blank lines and # lines ignored)\n"
            << "  --list         print the selected test names instead of running them\n"
            << "Tests run in registration order. A filter item or file line that selects no test fails the run (exit "
            << kTestUsageExitCode << ").\n";
}

// The names in a --filter-file: one whole test name per line, surrounding spaces and a CR
// trimmed, blank lines and lines starting with # left out. False when the file cannot be read.
inline bool read_test_filter_file(const std::filesystem::path& path, std::vector<std::string>& names) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    return false;
  }
  for (std::string line; std::getline(in, line);) {
    const auto first = line.find_first_not_of(" \t\r");
    if (first == std::string::npos || line[first] == '#') {
      continue;
    }
    const auto last = line.find_last_not_of(" \t\r");
    names.push_back(line.substr(first, last - first + 1));
  }
  return true;
}

// The runner loop shared by patchy_core_tests (native and wasm) and patchy_ui_visual_tests.
// Prints [PASS] on stdout, [FAIL] on stderr, [SKIP] for skip(), and a closing [SUMMARY]
// line whose skip count is split by SkipKind; then writes test-artifacts/skipped-<suite>.txt.
// A test that recorded a failure (report_failure) and then skipped fails; under
// PATCHY_REQUIRE_FIXTURES=1 a fixture skip fails too. Returns 0 when nothing failed (skips
// included), 1 when a test failed, and kTestUsageExitCode for a bad command line or a filter
// item that selects no test.
inline int run_test_suite(const std::vector<TestCase>& tests, int argc, char** argv,
                          const TestSuiteOptions& options) {
  bool list = false;
  bool exact = false;
  bool have_filter = false;
  bool have_filter_file = false;
  std::string filter_file;
  std::string filter = options.default_filter;
  for (int index = 1; index < argc; ++index) {
    const std::string_view argument = argv[index] != nullptr ? argv[index] : "";
    if (argument == "--list") {
      list = true;
    } else if (argument == "--exact") {
      exact = true;
    } else if (argument == "--help" || argument == "-h") {
      print_test_suite_usage(argv[0]);
      return 0;
    } else if (argument == "--filter-file") {
      if (have_filter_file || index + 1 >= argc || argv[index + 1] == nullptr) {
        std::cerr << "[FAIL] command line: --filter-file needs one file path\n";
        print_test_suite_usage(argv[0]);
        return kTestUsageExitCode;
      }
      filter_file = argv[++index];
      have_filter_file = true;
    } else if (argument.starts_with("--") || have_filter) {
      std::cerr << "[FAIL] command line: unexpected argument \"" << argument << "\"\n";
      print_test_suite_usage(argv[0]);
      return kTestUsageExitCode;
    } else {
      filter = std::string(argument);
      have_filter = true;
    }
  }

  std::vector<std::string> items;
  if (have_filter_file) {
    // A file of whole names replaces the filter (the environment's default too); both on one
    // command line would leave it unclear which selection ran.
    if (have_filter) {
      std::cerr << "[FAIL] command line: --filter-file cannot be combined with a filter\n";
      return kTestUsageExitCode;
    }
    if (!read_test_filter_file(filter_file, items)) {
      std::cerr << "[FAIL] command line: cannot read the filter file \"" << filter_file << "\"\n";
      return kTestUsageExitCode;
    }
    if (items.empty()) {
      std::cerr << "[FAIL] command line: the filter file \"" << filter_file << "\" names no test\n";
      return kTestUsageExitCode;
    }
    exact = true;
  } else {
    for (std::size_t start = 0; start <= filter.size();) {
      const auto comma = filter.find(',', start);
      const auto end = comma == std::string::npos ? filter.size() : comma;
      if (end > start) {
        items.push_back(filter.substr(start, end - start));
      }
      if (comma == std::string::npos) {
        break;
      }
      start = comma + 1;
    }
  }
  if (exact && items.empty()) {
    std::cerr << "[FAIL] command line: --exact needs a filter naming the tests\n";
    return kTestUsageExitCode;
  }

  std::vector<const TestCase*> selected;
  std::vector<bool> item_used(items.size(), false);
  for (const auto& test : tests) {
    bool chosen = items.empty();
    for (std::size_t item = 0; item < items.size(); ++item) {
      if (exact ? test.name == items[item] : test.name.find(items[item]) != std::string::npos) {
        item_used[item] = true;
        chosen = true;
      }
    }
    if (chosen) {
      selected.push_back(&test);
    }
  }
  // A filter that selects nothing used to run nothing and exit 0, which reads as a pass.
  bool unmatched = false;
  for (std::size_t item = 0; item < items.size(); ++item) {
    if (!item_used[item]) {
      std::cerr << "[FAIL] filter: " << (exact ? "no test is named \"" : "no test name contains \"") << items[item]
                << "\" (--list prints the test names)\n";
      unmatched = true;
    }
  }
  if (unmatched) {
    return kTestUsageExitCode;
  }

  if (list) {
    for (const auto* test : selected) {
      std::cout << test->name << '\n';
    }
    std::cout.flush();
    return 0;
  }

  std::size_t passed = 0;
  std::vector<SkippedTestRecord> skipped;
  std::array<std::size_t, 4> skipped_by_kind{};
  std::vector<std::string> failed;
  const bool require_fixtures = fixtures_required();
  std::string suite = options.suite_name;
  if (suite.empty() && argc > 0 && argv[0] != nullptr) {
    suite = std::filesystem::path(argv[0]).stem().string();
  }
  // Declared before the watchdog, which records into it from its own thread.
  TestTimingLog timing(suite);
  const auto started = std::chrono::steady_clock::now();
  TestWatchdog watchdog(options.timeout_seconds, [&timing, &options] {
    timing.record_timeout();
    if (options.timeout_report) {
      options.timeout_report();
    }
  });
  for (const auto* test : selected) {
    watchdog.begin(test->name);
    timing.begin(test->name);
    const char* result = "pass";
    if (options.around_each) {
      options.around_each();
    }
    // Flushed per test so the log shows how far a run got if it is killed.
    deferred_failures().clear();
    try {
      test->run();
      if (deferred_failures().empty()) {
        ++passed;
        std::cout << "[PASS] " << test->name << std::endl;
      } else {
        result = "fail";
        failed.push_back(test->name);
        for (const auto& message : deferred_failures()) {
          std::cerr << "[FAIL] " << test->name << ": " << message << std::endl;
        }
      }
    } catch (const TestSkipped& skipped_test) {
      result = "fail";
      if (!deferred_failures().empty()) {
        // A skip after a recorded failure must not hide it: the test checked something and
        // it failed.
        failed.push_back(test->name);
        for (const auto& message : deferred_failures()) {
          std::cerr << "[FAIL] " << test->name << ": " << message << std::endl;
        }
        std::cerr << "  then skipped: " << skipped_test.reason << std::endl;
      } else if (require_fixtures && skipped_test.kind == SkipKind::fixture) {
        failed.push_back(test->name);
        std::cerr << "[FAIL] " << test->name << ": required fixture missing (PATCHY_REQUIRE_FIXTURES=1): "
                  << skipped_test.reason << std::endl;
      } else {
        result = "skip";
        skipped.push_back({test->name, skipped_test.reason});
        ++skipped_by_kind[static_cast<std::size_t>(skipped_test.kind)];
        std::cout << "[SKIP] " << test->name << ": " << skipped_test.reason << std::endl;
      }
    } catch (const std::exception& error) {
      result = "fail";
      failed.push_back(test->name);
      std::cerr << "[FAIL] " << test->name << ": " << error.what() << std::endl;
      for (const auto& message : deferred_failures()) {
        std::cerr << "[FAIL] " << test->name << ": " << message << std::endl;
      }
    }
    deferred_failures().clear();
    if (options.around_each) {
      options.around_each();
    }
    watchdog.end();
    timing.end(result);
  }
  const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - started;

  char seconds[32] = {};
  std::snprintf(seconds, sizeof(seconds), "%.1f", elapsed.count());
  // The skip split: "skipped 7 (fixture 3, platform 2, feature 1, other 1)", zero classes left out.
  std::string skip_classes;
  for (std::size_t kind = 0; kind < skipped_by_kind.size(); ++kind) {
    if (skipped_by_kind[kind] != 0) {
      skip_classes += (skip_classes.empty() ? " (" : ", ");
      skip_classes += std::string(skip_kind_name(static_cast<SkipKind>(kind))) + " " +
                      std::to_string(skipped_by_kind[kind]);
    }
  }
  if (!skip_classes.empty()) {
    skip_classes += ")";
  }
  std::cout << "[SUMMARY] executed " << selected.size() << ", passed " << passed << ", failed " << failed.size()
            << ", skipped " << skipped.size() << skip_classes << " in " << seconds << " s" << std::endl;
  // Untagged, like the "  failed:" lines: the desk and other parsers keep a suite's last
  // [SUMMARY] line, which must stay the counts line above, byte for byte.
  if (const auto slowest = TestTimingLog::slowest_text(timing.finish(), 5); !slowest.empty()) {
    std::cout << "  slowest: " << slowest << std::endl;
  }
  if (!suite.empty()) {
    write_skipped_tests_file(suite, skipped);
  }
  if (!selected.empty() && passed == 0 && failed.empty()) {
    std::cout << "[SUMMARY] every selected test skipped: nothing was checked" << std::endl;
  }
  // Names only, without the [FAIL] tag: scripts count [FAIL] lines.
  for (const auto& name : failed) {
    std::cerr << "  failed: " << name << '\n';
  }
  const bool artifact_paths_fit = !options.check_artifact_path_lengths || check_test_artifact_path_lengths();
  std::cerr.flush();
  return failed.empty() && artifact_paths_fit ? 0 : 1;
}

}  // namespace patchy::test

#define CHECK(expression) ::patchy::test::check((expression), #expression, __FILE__, __LINE__)
