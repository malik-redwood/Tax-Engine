// Exact money arithmetic. Amounts are integer cents; rates are integer parts per million (ppm),
// so 8.875% is 88'750 ppm. No floating point is used anywhere in tax calculation.
#pragma once
#include <cstdint>
#include <string>

namespace taxengine {

using Cents = std::int64_t;
using Ppm = std::int64_t;
inline constexpr Ppm kPpmPerUnit = 1'000'000;

// 128-bit integer (GCC/Clang extension) so amount x rate can never overflow.
__extension__ using Int128 = __int128;

// amount * rate, rounded half away from zero to the nearest cent.
// The 128-bit intermediate keeps the intermediate product exact for any realistic amount.
inline Cents apply_rate(Cents amount, Ppm rate_ppm) {
    const Int128 product = static_cast<Int128>(amount) * rate_ppm;
    const Int128 half = kPpmPerUnit / 2;
    const Int128 rounded = product >= 0 ? (product + half) / kPpmPerUnit
                                          : -((-product + half) / kPpmPerUnit);
    return static_cast<Cents>(rounded);
}

// "12.34" -> 1234, "-0.5" -> -50. Throws std::invalid_argument on malformed input.
Cents parse_cents(const std::string& text);
// "8.875" (percent) -> 88750 ppm.
Ppm parse_percent_to_ppm(const std::string& text);
std::string format_cents(Cents cents);
// 88750 ppm -> "8.8750"
std::string format_ppm_as_percent(Ppm ppm);

}  // namespace taxengine
