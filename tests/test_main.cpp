// Unit tests. Expected values were worked out by hand from data/rules_*.csv.
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "taxengine/engine.hpp"

using namespace taxengine;

namespace {
int failures = 0, checks = 0;
#define CHECK(cond)                                                                    \
    do {                                                                               \
        ++checks;                                                                      \
        if (!(cond)) { ++failures; std::cerr << "FAIL " << __FILE__ << ":" << __LINE__ \
                                             << "  " #cond "\n"; }                     \
    } while (0)

template <class F>
bool throws(F f) { try { f(); } catch (const std::exception&) { return true; } return false; }

std::shared_ptr<const ReferenceData> q4() { return ReferenceData::build("2026Q4", load_rules_csv("data/rules_2026Q4.csv")); }
std::shared_ptr<const ReferenceData> q1() { return ReferenceData::build("2027Q1", load_rules_csv("data/rules_2027Q1.csv")); }

Transaction tx(std::string id, Date d, std::string j, std::string cat, Cents amt, std::string cust = "RESIDENTIAL") {
    return {std::move(id), d, std::move(j), std::move(cat), amt, std::move(cust)};
}

const TaxLine* find_line(const TaxResult& r, const std::string& rule) {
    for (const auto& l : r.lines) if (l.rule_id == rule) return &l;
    return nullptr;
}

void test_money() {
    CHECK(apply_rate(8500, 35'000) == 298);     // $85 x 3.5% = 2.975 -> 2.98 (half up)
    CHECK(apply_rate(-8500, 35'000) == -298);   // refunds round symmetrically
    CHECK(apply_rate(1, 500'000) == 1);         // exactly half a cent rounds away from zero
    CHECK(apply_rate(1, 499'999) == 0);
    CHECK(apply_rate(900'000'000'000LL, 88'750) == 79'875'000'000LL);  // large amounts stay exact
    CHECK(parse_cents("12.3") == 1230);
    CHECK(parse_cents("-0.05") == -5);
    CHECK(throws([] { parse_cents("1.234"); }));   // never silently drop precision
    CHECK(throws([] { parse_cents("12a"); }));
    CHECK(parse_percent_to_ppm("8.875") == 88'750);
    CHECK(parse_percent_to_ppm("4") == 40'000);
    CHECK(format_cents(-5) == "-0.05");
    CHECK(format_cents(135400) == "1354.00");
    CHECK(format_ppm_as_percent(48'750) == "4.8750");
}

void test_jurisdictions() {
    CHECK((jurisdiction_levels("NY-NYC") == std::vector<std::string>{"US", "NY", "NY-NYC"}));
    CHECK((jurisdiction_levels("TX") == std::vector<std::string>{"US", "TX"}));
    CHECK((jurisdiction_levels("US") == std::vector<std::string>{"US"}));
}

void test_calculation() {
    TaxEngine e(q4());
    // $85 NYC wireless: 2.98 federal + 3.40 state + 2.13 excise + 1.20 E911 + 3.83 city
    const auto r = e.calculate(tx("T1", 20261115, "NY-NYC", "WIRELESS_SERVICE", 8500));
    CHECK(r.total_tax == 1354);
    CHECK(r.lines.size() == 5);
    CHECK(r.reference_version == "2026Q4");

    // category-specific city rate (4.875%) overrides the general city rate for accessories
    const auto acc = e.calculate(tx("T2", 20261115, "NY-NYC", "ACCESSORY", 3999));
    CHECK(find_line(acc, "NYC-02") && find_line(acc, "NYC-02")->tax == 195);
    CHECK(find_line(acc, "NYC-01") == nullptr);
    CHECK(acc.total_tax == 160 + 195);

    // government customers are exempt from sales taxes, and the exemption is recorded
    const auto gov = e.calculate(tx("T3", 20261115, "NY-NYC", "DEVICE", 99999, "GOVERNMENT"));
    CHECK(gov.total_tax == 0);
    CHECK((gov.exemptions_applied == std::vector<std::string>{"NY-01", "NYC-01"}));

    // a refund reverses the tax exactly, including the flat E911 fee
    const auto refund = e.calculate(tx("T8", 20261115, "NY-NYC", "WIRELESS_SERVICE", -8500));
    CHECK(refund.total_tax == -1354);

    // no rules at a level -> no tax from that level
    CHECK(e.calculate(tx("T9", 20261115, "US", "DEVICE", 10000)).total_tax == 0);
}

void test_effective_dating() {
    TaxEngine e(q1());
    const auto dec = e.calculate(tx("A", 20261231, "NY", "DEVICE", 8500));
    const auto jan = e.calculate(tx("B", 20270101, "NY", "DEVICE", 8500));
    CHECK(find_line(dec, "NY-01") && find_line(dec, "NY-01")->tax == 340);    // 4% through Dec 31
    CHECK(find_line(jan, "NY-01B") && find_line(jan, "NY-01B")->tax == 361);  // 4.25% from Jan 1
    CHECK(find_line(jan, "NY-01") == nullptr);
    // new Austin fee only applies from its start date
    CHECK(find_line(e.calculate(tx("C", 20261231, "TX-AUS", "WIRELESS_SERVICE", 5000)), "AUS-02") == nullptr);
    CHECK(find_line(e.calculate(tx("D", 20270101, "TX-AUS", "WIRELESS_SERVICE", 5000)), "AUS-02") != nullptr);
}

void test_validation() {
    const auto bad = load_rules_csv("data/rules_bad_refresh.csv");
    const auto errors = ReferenceData::validate(bad);
    CHECK(errors.size() >= 3);  // two overlaps with NY-01C plus a negative flat fee
    CHECK(throws([&] { ReferenceData::build("bad", bad); }));
    CHECK(ReferenceData::validate(load_rules_csv("data/rules_2027Q1.csv")).empty());

    std::vector<Rule> dup(2);
    dup[0] = {"X", "NY", "T", "*", Basis::Percent, 10'000, 0, 20260101, 20261231, ""};
    dup[1] = dup[0];
    CHECK(!ReferenceData::validate(dup).empty());  // duplicate id and overlap
    std::vector<Rule> backwards{{"Y", "NY", "T", "*", Basis::Percent, 10'000, 0, 20261231, 20260101, ""}};
    CHECK(!ReferenceData::validate(backwards).empty());
    std::vector<Rule> too_high{{"Z", "NY", "T", "*", Basis::Percent, 1'500'000, 0, 20260101, 20261231, ""}};
    CHECK(!ReferenceData::validate(too_high).empty());
}

void test_refresh() {
    TaxEngine e(q4());
    const auto old_snapshot = e.snapshot();
    e.refresh(q1());
    const auto r = e.calculate(tx("T4", 20270105, "NY-NYC", "WIRELESS_SERVICE", 8500));
    CHECK(r.reference_version == "2027Q1");
    CHECK(find_line(r, "NY-01B") != nullptr);
    CHECK(old_snapshot->version() == "2026Q4");  // anyone still holding the old snapshot is unaffected
    CHECK(throws([&] { e.refresh(nullptr); }));
    CHECK(e.snapshot()->version() == "2027Q1");  // a rejected refresh leaves the live data alone
}

void test_batch() {
    TaxEngine e(q4());
    auto sample = load_transactions_csv("data/transactions_sample.csv");
    std::vector<Transaction> txs;
    for (int k = 0; k < 2000; ++k) txs.insert(txs.end(), sample.begin(), sample.end());

    const auto one = calculate_batch(e, txs, 1);
    const auto four = calculate_batch(e, txs, 4);
    Cents individual = 0;
    for (const auto& t : txs) individual += e.calculate(t).total_tax;
    CHECK(one.total_tax == individual);
    CHECK(four.total_tax == individual);  // thread count never changes the answer
    bool same = one.results.size() == four.results.size();
    for (std::size_t i = 0; same && i < one.results.size(); ++i)
        same = one.results[i].transaction_id == four.results[i].transaction_id &&
               one.results[i].total_tax == four.results[i].total_tax;
    CHECK(same);

    Cents summary_total = 0;
    for (const auto& s : one.summary) summary_total += s.tax;
    CHECK(summary_total == one.total_tax);  // month-end summary reconciles to the line detail
}

}  // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> tests{
        {"money", test_money}, {"jurisdictions", test_jurisdictions}, {"calculation", test_calculation},
        {"effective dating", test_effective_dating}, {"validation", test_validation},
        {"refresh", test_refresh}, {"batch", test_batch}};
    for (const auto& [name, fn] : tests) {
        const int before = failures;
        fn();
        std::cout << (failures == before ? "PASS " : "FAIL ") << name << '\n';
    }
    std::cout << checks << " checks, " << failures << " failure(s)\n";
    return failures == 0 ? 0 : 1;
}
