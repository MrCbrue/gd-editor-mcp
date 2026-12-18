#pragma once

#include <Geode/utils/async.hpp>
#include <arc/future/Future.hpp>
#include <optional>
#include <utility>

namespace editor_mcp {

/// Safely runs a callable on Geometry Dash's main thread and awaits its return value.
/// Returns std::nullopt if the main-thread dispatch was cancelled (e.g., during shutdown).
template <typename F>
auto runOnMainThread(F&& fn) {
    return geode::async::waitForMainThread(std::forward<F>(fn));
}

} // namespace editor_mcp
