#pragma once
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include <version>

#include "taxengine/reference_data.hpp"

// std::atomic<std::shared_ptr> is C++20, but not every standard library ships it yet (notably
// libc++, used by Apple Clang). Where it is missing, a mutex-guarded pointer gives the same
// guarantees: one consistent snapshot per load, and an all-at-once swap on store.
#if defined(__cpp_lib_atomic_shared_ptr) && __cpp_lib_atomic_shared_ptr >= 201711L && \
    !defined(TAXENGINE_FORCE_MUTEX_SNAPSHOT)
#define TAXENGINE_ATOMIC_SHARED_PTR 1
#else
#define TAXENGINE_ATOMIC_SHARED_PTR 0
#endif

namespace taxengine {

template <class T>
class SnapshotPtr {
public:
    explicit SnapshotPtr(std::shared_ptr<T> p) : ptr_(std::move(p)) {}

#if TAXENGINE_ATOMIC_SHARED_PTR
    std::shared_ptr<T> load() const { return ptr_.load(std::memory_order_acquire); }
    void store(std::shared_ptr<T> p) { ptr_.store(std::move(p), std::memory_order_release); }

private:
    std::atomic<std::shared_ptr<T>> ptr_;
#else
    std::shared_ptr<T> load() const {
        std::lock_guard lock(mutex_);
        return ptr_;
    }
    void store(std::shared_ptr<T> p) {
        {
            std::lock_guard lock(mutex_);
            ptr_.swap(p);
        }
        // p now holds the old snapshot; it is released here, outside the lock
    }

private:
    mutable std::mutex mutex_;
    std::shared_ptr<T> ptr_;
#endif
};

// Jurisdiction levels from broadest to most specific: "NY-NYC" -> {"US", "NY", "NY-NYC"}.
std::vector<std::string> jurisdiction_levels(const std::string& jurisdiction);

class TaxEngine {
public:
    explicit TaxEngine(std::shared_ptr<const ReferenceData> data);

    TaxResult calculate(const Transaction& tx) const;

    // Swap in new reference data with no downtime. Calculations already running keep the
    // snapshot they started with; new calculations see the new one. The swap is atomic.
    void refresh(std::shared_ptr<const ReferenceData> data);

    std::shared_ptr<const ReferenceData> snapshot() const { return data_.load(); }

private:
    SnapshotPtr<const ReferenceData> data_;
};

struct BatchSummaryRow {
    std::string jurisdiction;
    std::string tax_type;
    Cents taxable = 0;
    Cents tax = 0;
    std::size_t lines = 0;
};

struct BatchResult {
    std::vector<TaxResult> results;          // same order as the input
    std::vector<BatchSummaryRow> summary;    // totals by jurisdiction and tax type
    Cents total_tax = 0;
};

// Calculates a batch across worker threads. Output order and totals do not depend on the
// number of threads.
BatchResult calculate_batch(const TaxEngine& engine, const std::vector<Transaction>& txs,
                            unsigned threads);

std::vector<Transaction> load_transactions_csv(const std::string& path);
void write_results_csv(const std::string& path, const std::vector<TaxResult>& results);
void write_summary_csv(const std::string& path, const BatchResult& batch);

}  // namespace taxengine
