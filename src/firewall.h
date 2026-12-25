#pragma once

#include <string>
#include <vector>

namespace icm {

// An ICM outbound block. Empty address or path means all peers or all apps,
// respectively. A port-specific rule must specify both an app and a peer.
struct Rule {
    std::wstring id, path, address;
    unsigned port{}, protocol{}; // 0 = all, 6 = TCP, 17 = UDP
    bool enabled{};
    bool customScope{}; // Additional Windows restrictions outside ICM's editor.
    bool operator==(const Rule&) const = default;
};

std::vector<Rule> listRules(std::wstring& error);
std::wstring validateRule(const Rule& rule);
// Always creates an enabled rule with a fresh id. Return empty on success.
std::wstring addRule(const Rule& rule);
// On success, return the identifier assigned to this exact new rule.
std::wstring addRule(const Rule& rule, std::wstring* createdId);
std::wstring removeRule(const std::wstring& id, const Rule* confirmed = nullptr);

} // namespace icm
