// `patchy_perf_tests psdopen [file ...]`: how long a PSD/PSB takes to open, and where the time
// goes (docs/performance-psd-open.md). Explicit only. For each file it prints the file read, the
// reader's own time over several runs (median, fastest, slowest), the memory the read peaked
// at, a digest of the loaded document, and then the whole File > Open in a MainWindow up to the
// first finished frame.
//
// PATCHY_PERF_PSD=<a;b>          files, when none are named on the command line
// PATCHY_PERF_PSD_RUNS=<n>       reader runs per file (default 5)
// PATCHY_PERF_PSD_UI_RUNS=<n>    File > Open runs per file (default 1, 0 for none)
// PATCHY_PERF_PSD_COMPOSITE=1    adds the first frame's composite on its own, twice (the second
//                                finds its effect masks cached), with a digest of the frame
// PATCHY_RENDER_THREADS=<n>      emulates a machine with fewer cores
// PATCHY_PERF_SAMPLER=1          adds a sampling profile of every busy thread (Windows)
// PATCHY_PERF_PSD_DIGESTS=<dir>  instead reads every PSD/PSB below <dir> once and writes one
//                                line per file (digest or error) to
//                                test-artifacts/psd-open-digests.txt: compare two builds' files
#include "core/document.hpp"
#include "core/worker_budget.hpp"
#include "local_psd_fixtures.hpp"
#include "psd/psd_document_io.hpp"
#include "psd_load_digest.hpp"
#include "support/path_utils.hpp"
#include "test_harness.hpp"
#include "ui/canvas_widget.hpp"
#include "ui/image_document_io.hpp"
#include "ui/main_window.hpp"
#include "ui/qt_paths.hpp"

#include <QApplication>
#include <QString>
#include <QStringList>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// After windows.h.
#include <dbghelp.h>
#include <psapi.h>
#include <tlhelp32.h>

#include "stack_walk_frame.hpp"
#endif

namespace patchy::perf {

// tests/perf_tests.cpp, through its MainWindow access class.
void psd_open_document_path(ui::MainWindow& window, const QString& path);
ui::CanvasWidget* psd_open_active_canvas(ui::MainWindow& window);

namespace {

using Clock = std::chrono::steady_clock;

double ms_since(Clock::time_point started) {
  return std::chrono::duration<double, std::milli>(Clock::now() - started).count();
}

int environment_int(const char* name, int fallback) {
  bool ok = false;
  const int value = qEnvironmentVariableIntValue(name, &ok);
  return ok && value >= 0 ? value : fallback;
}

std::vector<std::uint8_t> read_bytes(const std::filesystem::path& path) {
  std::ifstream stream(path, std::ios::binary);
  std::error_code error;
  const auto size = std::filesystem::file_size(path, error);
  std::vector<std::uint8_t> bytes(error ? 0U : static_cast<std::size_t>(size));
  stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  bytes.resize(static_cast<std::size_t>(std::max<std::streamsize>(0, stream.gcount())));
  return bytes;
}

std::uint64_t private_bytes() {
#ifdef Q_OS_WIN
  PROCESS_MEMORY_COUNTERS_EX counters{};
  counters.cb = sizeof(counters);
  if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                           sizeof(counters)) != FALSE) {
    return counters.PrivateUsage;
  }
#endif
  return 0;
}

