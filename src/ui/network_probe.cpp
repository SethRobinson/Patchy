#include "ui/network_probe.hpp"

#include "ui/background_workers.hpp"

#include <algorithm>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <sys/stat.h>
#endif

namespace patchy::ui {

namespace {

using Probe = std::function<NetworkProbeAnswer(const std::filesystem::path&)>;

std::mutex& hook_mutex() {
  static std::mutex mutex;
  return mutex;
}

Probe& hook() {
  static Probe probe;
  return probe;
}

// One stat. An answer that only a server can give (the file is not there, access is refused)
// means the server is reachable; anything else means it is not.
NetworkProbeAnswer stat_network_path(const std::filesystem::path& path) {
#if defined(_WIN32)
  WIN32_FILE_ATTRIBUTE_DATA data{};
  if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data) != 0) {
    return NetworkProbeAnswer::reachable;
  }
  switch (GetLastError()) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_ACCESS_DENIED:
    case ERROR_SHARING_VIOLATION:
    case ERROR_INVALID_NAME:
      return NetworkProbeAnswer::reachable;
    default:
      return NetworkProbeAnswer::unreachable;
  }
#else
  struct stat info {};
  if (::stat(path.c_str(), &info) == 0) {
    return NetworkProbeAnswer::reachable;
  }
  switch (errno) {
    case ENOENT:
    case ENOTDIR:
    case EACCES:
    case ELOOP:
    case ENAMETOOLONG:
      return NetworkProbeAnswer::reachable;
    default:
      return NetworkProbeAnswer::unreachable;
  }
#endif
}

struct ProbeState {
  std::mutex mutex;
  std::condition_variable answered;
  bool done{false};
  NetworkProbeAnswer answer{NetworkProbeAnswer::timed_out};
};

}  // namespace

NetworkProbeAnswer probe_network_path(const std::filesystem::path& path, std::chrono::milliseconds timeout,
                                      const std::function<bool()>& give_up) {
  if (kBackgroundWorkRunsInline) {
    return NetworkProbeAnswer::unreachable;  // no thread to leave behind: the stat would hold the caller
  }
  Probe replaced;
  {
    const std::lock_guard<std::mutex> lock(hook_mutex());
    replaced = hook();
  }
  // Everything the thread uses is its own copy or shared with the caller alone: it may outlive
  // the caller, the cache and (stuck in the stat) every other thread of the process.
  auto state = std::make_shared<ProbeState>();
  try {
    std::thread([state, path, replaced = std::move(replaced)] {
      auto answer = NetworkProbeAnswer::unreachable;
      try {
        answer = replaced ? replaced(path) : stat_network_path(path);
      } catch (...) {
        answer = NetworkProbeAnswer::unreachable;
      }
      {
        const std::lock_guard<std::mutex> lock(state->mutex);
        state->answer = answer;
        state->done = true;
      }
      state->answered.notify_all();
    }).detach();
  } catch (const std::system_error&) {
    return NetworkProbeAnswer::unreachable;
  }
  constexpr std::chrono::milliseconds kSlice{25};
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  std::unique_lock<std::mutex> lock(state->mutex);
  for (;;) {
    if (state->done) {
      return state->answer;
    }
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline || (give_up && give_up())) {
      return NetworkProbeAnswer::timed_out;
    }
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
    state->answered.wait_for(lock, std::min(kSlice, std::max(left, std::chrono::milliseconds(1))));
  }
}

void set_network_probe_for_testing(Probe probe) {
  const std::lock_guard<std::mutex> lock(hook_mutex());
  hook() = std::move(probe);
}

}  // namespace patchy::ui
