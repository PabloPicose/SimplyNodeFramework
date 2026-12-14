#include "SNFCore/Variant.h"

#include <cerrno>
#include <charconv>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <locale>
#include <optional>
#include <sstream>
#include <string_view>
#include <system_error>
#include <type_traits>

namespace snf {

namespace {

std::string_view trimmed(const std::string& text)
{
    constexpr const char* whitespace = " \t\n\r\f\v";
    const auto first = text.find_first_not_of(whitespace);
    if (first == std::string::npos) {
        return {};
    }
    return std::string_view(text).substr(first, text.find_last_not_of(whitespace) - first + 1);
}

std::optional<std::int64_t> parseInt64(const std::string& text) noexcept
{
    std::string_view number = trimmed(text);
    // std::from_chars does not accept a leading '+'.
    if (number.size() > 1 && number[0] == '+' && number[1] != '-') {
        number.remove_prefix(1);
    }

    std::int64_t value   = 0;
    const char*  end     = number.data() + number.size();
    const auto   result  = std::from_chars(number.data(), end, value);
    if (result.ec != std::errc() || result.ptr != end) {
        return std::nullopt;
    }
    return value;
}

std::optional<double> parseDouble(const std::string& text) noexcept
{
    const std::string_view number = trimmed(text);
    if (number.empty()) {
        return std::nullopt;
    }

    // strtod and not std::from_chars: libc++ (Emscripten) lacks the floating point overloads.
    char* end          = nullptr;
    errno              = 0;
    const double value = std::strtod(number.data(), &end);
    if (end != number.data() + number.size()) {
        return std::nullopt;
    }
    // ERANGE is also set for representable subnormal values, which are accepted.
    if (errno == ERANGE && (std::isinf(value) || value == 0.0)) {
        return std::nullopt;
    }
    return value;
}

std::string formatDouble(double value)
{
    // std::to_chars alone would write 275000000.0 as "2.75e+08".
    constexpr double largestExactInteger = 9007199254740992.0;  // 2^53
    if (std::trunc(value) == value && std::abs(value) <= largestExactInteger) {
        return std::to_string(static_cast<std::int64_t>(value));
    }

    // The first precision that reads back as the same value. Not std::to_chars: GCC 8 lacks it for doubles,
    // and every compiler must produce the same text.
    std::string text;
    for (int precision = std::numeric_limits<double>::digits10;
         precision <= std::numeric_limits<double>::max_digits10;
         ++precision) {
        std::ostringstream output;
        output.imbue(std::locale::classic());
        output.precision(precision);
        output << value;
        text = output.str();

        std::istringstream input(text);
        input.imbue(std::locale::classic());
        double readBack = 0.0;
        if (input >> readBack && readBack == value) {
            break;
        }
    }
    return text;
}

}  // namespace

// ── Constructors ──────────────────────────────────────────────────────────────

Variant::Variant(bool value) noexcept
    : m_value(value)
{
}

Variant::Variant(int value) noexcept
    : m_value(static_cast<std::int64_t>(value))
{
}

Variant::Variant(unsigned value) noexcept
    : m_value(static_cast<std::int64_t>(value))
{
}

Variant::Variant(std::int64_t value) noexcept
    : m_value(value)
{
}

Variant::Variant(double value) noexcept
    : m_value(value)
{
}

Variant::Variant(std::string value)
    : m_value(std::move(value))
{
}

Variant::Variant(const char* value)
    : m_value(value ? std::string(value) : std::string())
{
}

Variant::Variant(ModelColor value) noexcept
    : m_value(value)
{
}

Variant::Variant(std::vector<std::string> value)
    : m_value(std::move(value))
{
}

// ── Type query ────────────────────────────────────────────────────────────────

Variant::Type Variant::type() const noexcept
{
    return std::visit(
        [](const auto& v) -> Type {
            using T = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<T, std::monostate>) return Type::Null;
            if constexpr (std::is_same_v<T, bool>) return Type::Bool;
            if constexpr (std::is_same_v<T, std::int64_t>) return Type::Int64;
            if constexpr (std::is_same_v<T, double>) return Type::Double;
            if constexpr (std::is_same_v<T, std::string>) return Type::String;
            if constexpr (std::is_same_v<T, ModelColor>) return Type::Color;
            if constexpr (std::is_same_v<T, std::vector<std::string>>) return Type::StringList;
        },
        m_value);
}