// The most private memory the process held while this object lived, over what it held before.
class PeakMemory {
public:
  PeakMemory() : start_(private_bytes()), peak_(start_), worker_([this] {
        while (!stop_) {
          peak_ = std::max(peak_, private_bytes());
          std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
      }) {}
  PeakMemory(const PeakMemory&) = delete;
  PeakMemory& operator=(const PeakMemory&) = delete;
  ~PeakMemory() { finish(); }

  std::uint64_t finish() {
    if (worker_.joinable()) {
      stop_ = true;
      worker_.join();
      peak_ = std::max(peak_, private_bytes());
    }
    return peak_ - start_;
  }

private:
  std::atomic<bool> stop_{false};
  std::uint64_t start_;
  std::uint64_t peak_;
  std::thread worker_;
};

#ifdef Q_OS_WIN
// Samples every busy thread of the process every few milliseconds (a wait is not busy) and
// prints, per function, the share of samples it was anywhere on the stack (inclusive) and on
// top of it (self). `busy threads` is the average number of threads found working.
class ProcessSampler {
public:
  ProcessSampler() {
    static const bool symbols = [] {
      SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
      return SymInitialize(GetCurrentProcess(), nullptr, TRUE) != FALSE;
    }();
    if (symbols) {
      worker_ = std::thread([this] {
        while (!stop_) {
          ++rounds_;
          for (const auto id : other_threads()) {
            sample(id);
          }
          std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
      });
    }
  }
  ProcessSampler(const ProcessSampler&) = delete;
  ProcessSampler& operator=(const ProcessSampler&) = delete;
  ~ProcessSampler() {
    stop_ = true;
    if (worker_.joinable()) {
      worker_.join();
    }
    std::cout << "[SAMPLER] rounds=" << rounds_ << " samples=" << samples_
              << " busy threads=" << static_cast<double>(samples_) / std::max(1, rounds_) << '\n';
    print("inclusive", inclusive_, 60);
    print("self", self_, 25);
  }

private:
  static std::vector<DWORD> other_threads() {
    std::vector<DWORD> ids;
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
      return ids;
    }
    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Thread32First(snapshot, &entry); more != FALSE; more = Thread32Next(snapshot, &entry)) {
      if (entry.th32OwnerProcessID == GetCurrentProcessId() && entry.th32ThreadID != GetCurrentThreadId()) {
        ids.push_back(entry.th32ThreadID);
      }
    }
    CloseHandle(snapshot);
    return ids;
  }

  void sample(DWORD thread_id) {
    const HANDLE thread =
        OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, thread_id);
    if (thread == nullptr) {
      return;
    }
    std::array<DWORD64, 64> addresses{};
    std::size_t depth = 0;
    if (SuspendThread(thread) != static_cast<DWORD>(-1)) {
      CONTEXT context = {};
      context.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
      if (GetThreadContext(thread, &context) != FALSE) {
        STACKFRAME64 frame;
        const DWORD machine = init_stack_walk_frame(context, frame);
        while (depth < addresses.size() &&
               StackWalk64(machine, GetCurrentProcess(), thread, &frame, &context, nullptr, SymFunctionTableAccess64,
                           SymGetModuleBase64, nullptr) != FALSE &&
               frame.AddrPC.Offset != 0) {
          addresses[depth++] = frame.AddrPC.Offset;
        }
      }
      ResumeThread(thread);
    }
    CloseHandle(thread);
    if (depth == 0) {
      return;
    }
    const auto top = symbol_name(addresses[0]);
    for (const char* wait : {"Wait", "NtDelayExecution", "ZwDelayExecution", "NtUserMsg", "RemoveIoCompletion"}) {
      if (top.find(wait) != std::string::npos) {
        return;
      }
    }
    ++samples_;
    ++self_[top];
    std::set<std::string> seen;
    for (std::size_t i = 0; i < depth; ++i) {
      seen.insert(symbol_name(addresses[i]));
    }
    for (const auto& name : seen) {
      ++inclusive_[name];
    }
  }

  const std::string& symbol_name(DWORD64 address) {
    const auto [entry, inserted] = names_.try_emplace(address);
    if (inserted) {
      alignas(SYMBOL_INFO) char storage[sizeof(SYMBOL_INFO) + 512] = {};
      auto* symbol = reinterpret_cast<SYMBOL_INFO*>(storage);
      symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
      symbol->MaxNameLen = 511;
      DWORD64 displacement = 0;
      entry->second = SymFromAddr(GetCurrentProcess(), address, &displacement, symbol) == FALSE ? "?" : symbol->Name;
    }
    return entry->second;
  }

  void print(const char* label, const std::map<std::string, int>& counts, std::size_t limit) const {
    std::vector<std::pair<int, std::string>> ranked;
    for (const auto& [name, count] : counts) {
      ranked.emplace_back(count, name);
    }
    std::sort(ranked.begin(), ranked.end(), std::greater<>());
    std::cout << "[SAMPLER] " << label << '\n';
    for (std::size_t i = 0; i < std::min(limit, ranked.size()); ++i) {
      char share[16];
      std::snprintf(share, sizeof(share), "%5.1f%%", 100.0 * ranked[i].first / std::max(1, samples_));
      std::cout << "[SAMPLER]   " << share << ' ' << ranked[i].second.substr(0, 150) << '\n';
    }
  }

  std::atomic<bool> stop_{false};
  int rounds_{0};
  int samples_{0};
  std::map<DWORD64, std::string> names_;
  std::map<std::string, int> inclusive_;
  std::map<std::string, int> self_;
  std::thread worker_;
};
#endif

