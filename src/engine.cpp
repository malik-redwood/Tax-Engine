#include "taxengine/engine.hpp"

#include <algorithm>
#include <fstream>
#include <map>
#include <stdexcept>
#include <thread>

#include "csv.hpp"

namespace taxengine {

std::vector<std::string> jurisdiction_levels(const std::string& jurisdiction) {
    std::vector<std::string> levels{"US"};
    if (jurisdiction == "US" || jurisdiction.empty()) return levels;
    std::size_t pos = 0;
    while (true) {
        pos = jurisdiction.find('-', pos);
        levels.push_back(jurisdiction.substr(0, pos));
        if (pos == std::string::npos) break;
        ++pos;
    }
    return levels;
}

TaxEngine::TaxEngine(std::shared_ptr<const ReferenceData> data) : data_(std::move(data)) {
    if (!data_.load()) throw std::invalid_argument("engine needs reference data");
}

void TaxEngine::refresh(std::shared_ptr<const ReferenceData> data) {
    if (!data) throw std::invalid_argument("refresh needs reference data");
    data_.store(std::move(data));
}

TaxResult TaxEngine::calculate(const Transaction& tx) const {
    // Take one snapshot for the whole calculation so a concurrent refresh can never mix
    // old and new rules within a single transaction.
    const auto data = data_.load();
    TaxResult result;
    result.transaction_id = tx.id;
    result.reference_version = data->version();

    for (const auto& level : jurisdiction_levels(tx.jurisdiction)) {
        for (const Rule* rule : data->applicable(level, tx.product_category, tx.date)) {
            if (!rule->exempt_customer_type.empty() && rule->exempt_customer_type == tx.customer_type) {
                result.exemptions_applied.push_back(rule->rule_id);
                continue;
            }
            TaxLine line;
            line.rule_id = rule->rule_id;
            line.jurisdiction = rule->jurisdiction;
            line.tax_type = rule->tax_type;
            line.basis = rule->basis;
            line.taxable = tx.amount;
            if (rule->basis == Basis::Percent) {
                line.rate_ppm = rule->rate_ppm;
                line.tax = apply_rate(tx.amount, rule->rate_ppm);
            } else {
                // flat fee per line; reversed on credits, nothing on zero-amount lines
                line.tax = tx.amount > 0 ? rule->flat_cents : tx.amount < 0 ? -rule->flat_cents : 0;
            }
            result.total_tax += line.tax;
            result.lines.push_back(std::move(line));
        }
    }
    return result;
}

BatchResult calculate_batch(const TaxEngine& engine, const std::vector<Transaction>& txs,
                            unsigned threads) {
    BatchResult batch;
    batch.results.resize(txs.size());
    threads = std::max(1u, threads);
    const std::size_t chunk = (txs.size() + threads - 1) / threads;
    std::vector<std::thread> workers;
    for (unsigned t = 0; t < threads; ++t) {
        const std::size_t begin = t * chunk;
        const std::size_t end = std::min(txs.size(), begin + chunk);
        if (begin >= end) break;
        workers.emplace_back([&, begin, end] {
            for (std::size_t i = begin; i < end; ++i) batch.results[i] = engine.calculate(txs[i]);
        });
    }
    for (auto& w : workers) w.join();

    // ordered map -> summary rows come out in a stable order regardless of thread count
    std::map<std::pair<std::string, std::string>, BatchSummaryRow> totals;
    for (const auto& r : batch.results) {
        batch.total_tax += r.total_tax;
        for (const auto& line : r.lines) {
            auto& row = totals[{line.jurisdiction, line.tax_type}];
            row.jurisdiction = line.jurisdiction;
            row.tax_type = line.tax_type;
            row.taxable += line.taxable;
            row.tax += line.tax;
            ++row.lines;
        }
    }
    for (auto& [key, row] : totals) batch.summary.push_back(row);
    return batch;
}

std::vector<Transaction> load_transactions_csv(const std::string& path) {
    const auto table = csv::read(path);
    std::vector<Transaction> txs;
    txs.reserve(table.rows.size());
    for (const auto& row : table.rows) {
        Transaction tx;
        tx.id = table.get(row, "id");
        tx.date = std::stoi(table.get(row, "date"));
        tx.jurisdiction = table.get(row, "jurisdiction");
        tx.product_category = table.get(row, "product_category");
        tx.amount = parse_cents(table.get(row, "amount"));
        tx.customer_type = table.get(row, "customer_type");
        txs.push_back(std::move(tx));
    }
    return txs;
}

void write_results_csv(const std::string& path, const std::vector<TaxResult>& results) {
    std::ofstream out(path);
    if (!out) throw std::runtime_error("cannot write " + path);
    out << "transaction_id,reference_version,rule_id,jurisdiction,tax_type,taxable,rate_percent,tax\n";
    for (const auto& r : results) {
        for (const auto& l : r.lines) {
            out << r.transaction_id << ',' << r.reference_version << ',' << l.rule_id << ','
                << l.jurisdiction << ',' << l.tax_type << ',' << format_cents(l.taxable) << ','
                << (l.basis == Basis::Percent ? format_ppm_as_percent(l.rate_ppm) : std::string("flat")) << ',' << format_cents(l.tax) << '\n';
        }
    }
}

void write_summary_csv(const std::string& path, const BatchResult& batch) {
    std::ofstream out(path);
    if (!out) throw std::runtime_error("cannot write " + path);
    out << "jurisdiction,tax_type,lines,taxable,tax\n";
    for (const auto& s : batch.summary)
        out << s.jurisdiction << ',' << s.tax_type << ',' << s.lines << ',' << format_cents(s.taxable)
            << ',' << format_cents(s.tax) << '\n';
    out << "TOTAL,,,," << format_cents(batch.total_tax) << '\n';
}

}  // namespace taxengine
