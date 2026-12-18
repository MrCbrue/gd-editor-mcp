#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <matjson.hpp>
#include <mutex>
#include <string>
#include <vector>

namespace editor_mcp {

struct ActivityEntry {
    uint64_t id = 0;
    std::string timestamp;
    std::string toolName;
    std::string summary;
    bool ok = true;
    double durationMs = 0.0;
};

struct ServerStatsSnapshot {
    bool running = false;
    int port = 49220;
    std::string bindError;
    uint64_t requestsTotal = 0;
    uint64_t errorsTotal = 0;
    uint64_t objectsPlaced = 0;
    uint64_t objectsDeleted = 0;
    uint64_t scriptsRun = 0;
    uint64_t lastEventId = 0;
};

class ActivityLog {
public:
    static ActivityLog& get();

    void record(std::string toolName, std::string summary, bool ok, double durationMs);
    void clear();

    std::vector<ActivityEntry> getRecent(size_t maxCount = 50) const;
    matjson::Value getRecentJson(size_t maxCount = 50) const;

    void setServerState(bool running, int port, std::string bindError = "");
    void addObjectsPlaced(uint64_t count);
    void addObjectsDeleted(uint64_t count);
    void incrementScriptsRun();

    ServerStatsSnapshot getStats() const;

private:
    ActivityLog() = default;

    static constexpr size_t kMaxEntries = 250;

    mutable std::mutex m_mutex;
    std::deque<ActivityEntry> m_entries;
    uint64_t m_nextId = 1;

    bool m_running = false;
    int m_port = 49220;
    std::string m_bindError;

    std::atomic<uint64_t> m_requestsTotal{0};
    std::atomic<uint64_t> m_errorsTotal{0};
    std::atomic<uint64_t> m_objectsPlaced{0};
    std::atomic<uint64_t> m_objectsDeleted{0};
    std::atomic<uint64_t> m_scriptsRun{0};
};

} // namespace editor_mcp
