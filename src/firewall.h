#pragma once

#include <string>
#include <vector>

namespace icm {

inline constexpr wchar_t ruleNamePrefix[] = L"ICM Block ";

// Unsupported rules carry display metadata only. An empty executable path
// can also mean a service or package restriction outside ICM's editor.
struct Rule {
    std::wstring id, path, address;
    unsigned port{}, protocol{}; // 0 = all, 6 = TCP, 17 = UDP
    bool enabled{};
    bool customScope{}; // Additional Windows restrictions outside ICM's editor.
    bool unsupportedScope{}; // The full target cannot be expressed by these fields.
    bool duplicateId{}; // Name also used by another rule, even one outside ICM.
    bool allPrograms() const noexcept { return path.empty() && !customScope && !unsupportedScope; }
    bool readOnly() const noexcept { return customScope || unsupportedScope || duplicateId; }
    bool operator==(const Rule&) const = default;
};

// Sets duplicateId on every matching row using case-insensitive names from
// the entire collection, including rules filtered out of the result.
std::vector<Rule> listRules(std::wstring& error);
std::wstring validateRule(const Rule& rule);
// Always creates an enabled rule with a fresh id. Return empty on success.
std::wstring addRule(const Rule& rule);
// On success, return the identifier assigned to this exact new rule.
std::wstring addRule(const Rule& rule, std::wstring* createdId);
std::wstring removeRule(const std::wstring& id, const Rule* confirmed = nullptr);

} // namespace icm
