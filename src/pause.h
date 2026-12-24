#pragma once

#include <string>

namespace icm {

struct Connection;
bool canPause(const Connection& c);

// Keep this object alive in the helper only for the requested pause interval.
// Closing its dynamic WFP session also cleans up on unexpected process exit.
class PauseFilter final {
public:
    PauseFilter() = default;
    ~PauseFilter();
    PauseFilter(const PauseFilter&) = delete;
    PauseFilter& operator=(const PauseFilter&) = delete;

    [[nodiscard]] std::wstring start(const Connection& c);

private:
    void* engine_{};
    unsigned long long inbound_{}, outbound_{};
};

} // namespace icm
