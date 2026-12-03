#include "taxengine/reference_data.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>

#include "csv.hpp"

namespace taxengine {
namespace {

bool valid_date(Date d) {
    const int y = d / 10000, m = (d / 100) % 100, day = d % 100;
    return y >= 1900 && y <= 9999 && m >= 1 && m <= 12 && day >= 1 && day <= 31;
}

}  // namespace

std::vector<std::string> ReferenceData::validate(const std::vector<Rule>& rules) {
    std::vector<std::string> errors;
    std::set<std::string> ids;
    // rules that would tax the same thing twice if their date ranges overlap
    std::map<std::tuple<std::string, std::string, std::string>, std::vector<const Rule*>> groups;

    for (const auto& r : rules) {
        const std::string where = "rule " + (r.rule_id.empty() ? std::string("<no id>") : r.rule_id) + ": ";
        if (r.rule_id.empty()) errors.push_back(where + "missing rule_id");
        else if (!ids.insert(r.rule_id).second) errors.push_back(where + "duplicate rule_id");
        if (r.jurisdiction.empty() || r.tax_type.empty() || r.product_category.empty())
            errors.push_back(where + "jurisdiction, tax_type and product_category are required");
        if (!valid_date(r.effective_from) || !valid_date(r.effective_to))
            errors.push_back(where + "invalid effective date");
        else if (r.effective_from > r.effective_to)
            errors.push_back(where + "effective_from is after effective_to");
        if (r.basis == Basis::Percent && (r.rate_ppm < 0 || r.rate_ppm > kPpmPerUnit))
            errors.push_back(where + "percent rate must be between 0 and 100");
        if (r.basis == Basis::FlatPerLine && r.flat_cents < 0)
            errors.push_back(where + "flat amount cannot be negative");
        groups[{r.jurisdiction, r.tax_type, r.product_category}].push_back(&r);
    }

    for (auto& [key, group] : groups) {
        std::sort(group.begin(), group.end(),
                  [](const Rule* a, const Rule* b) { return a->effective_from < b->effective_from; });
        for (std::size_t i = 1; i < group.size(); ++i) {
            if (group[i]->effective_from <= group[i - 1]->effective_to)
                errors.push_back("rules " + group[i - 1]->rule_id + " and " + group[i]->rule_id +
                                 " overlap in time for the same jurisdiction, tax type and category");
        }
    }
    return errors;
}

std::shared_ptr<const ReferenceData> ReferenceData::build(std::string version, std::vector<Rule> rules) {
    const auto errors = validate(rules);
    if (!errors.empty()) {
        std::ostringstream msg;
        msg << "reference data '" << version << "' rejected with " << errors.size() << " error(s):";
        for (const auto& e : errors) msg << "\n  - " << e;
        throw std::invalid_argument(msg.str());
    }
    auto data = std::shared_ptr<ReferenceData>(new ReferenceData());
    data->version_ = std::move(version);
    data->rule_count_ = rules.size();
    for (auto& r : rules) data->by_jurisdiction_[r.jurisdiction].push_back(std::move(r));
    return data;
}

std::vector<const Rule*> ReferenceData::applicable(const std::string& jurisdiction,
                                                   const std::string& category, Date date) const {
    std::vector<const Rule*> matches;
    auto it = by_jurisdiction_.find(jurisdiction);
    if (it == by_jurisdiction_.end()) return matches;
    for (const auto& r : it->second) {
        if (date < r.effective_from || date > r.effective_to) continue;
        if (r.product_category == category || r.product_category == "*") matches.push_back(&r);
    }
    // A category-specific rule overrides the "*" rule for the same tax type.
    std::set<std::string> specific;
    for (const Rule* r : matches)
        if (r->product_category != "*") specific.insert(r->tax_type);
    std::erase_if(matches, [&](const Rule* r) {
        return r->product_category == "*" && specific.count(r->tax_type) > 0;
    });
    return matches;
}

std::vector<Rule> load_rules_csv(const std::string& path) {
    const auto table = csv::read(path);
    std::vector<Rule> rules;
    for (const auto& row : table.rows) {
        Rule r;
        r.rule_id = table.get(row, "rule_id");
        r.jurisdiction = table.get(row, "jurisdiction");
        r.tax_type = table.get(row, "tax_type");
        r.product_category = table.get(row, "product_category");
        const auto& basis = table.get(row, "basis");
        if (basis == "PERCENT") {
            r.basis = Basis::Percent;
            r.rate_ppm = parse_percent_to_ppm(table.get(row, "rate_percent"));
        } else if (basis == "FLAT_PER_LINE") {
            r.basis = Basis::FlatPerLine;
            r.flat_cents = parse_cents(table.get(row, "flat_amount"));
        } else {
            throw std::invalid_argument("rule " + r.rule_id + ": unknown basis '" + basis + "'");
        }
        r.effective_from = std::stoi(table.get(row, "effective_from"));
        const auto& to = table.get(row, "effective_to");
        r.effective_to = to.empty() ? 99991231 : std::stoi(to);
        r.exempt_customer_type = table.get(row, "exempt_customer_type");
        rules.push_back(std::move(r));
    }
    return rules;
}

}  // namespace taxengine