struct LayerTotals {
  int layers{0};
  std::uint64_t bytes{0};
};

void add_layers(const std::vector<Layer>& layers, LayerTotals& totals) {
  for (const auto& layer : layers) {
    ++totals.layers;
    totals.bytes += layer.pixels().byte_size();
    if (layer.mask().has_value()) {
      totals.bytes += layer.mask()->pixels.byte_size();
    }
    add_layers(layer.children(), totals);
  }
}

std::string hex(std::uint64_t value) {
  char buffer[17];
  std::snprintf(buffer, sizeof(buffer), "%016llx", static_cast<unsigned long long>(value));
  return buffer;
}

void print_times(const std::string& label, std::vector<double> times) {
  if (times.empty()) {
    return;
  }
  std::sort(times.begin(), times.end());
  std::cout << "[PERF] psdopen " << label << " runs=" << times.size() << " median_ms=" << times[times.size() / 2U]
            << " min_ms=" << times.front() << " max_ms=" << times.back() << '\n';
}

// The full-size composite the canvas renders for its first frame, on its own.
void time_composite(const std::vector<std::uint8_t>& bytes, const std::string& name) {
  const auto document = psd::DocumentIo::read(bytes, {});
  std::vector<double> times;
  std::uint64_t digest = 0;
  for (int run = 0; run < 2; ++run) {
#ifdef Q_OS_WIN
    std::optional<ProcessSampler> sampler;
    if (run == 0 && qEnvironmentVariableIsSet("PATCHY_PERF_SAMPLER")) {
      sampler.emplace();
    }
#endif
    const auto started = Clock::now();
    const auto image = ui::qimage_from_document(document, true);
    times.push_back(ms_since(started));
    CHECK(!image.isNull());
    test::LoadDigest pixels;
    pixels.bytes({image.constBits(), static_cast<std::size_t>(image.sizeInBytes())});
    CHECK(run == 0 || pixels.value() == digest);
    digest = pixels.value();
  }
  std::cout << "[PERF] psdopen \"" << name << "\" composite first_ms=" << times[0] << " second_ms=" << times[1]
            << " frame_digest=" << hex(digest) << '\n';
}

void time_file(const std::filesystem::path& path) {
  const auto name = path_to_utf8(path.filename());
  auto started = Clock::now();
  const auto bytes = read_bytes(path);
  const auto file_ms = ms_since(started);
  std::vector<double> times;
  std::uint64_t peak = 0;
  std::uint64_t digest = 0;
  LayerTotals totals;
  std::size_t notice_count = 0;
  const int runs = std::max(1, environment_int("PATCHY_PERF_PSD_RUNS", 5));
  for (int run = 0; run < runs; ++run) {
    std::vector<std::string> notices;
    psd::ReadOptions options;
    options.notices = &notices;
    // As File > Open reads it.
    options.retain_flat_composite = true;
    std::optional<Document> document;
    {
#ifdef Q_OS_WIN
      std::optional<ProcessSampler> sampler;
      if (run == 0 && qEnvironmentVariableIsSet("PATCHY_PERF_SAMPLER")) {
        sampler.emplace();
      }
#endif
      PeakMemory memory;
      started = Clock::now();
      document.emplace(psd::DocumentIo::read(bytes, options));
      times.push_back(ms_since(started));
      peak = std::max(peak, memory.finish());
    }
    const auto run_digest = test::psd_load_digest(std::as_const(*document), notices);
    CHECK(run == 0 || run_digest == digest);
    digest = run_digest;
    notice_count = notices.size();
    totals = {};
    add_layers(std::as_const(*document).layers(), totals);
  }
  std::cout << "[PERF] psdopen file=\"" << name << "\" file_mb=" << bytes.size() / (1024U * 1024U)
            << " layers=" << totals.layers << " layer_mb=" << totals.bytes / (1024U * 1024U)
            << " peak_mb=" << peak / (1024U * 1024U) << " notices=" << notice_count << " digest=" << hex(digest)
            << " file_read_ms=" << file_ms << '\n';
  print_times("\"" + name + "\" reader", times);
  if (qEnvironmentVariableIsSet("PATCHY_PERF_PSD_COMPOSITE")) {
    time_composite(bytes, name);
  }
}