bool Variant::isNull() const noexcept
{
    return holds<std::monostate>();
}

bool Variant::isValid() const noexcept
{
    return ! isNull();
}

// ── Conversion helpers ────────────────────────────────────────────────────────

bool Variant::toBool(bool defaultValue) const noexcept
{
    return std::visit(
        [defaultValue](const auto& v) -> bool {
            using T = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<T, bool>) {
                return v;
            } else if constexpr (std::is_same_v<T, std::int64_t>) {
                return v != 0;
            } else if constexpr (std::is_same_v<T, double>) {
                return v != 0.0;
            } else if constexpr (std::is_same_v<T, std::string>) {
                return v == "true" || v == "1";
            } else {
                return defaultValue;
            }
        },
        m_value);
}

std::int64_t Variant::toInt64(std::int64_t defaultValue, bool* ok) const noexcept
{
    const std::optional<std::int64_t> converted = std::visit(
        [](const auto& v) -> std::optional<std::int64_t> {
            using T = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<T, std::int64_t>) {
                return v;
            } else if constexpr (std::is_same_v<T, bool>) {
                return v ? 1 : 0;
            } else if constexpr (std::is_same_v<T, double>) {
                // [-2^63, 2^63): the cast is undefined outside of it. NaN fails both comparisons.
                if (v >= -9223372036854775808.0 && v < 9223372036854775808.0) {
                    return static_cast<std::int64_t>(v);
                }
                return std::nullopt;
            } else if constexpr (std::is_same_v<T, std::string>) {
                return parseInt64(v);
            } else {
                return std::nullopt;
            }
        },
        m_value);

    if (ok) {
        *ok = converted.has_value();
    }
    return converted.value_or(defaultValue);
}

int Variant::toInt(int defaultValue, bool* ok) const noexcept
{
    bool               converted = false;
    const std::int64_t value     = toInt64(0, &converted);
    converted                    = converted && value >= INT_MIN && value <= INT_MAX;

    if (ok) {
        *ok = converted;
    }
    return converted ? static_cast<int>(value) : defaultValue;
}

double Variant::toDouble(double defaultValue, bool* ok) const noexcept
{
    const std::optional<double> converted = std::visit(
        [](const auto& v) -> std::optional<double> {
            using T = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<T, double>) {
                return v;
            } else if constexpr (std::is_same_v<T, std::int64_t>) {
                return static_cast<double>(v);
            } else if constexpr (std::is_same_v<T, bool>) {
                return v ? 1.0 : 0.0;
            } else if constexpr (std::is_same_v<T, std::string>) {
                return parseDouble(v);
            } else {
                return std::nullopt;
            }
        },
        m_value);

    if (ok) {
        *ok = converted.has_value();
    }
    return converted.value_or(defaultValue);
}

std::string Variant::toString() const
{
    return std::visit(
        [](const auto& v) -> std::string {
            using T = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<T, std::monostate>) {
                return {};
            } else if constexpr (std::is_same_v<T, bool>) {
                return v ? "true" : "false";
            } else if constexpr (std::is_same_v<T, std::int64_t>) {
                return std::to_string(v);
            } else if constexpr (std::is_same_v<T, double>) {
                return formatDouble(v);
            } else if constexpr (std::is_same_v<T, std::string>) {
                return v;
            } else if constexpr (std::is_same_v<T, ModelColor> || std::is_same_v<T, std::vector<std::string>>) {
                return {};
            }
        },
        m_value);
}

ModelColor Variant::toColor() const noexcept
{
    if (const auto* c = get<ModelColor>()) {
        return *c;
    }
    return {};
}

std::vector<std::string> Variant::toStringList() const
{
    if (const auto* list = get<std::vector<std::string>>()) {
        return *list;
    }
    if (const auto* text = get<std::string>()) {
        return {*text};
    }
    return {};
}

// ── Comparison ────────────────────────────────────────────────────────────────

bool Variant::operator==(const Variant& other) const
{
    return m_value == other.m_value;
}

bool Variant::operator!=(const Variant& other) const
{
    return ! (*this == other);
}

}  // namespace snf
