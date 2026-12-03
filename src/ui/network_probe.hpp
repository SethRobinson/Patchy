#pragma once

// A reachability check of a path on a network location that cannot hold its caller
// (docs/ui-conventions-menus.md, "Network locations"). A stat of a file on a server that is
// gone blocks inside the operating system for 20 to 60 s and cannot be cancelled, so the stat
// runs on a thread of its own and the caller waits for it only so long. A thread that never
// gets its answer is left behind: it holds nothing but its own small state, touches no Qt
// object and no global, and ends with the process. Nothing waits for it, quit included.

#include <chrono>
#include <filesystem>
#include <functional>

namespace patchy::ui {

enum class NetworkProbeAnswer {
  reachable,    // the server answered: the path is there, or it said the path is missing or refused
  unreachable,  // the server, the share or the network could not be reached
  timed_out,    // no answer within the wait
};

// Stats `path` on a short-lived detached thread and waits at most `timeout` for the answer.
// `give_up`, when set, is asked every few milliseconds and ends the wait early (a quit).
// Where no thread can be started (single-threaded wasm) the answer is `unreachable`.
[[nodiscard]] NetworkProbeAnswer probe_network_path(const std::filesystem::path& path,
                                                    std::chrono::milliseconds timeout,
                                                    const std::function<bool()>& give_up = {});

// Tests: what the probe's thread runs in place of the stat (it may block, to stand in for a
// server that never answers). An empty function puts the stat back.
void set_network_probe_for_testing(std::function<NetworkProbeAnswer(const std::filesystem::path&)> probe);

}  // namespace patchy::ui
