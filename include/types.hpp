#pragma once
#include <string>
#include <vector>

#include "taxengine/money.hpp"

namespace taxengine {

using Date = int;  // YYYYMMDD, compares correctly as an integer

enum class Basis { Percent, FlatPerLine };

// One row of tax reference data.
struct Rule {
    std::string rule_id;
    std::string jurisdiction;      // "US", "NY", "NY-NYC"
    std::string tax_type;          // e.g. STATE_SALES_TAX
    std::string product_category;  // e.g. WIRELESS_SERVICE, or "*" for all
    Basis basis = Basis::Percent;
    Ppm rate_ppm = 0;              // used when basis == Percent
    Cents flat_cents = 0;          // used when basis == FlatPerLine
    Date effective_from = 0;       // inclusive
    Date effective_to = 99991231;  // inclusive
    std::string exempt_customer_type;  // customers of this type are exempt; empty = none
};

struct Transaction {
    std::string id;
    Date date = 0;
    std::string jurisdiction;      // most specific level, e.g. "NY-NYC"
    std::string product_category;
    Cents amount = 0;              // negative for credits and refunds
    std::string customer_type;     // e.g. RESIDENTIAL, BUSINESS, GOVERNMENT
};

struct TaxLine {
    std::string rule_id;
    std::string jurisdiction;
    std::string tax_type;
    Basis basis = Basis::Percent;
    Cents taxable = 0;
    Ppm rate_ppm = 0;
    Cents tax = 0;
};

struct TaxResult {
    std::string transaction_id;
    std::string reference_version;  // audit: which reference data produced this
    std::vector<TaxLine> lines;
    std::vector<std::string> exemptions_applied;  // rule ids skipped due to exemption
    Cents total_tax = 0;
};

}  // namespace taxengine
