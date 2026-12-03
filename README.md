# taxengine: a rule-based transaction tax engine in modern C++

[![ci](https://github.com/<your-username>/tax-engine/actions/workflows/ci.yml/badge.svg)](https://github.com/<your-username>/tax-engine/actions/workflows/ci.yml)
![C++20](https://img.shields.io/badge/C%2B%2B-20-blue)
![platforms](https://img.shields.io/badge/platforms-Linux%20%7C%20macOS-lightgrey)

A high-volume tax calculation engine for telecom-style billing transactions, written in C++20. It
calculates taxes and fees across jurisdiction levels (federal, state and local) from
data-driven, effective-dated rate tables, and it can **swap in new tax reference data while a
batch is running, with no downtime**.

> **The tax rules in `data/` are illustrative.** The rates, fee names and exemptions are invented
> to exercise the engine. They are not real tax law for any jurisdiction.

## Highlights

- **Exact money.** Integer cents and integer parts-per-million rates, with a 128-bit intermediate.
  There's no floating point anywhere in the tax math.
- **Data-driven rules.** Adding a tax is a new CSV row, not a code change.
- **Zero-downtime refresh.** New rate tables are validated, then swapped in atomically while
  calculations continue.
- **Safe refreshes.** Overlapping date ranges that would double-tax, negative fees, bad dates and
  duplicate ids are all rejected before going live, with every error listed.
- **Deterministic and multithreaded.** Results and totals are identical for any thread count.
- **An audit trail.** Every result records the rate-table version and the rule behind each tax
  line.
- **Verified** by 47 hand-calculated unit-test checks, ThreadSanitizer runs (including a refresh
  in the middle of a batch), and CI on Linux and macOS.

## Example

$85.00 of wireless service in New York City (`T1` in `data/transactions_sample.csv`):

| Rule | Tax | Calculation |
|---|---|---|
| US-01 Federal service fee | $2.98 | 3.5% of $85.00 = $2.975, rounded half up |
| NY-01 State sales tax | $3.40 | 4% |
| NY-02 State telecom excise | $2.13 | 2.5% = $2.125, rounded half up |
| NY-03 E911 fee | $1.20 | flat per line |
| NYC-01 Local sales tax | $3.83 | 4.5% = $3.825, rounded half up |
| **Total** | **$13.54** | A refund of the same line produces exactly −$13.54 |

## Architecture

```
 rules_*.csv ──▶ load_rules_csv ──▶ ReferenceData::validate ──▶ ReferenceData::build
                                     (rejects bad tables,        (immutable snapshot,
                                      lists every error)          indexed by jurisdiction)
                                                                          │
                                                                          ▼  refresh(): one atomic swap
 transactions ──▶ calculate_batch ──▶ worker threads ──▶ TaxEngine::calculate
                  (fixed chunks,                          1. load ONE snapshot
                   ordered output)                        2. walk US → NY → NY-NYC
                                                          3. pick rules by date and category
                        │                                    (specific beats "*")
                        ▼                                 4. exemptions, then apply_rate()
          results.csv (line detail) + summary.csv (month-end totals that reconcile exactly)
```

| Design goal | How the engine meets it |
|---|---|
| **Exact money** | Amounts are `int64` cents and rates are `int64` parts per million (8.875% = 88,750 ppm). `amount × rate` uses a 128-bit intermediate, so it can't overflow. |
| **Explicit rounding** | Each tax line rounds half away from zero to the cent, so refunds reverse charges exactly. Inputs with more than two decimals are rejected, not silently rounded. |
| **Jurisdiction hierarchy** | A transaction in `NY-NYC` picks up rules at `US`, `NY` and `NY-NYC`. |
| **Specific beats general** | A category-specific rule (NYC accessories at 4.875%) overrides the `*` rule for the same tax type and level. |
| **Effective dating** | Rate changes take effect on exact dates. NY moves from 4% to 4.25% on Jan 1, 2027. |
| **Zero-downtime refresh** | Live data is an immutable snapshot behind an atomic shared pointer. Calculations in progress finish on the snapshot they started with, new ones use the new data, and a single transaction can never mix old and new rules. |
| **Portable concurrency** | Uses C++20 `std::atomic<std::shared_ptr>` where the standard library provides it, and an equivalent mutex-guarded pointer where it doesn't (Apple Clang's libc++). Both are tested under ThreadSanitizer. |
| **High volume** | Batches are split into fixed chunks across worker threads, and each result is written to its input position, so output order never depends on thread timing. |
| **Month-end close** | Totals by jurisdiction and tax type reconcile exactly to the line detail. |

## Results

On a 2-core Linux cloud container (Release build, GCC 13, 2,000,000 synthetic transactions).
Throughput on a shared machine varies from run to run, but the **total tax is identical every
time**:

```
Throughput (2000000 transactions)
  1 thread(s): ~0.5–1.45M tx/sec, total tax 100007808.64
  2 thread(s): ~0.9–2.1M  tx/sec, total tax 100007808.64 (matches single-thread)

Refresh during processing
  1,377,812 calculated with rules_2026Q4
    622,188 calculated with rules_2027Q1
  every result carries the single version it was calculated with; no errors, no pause
```

Validation catches a bad rate table before it goes live:

```
$ ./build/taxengine validate --rules data/rules_bad_refresh.csv
REJECTED: 3 error(s)
  - rule NJ-03: flat amount cannot be negative
  - rules NY-01 and NY-01C overlap in time for the same jurisdiction, tax type and category
  - rules NY-01C and NY-01B overlap in time for the same jurisdiction, tax type and category
```

## Build and run

Requires CMake 3.20+ and a C++20 compiler: GCC 11+, Clang 14+ or Apple Clang 15+. There are no
third-party dependencies.

```bash
# macOS: xcode-select --install && brew install cmake
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure          # 47 unit-test checks
```

Run the commands from the project folder, because the sample data paths are relative:

```bash
# validate a rate table before deploying it
./build/taxengine validate --rules data/rules_2027Q1.csv        # OK: 14 rules passed validation
./build/taxengine validate --rules data/rules_bad_refresh.csv   # REJECTED: 3 error(s)

# calculate a batch with line detail and a month-end summary
./build/taxengine calc --rules data/rules_2026Q4.csv --tx data/transactions_sample.csv \
    --out results.csv --summary summary.csv [--threads N]

# throughput benchmark, plus a reference-data refresh in the middle of a batch
./build/taxengine bench --rules data/rules_2026Q4.csv --refresh-rules data/rules_2027Q1.csv --n 2000000
```

Check for data races, with either snapshot implementation:

```bash
cmake -S . -B build-tsan -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS="-fsanitize=thread -g" \
      [-DTAXENGINE_FORCE_MUTEX_SNAPSHOT=ON]
cmake --build build-tsan -j && ctest --test-dir build-tsan
```

## Data formats

**Rules** (`data/rules_*.csv`):
`rule_id, jurisdiction, tax_type, product_category, basis, rate_percent, flat_amount, effective_from, effective_to, exempt_customer_type`

- `basis` is `PERCENT` (uses `rate_percent`, up to 4 decimals) or `FLAT_PER_LINE` (uses
  `flat_amount`, charged per line and reversed on credits).
- Dates are `YYYYMMDD` and inclusive. An empty `effective_to` means open-ended.
- `product_category` may be `*` to apply to every category.
- `exempt_customer_type` (for example `GOVERNMENT`) skips the rule for those customers and records
  the exemption on the result.

**Transactions** (`data/transactions_*.csv`):
`id, date, jurisdiction, product_category, amount, customer_type`. Negative amounts are credits
and refunds.

**Output.** `results.csv` has one row per tax line: transaction, rate-table version, rule,
jurisdiction, tax type, taxable amount, rate and tax. `summary.csv` has totals by jurisdiction and
tax type, plus a grand total.

## Project layout

```
include/taxengine/money.hpp           integer money and rate arithmetic, rounding, parsing
include/taxengine/types.hpp           Rule, Transaction, TaxLine, TaxResult
include/taxengine/reference_data.hpp  validated, immutable rule snapshot and lookup
include/taxengine/engine.hpp          engine, snapshot pointer, hot refresh, batch processing, CSV I/O
src/                                  implementations and the command-line tool
tests/test_main.cpp                   unit tests (expected values worked out by hand)
data/                                 illustrative rate tables and sample transactions
.github/workflows/ci.yml              Linux (GCC, Clang) and macOS builds, plus ThreadSanitizer
```

## Limitations and next steps

- **Illustrative rules only.** Real telecom taxation involves thousands of jurisdictions,
  tax-on-tax rules, caps and thresholds, and allocation across bundled services.
- **Simple CSV parsing**, with no quoted fields.
- **The jurisdiction is supplied with each transaction.** A real engine resolves it from a service
  address.
- **Natural extensions:** tax-on-tax and capped fees, a REST service wrapper (for example in Java,
  calling the engine), persisting the audit trail, and running two rate versions on the same batch
  to compare them before a refresh goes live.
