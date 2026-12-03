#include "taxengine/money.hpp"

#include <cctype>
#include <stdexcept>

namespace taxengine {
namespace {

// Parses "[-]digits[.fraction]" into an integer scaled by 10^scale. Rejects extra decimal
// places instead of silently rounding them away.
std::int64_t parse_scaled(const std::string& text, int scale, const char* what) {
    if (text.empty()) throw std::invalid_argument(std::string("empty ") + what);
    std::size_t i = 0;
    bool negative = false;
    if (text[0] == '-' || text[0] == '+') { negative = text[0] == '-'; i = 1; }
    std::int64_t whole = 0, frac = 0;
    int frac_digits = 0;
    bool seen_dot = false, seen_digit = false;
    for (; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '.' && !seen_dot) { seen_dot = true; continue; }
        if (!std::isdigit(static_cast<unsigned char>(c)))
            throw std::invalid_argument(std::string("bad ") + what + ": '" + text + "'");
        seen_digit = true;
        if (seen_dot) {
            if (++frac_digits > scale)
                throw std::invalid_argument(std::string("too many decimals in ") + what + ": '" + text + "'");
            frac = frac * 10 + (c - '0');
        } else {
            whole = whole * 10 + (c - '0');
        }
    }
    if (!seen_digit) throw std::invalid_argument(std::string("bad ") + what + ": '" + text + "'");
    for (int k = frac_digits; k < scale; ++k) frac *= 10;
    std::int64_t factor = 1;
    for (int k = 0; k < scale; ++k) factor *= 10;
    const std::int64_t value = whole * factor + frac;
    return negative ? -value : value;
}

}  // namespace

Cents parse_cents(const std::string& text) { return parse_scaled(text, 2, "amount"); }

Ppm parse_percent_to_ppm(const std::string& text) {
    // percent with up to 4 decimals: 8.875% -> 88750 ppm (1% = 10'000 ppm)
    return parse_scaled(text, 4, "percent");
}

std::string format_cents(Cents cents) {
    const bool negative = cents < 0;
    const std::uint64_t abs = negative ? static_cast<std::uint64_t>(-(cents + 1)) + 1
                                       : static_cast<std::uint64_t>(cents);
    std::string frac = std::to_string(abs % 100);
    if (frac.size() < 2) frac.insert(0, "0");
    return (negative ? "-" : "") + std::to_string(abs / 100) + "." + frac;
}

std::string format_ppm_as_percent(Ppm ppm) {
    std::string frac = std::to_string(ppm % 10000);
    while (frac.size() < 4) frac.insert(0, "0");
    return std::to_string(ppm / 10000) + "." + frac;
}

}  // namespace taxengine
