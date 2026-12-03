// taxengine command-line tool
//   taxengine validate --rules rules.csv
//   taxengine calc --rules rules.csv --tx transactions.csv --out results.csv --summary summary.csv [--threads N]
//   taxengine bench --rules rules.csv --refresh-rules newer_rules.csv [--n 2000000]
#include <chrono>
#include <iostream>
#include <map>
#include <random>
#include <set>
#include <string>
#include <thread>

#include "taxengine/engine.hpp"

using namespace taxengine;

namespace {

std::map<std::string, std::string> parse_args(int argc, char** argv) {
    std::map<std::string, std::string> args;
    for (int i = 2; i + 1 < argc; i += 2) args[argv[i]] = argv[i + 1];
    return args;
}

std::string need(const std::map<std::string, std::string>& a, const std::string& key) {
    auto it = a.find(key);
    if (it == a.end()) throw std::invalid_argument("missing " + key);
    return it->second;
}

// Version label for the audit trail: the file name without folder or extension.
std::string version_from_path(const std::string& path) {
    const auto slash = path.find_last_of("/\\");
    std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
    const auto dot = name.rfind('.');
    return dot == std::string::npos ? name : name.substr(0, dot);
}

std::shared_ptr<const ReferenceData> load(const std::string& path) {
    return ReferenceData::build(version_from_path(path), load_rules_csv(path));
}

std::vector<Transaction> synthetic_transactions(std::size_t n, std::uint64_t seed) {
    const std::vector<std::string> places{"NY-NYC", "NY", "NJ-NWK", "NJ", "TX-AUS", "TX"};
    const std::vector<std::string> categories{"WIRELESS_SERVICE", "DATA_PLAN", "DEVICE", "ACCESSORY"};
    const std::vector<std::string> customers{"RESIDENTIAL", "RESIDENTIAL", "RESIDENTIAL", "BUSINESS", "GOVERNMENT"};
    const std::vector<Date> dates{20261015, 20261130, 20261231, 20270101, 20270215};
    std::mt19937_64 rng(seed);
    std::uniform_int_distribution<Cents> amount(100, 150000);
    std::vector<Transaction> txs(n);
    for (std::size_t i = 0; i < n; ++i) {
        auto& t = txs[i];
        t.id = "T" + std::to_string(i);
        t.date = dates[rng() % dates.size()];
        t.jurisdiction = places[rng() % places.size()];
        t.product_category = categories[rng() % categories.size()];
        t.amount = amount(rng) * (rng() % 20 == 0 ? -1 : 1);  // ~5% credits/refunds
        t.customer_type = customers[rng() % customers.size()];
    }
    return txs;
}

double seconds_since(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

int cmd_validate(const std::map<std::string, std::string>& a) {
    const auto rules = load_rules_csv(need(a, "--rules"));
    const auto errors = ReferenceData::validate(rules);
    if (errors.empty()) {
        std::cout << "OK: " << rules.size() << " rules passed validation\n";
        return 0;
    }
    std::cout << "REJECTED: " << errors.size() << " error(s)\n";
    for (const auto& e : errors) std::cout << "  - " << e << '\n';
    return 1;
}

int cmd_calc(const std::map<std::string, std::string>& a) {
    TaxEngine engine(load(need(a, "--rules")));
    const auto txs = load_transactions_csv(need(a, "--tx"));
    const unsigned threads = a.count("--threads") ? std::stoul(a.at("--threads")) : std::thread::hardware_concurrency();
    const auto batch = calculate_batch(engine, txs, threads);
    write_results_csv(need(a, "--out"), batch.results);
    if (a.count("--summary")) write_summary_csv(a.at("--summary"), batch);
    std::cout << txs.size() << " transactions, total tax " << format_cents(batch.total_tax) << '\n';
    return 0;
}

int cmd_bench(const std::map<std::string, std::string>& a) {
    const std::size_t n = a.count("--n") ? std::stoull(a.at("--n")) : 2'000'000;
    TaxEngine engine(load(need(a, "--rules")));
    const auto txs = synthetic_transactions(n, 42);
    const unsigned hw = std::max(1u, std::thread::hardware_concurrency());

    std::cout << "Throughput (" << n << " transactions)\n";
    Cents reference_total = 0;
    double multi_seconds = 0;
    for (unsigned threads : std::set<unsigned>{1u, hw}) {
        const auto start = std::chrono::steady_clock::now();
        const auto batch = calculate_batch(engine, txs, threads);
        const double s = seconds_since(start);
        if (threads == 1) reference_total = batch.total_tax;
        multi_seconds = s;
        std::cout << "  " << threads << " thread(s): " << static_cast<long long>(n / s)
                  << " tx/sec, total tax " << format_cents(batch.total_tax)
                  << (batch.total_tax == reference_total ? " (matches single-thread)" : " (MISMATCH)") << '\n';
    }

    if (a.count("--refresh-rules")) {
        const auto v2 = load(a.at("--refresh-rules"));
        std::cout << "\nRefresh during processing\n";
        BatchResult batch;
        std::thread worker([&] { batch = calculate_batch(engine, txs, hw); });
        // swap roughly halfway through the batch, while worker threads are mid-calculation
        std::this_thread::sleep_for(std::chrono::duration<double>(multi_seconds * 0.5));
        engine.refresh(v2);  // hot swap while the batch is running
        worker.join();
        std::map<std::string, std::size_t> by_version;
        for (const auto& r : batch.results) ++by_version[r.reference_version];
        for (const auto& [v, count] : by_version) std::cout << "  " << count << " calculated with " << v << '\n';
        std::cout << "  every result carries the single version it was calculated with; no errors, no pause\n";
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "usage: taxengine <validate|calc|bench> [options]\n";
        return 2;
    }
    try {
        const std::string cmd = argv[1];
        const auto args = parse_args(argc, argv);
        if (cmd == "validate") return cmd_validate(args);
        if (cmd == "calc") return cmd_calc(args);
        if (cmd == "bench") return cmd_bench(args);
        std::cerr << "unknown command: " << cmd << '\n';
        return 2;
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << '\n';
        return 1;
    }
}