void time_ui_open(const std::filesystem::path& path) {
  const int runs = environment_int("PATCHY_PERF_PSD_UI_RUNS", 1);
  std::vector<double> open_times;
  std::vector<double> frame_times;
  for (int run = 0; run < runs; ++run) {
    ui::MainWindow window;
    window.resize(1600, 1000);
    window.show();
    QApplication::processEvents();
#ifdef Q_OS_WIN
    std::optional<ProcessSampler> sampler;
    if (run == 0 && qEnvironmentVariableIsSet("PATCHY_PERF_SAMPLER")) {
      sampler.emplace();
    }
#endif
    const auto started = Clock::now();
    psd_open_document_path(window, ui::to_qstring(path));
    open_times.push_back(ms_since(started));
    auto* canvas = psd_open_active_canvas(window);
    CHECK(canvas != nullptr);
    if (canvas == nullptr) {
      return;
    }
    do {
      canvas->update();
      QApplication::processEvents();
    } while (!canvas->render_settled() && ms_since(started) < 300000.0);
    frame_times.push_back(ms_since(started));
  }
  const auto name = "\"" + path_to_utf8(path.filename()) + "\"";
  print_times(name + " file_open", open_times);
  print_times(name + " first_frame", frame_times);
}

void write_digests(const std::filesystem::path& root) {
  std::vector<std::filesystem::path> files;
  std::error_code error;
  for (std::filesystem::recursive_directory_iterator it(root, error), end; it != end; it.increment(error)) {
    auto extension = path_to_utf8(it->path().extension());
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c); });
    if (it->is_regular_file(error) && (extension == ".psd" || extension == ".psb" || extension == ".psdt")) {
      files.push_back(it->path());
    }
  }
  std::sort(files.begin(), files.end());
  std::filesystem::create_directories("test-artifacts");
  std::ofstream out("test-artifacts/psd-open-digests.txt", std::ios::binary);
  std::size_t failed = 0;
  const auto started = Clock::now();
  for (const auto& path : files) {
    std::string line;
    try {
      const auto bytes = read_bytes(path);
      std::vector<std::string> notices;
      psd::ReadOptions options;
      options.notices = &notices;
      // The flat composite too, so saved channels and the merged image are compared.
      options.retain_flat_composite = true;
      const auto document = psd::DocumentIo::read(bytes, options);
      line = hex(test::psd_load_digest(document, notices));
    } catch (const std::exception& failure) {
      ++failed;
      line = std::string("error ") + failure.what();
    }
    out << path_to_utf8(std::filesystem::relative(path, root, error)) << '\t' << line << '\n';
  }
  std::cout << "[PERF] psdopen digests files=" << files.size() << " refused=" << failed
            << " workers=" << hardware_worker_threads() << " ms=" << ms_since(started)
            << " written to test-artifacts/psd-open-digests.txt\n";
}

}  // namespace

void run_psd_open_scenario(int argc, char* argv[]) {
  if (const auto root = qEnvironmentVariable("PATCHY_PERF_PSD_DIGESTS"); !root.isEmpty()) {
    write_digests(ui::to_filesystem_path(root));
    return;
  }
  std::vector<std::filesystem::path> files;
  // QCoreApplication has the arguments as Unicode; argv is the local code page on Windows.
  (void)argv;
  const auto arguments = QCoreApplication::arguments();
  for (int i = 2; i < std::min<int>(argc, static_cast<int>(arguments.size())); ++i) {
    files.push_back(ui::to_filesystem_path(arguments[i]));
  }
  if (files.empty()) {
    for (const auto& path :
         qEnvironmentVariable("PATCHY_PERF_PSD").split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
      files.push_back(ui::to_filesystem_path(path));
    }
  }
  if (files.empty()) {
    files = {test::local_psd_fixture_path("entry_poster.psd"),
             test::local_psd_fixture_path("pinball_retronight_poster_4000x2781.psd")};
  }
  std::cout << "[PERF] psdopen workers=" << hardware_worker_threads() << '\n';
  for (const auto& path : files) {
    if (!std::filesystem::exists(path)) {
      std::cout << "[SKIP] psdopen fixture missing: " << path_to_utf8(path) << '\n';
      continue;
    }
    time_file(path);
    time_ui_open(path);
    std::cout << std::flush;
  }
}

}  // namespace patchy::perf
