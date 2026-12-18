#include "ActivityLog.hpp"

#include <chrono>
#include <ctime>
#include <fmt/format.h>

namespace editor_mcp {

namespace {
std::string currentTimeString() {
    auto now = std::chrono::system_clock::now();
    std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tmBuf{};
#ifdef _WIN32
    localtime_s(&tmBuf, &tt);
#else
    localtime_r(&tt, &tmBuf);
#endif
    return fmt::format("{:02d}:{:02d}:{:02d}", tmBuf.tm_hour, tmBuf.tm_min, tmBuf.tm_sec);
}
} // namespace

ActivityLog& ActivityLog::get() {
    static ActivityLog instance;
    return instance;
}

void ActivityLog::record(std::string toolName, std::string summary, bool ok, double durationMs) {
    m_requestsTotal.fetch_add(1, std::memory_order_relaxed);
    if (!ok) {
        m_errorsTotal.fetch_add(1, std::memory_order_relaxed);
    }

    if (summary.size() > 240) {
        summary.resize(237);
        summary += "...";
    }

    std::lock_guard lock(m_mutex);
    ActivityEntry entry;
    entry.id = m_nextId++;
    entry.timestamp = currentTimeString();
    entry.toolName = std::move(toolName);
    entry.summary = std::move(summary);
    entry.ok = ok;
    entry.durationMs = durationMs;

    m_entries.push_back(std::move(entry));
    while (m_entries.size() > kMaxEntries) {
        m_entries.pop_front();
    }
}

void ActivityLog::clear() {
    std::lock_guard lock(m_mutex);
    m_entries.clear();
}

std::vector<ActivityEntry> ActivityLog::getRecent(size_t maxCount) const {
    std::lock_guard lock(m_mutex);
    std::vector<ActivityEntry> out;
    if (m_entries.empty() || maxCount == 0) {
        return out;
    }
    size_t count = std::min(maxCount, m_entries.size());
    out.reserve(count);
    for (auto it = m_entries.rbegin(); it != m_entries.rend() && out.size() < count; ++it) {
        out.push_back(*it);
    }
    return out;
}

matjson::Value ActivityLog::getRecentJson(size_t maxCount) const {
    auto entries = getRecent(maxCount);
    std::vector<matjson::Value> arr;
    arr.reserve(entries.size());
    for (auto const& e : entries) {
        arr.push_back(matjson::makeObject({
            {"id", e.id},
            {"timestamp", e.timestamp},
            {"tool", e.toolName},
            {"summary", e.summary},
            {"ok", e.ok},
            {"duration_ms", e.durationMs},
        }));
    }
    return arr;
}

void ActivityLog::setServerState(bool running, int port, std::string bindError) {
    std::lock_guard lock(m_mutex);
    m_running = running;
    m_port = port;
    m_bindError = std::move(bindError);
}

void ActivityLog::addObjectsPlaced(uint64_t count) {
    m_objectsPlaced.fetch_add(count, std::memory_order_relaxed);
}

void ActivityLog::addObjectsDeleted(uint64_t count) {
    m_objectsDeleted.fetch_add(count, std::memory_order_relaxed);
}

void ActivityLog::incrementScriptsRun() {
    m_scriptsRun.fetch_add(1, std::memory_order_relaxed);
}

ServerStatsSnapshot ActivityLog::getStats() const {
    std::lock_guard lock(m_mutex);
    ServerStatsSnapshot snap;
    snap.running = m_running;
    snap.port = m_port;
    snap.bindError = m_bindError;
    snap.requestsTotal = m_requestsTotal.load(std::memory_order_relaxed);
    snap.errorsTotal = m_errorsTotal.load(std::memory_order_relaxed);
    snap.objectsPlaced = m_objectsPlaced.load(std::memory_order_relaxed);
    snap.objectsDeleted = m_objectsDeleted.load(std::memory_order_relaxed);
    snap.scriptsRun = m_scriptsRun.load(std::memory_order_relaxed);
    snap.lastEventId = m_entries.empty() ? 0 : m_entries.back().id;
    return snap;
}

} // namespace editor_mcp
