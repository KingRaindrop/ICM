#pragma once

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace icm {

// All endpoints of one process share immutable display strings. A saved row
// keeps them alive even after cache eviction, PID reuse or a full rescan.
class ProcessImage {
    struct Values {
        std::wstring name, path;
        bool operator==(const Values&) const = default;
    };
    std::shared_ptr<const Values> data_;
    inline static const Values empty{};
    const Values& values() const noexcept {
        return data_ ? *data_ : empty;
    }
public:
    ProcessImage() = default;
    ProcessImage(std::wstring name, std::wstring path)
        : data_(std::make_shared<const Values>(Values{std::move(name), std::move(path)})) {}

    const std::wstring& name() const noexcept { return values().name; }
    const std::wstring& path() const noexcept { return values().path; }
    bool operator==(const ProcessImage& other) const noexcept {
        return data_ == other.data_ || values() == other.values();
    }
};

struct Connection {
    bool tcp{}, v6{};
    unsigned pid{}, state{}, localPort{}, remotePort{};
    unsigned long long birth{};   // Process creation FILETIME, 0 when unavailable.
    std::wstring local, remote;
    ProcessImage image;
    const std::wstring& name() const noexcept { return image.name(); }
    const std::wstring& path() const noexcept { return image.path(); }
    // Display identity across snapshots only. Actions still revalidate the
    // process and the current TCP state against a fresh OS snapshot.
    bool sameProcess(const Connection& other) const noexcept {
        return pid == other.pid && birth == other.birth && (birth || image == other.image);
    }
    bool sameEndpoint(const Connection& other) const noexcept {
        return sameProcess(other) && tcp == other.tcp && v6 == other.v6 &&
               localPort == other.localPort && remotePort == other.remotePort &&
               local == other.local && remote == other.remote;
    }
    bool operator==(const Connection&) const = default;
};

// A snapshot can be partial if an individual protocol table is unavailable.
// Management operations always use scan() for fresh process paths.
std::vector<Connection> scan(std::wstring& error);
// For successive UI refreshes on one thread only. Endpoint tables and
// process creation times are still queried on every call.
std::vector<Connection> scanForDisplay(std::wstring& error);
void releaseDisplayCache();
std::wstring stateName(const Connection& c);
bool canTerminate(const Connection& c);
bool isCurrent(const Connection& c);
std::wstring terminateTcp(const Connection& c);

} // namespace icm
