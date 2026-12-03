// Immutable, validated snapshot of tax rules. Once built, a snapshot never changes, so any
// number of threads can read it without locks.
#pragma once
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "taxengine/types.hpp"

namespace taxengine {

class ReferenceData {
public:
    // Validates the rules and builds the lookup index. Throws std::invalid_argument listing
    // every problem found, so a bad refresh is rejected before it can reach production.
    static std::shared_ptr<const ReferenceData> build(std::string version, std::vector<Rule> rules);

    const std::string& version() const { return version_; }
    std::size_t rule_count() const { return rule_count_; }

    // Rules for one jurisdiction level that apply to this category on this date.
    std::vector<const Rule*> applicable(const std::string& jurisdiction, const std::string& category,
                                        Date date) const;

    static std::vector<std::string> validate(const std::vector<Rule>& rules);

private:
    std::string version_;
    std::size_t rule_count_ = 0;
    std::unordered_map<std::string, std::vector<Rule>> by_jurisdiction_;
};

std::vector<Rule> load_rules_csv(const std::string& path);

}  // namespace taxengine
