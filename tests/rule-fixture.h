#pragma once

#include "../src/firewall.h"
#include <cwchar>

namespace icm {
// Mirror listRules for the small simulated collections. Pre-marked rows
// represent name collisions with rules omitted from the fixture.
inline std::vector<Rule> fixtureRules(std::vector<Rule> rules) {
    for (std::size_t i = 0; i < rules.size(); ++i)
        for (std::size_t j = 0; j < i; ++j)
            if (!_wcsicmp(rules[i].id.c_str(), rules[j].id.c_str()))
                rules[i].duplicateId = rules[j].duplicateId = true;
    return rules;
}
}
