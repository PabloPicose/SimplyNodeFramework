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

// False for "", "0" and "false" in any case, like QVariant. Not std::tolower, which depends on the locale.
bool isTrueText(const std::string& text) noexcept
{
    constexpr std::string_view falseText = "false";
    if (text.empty() || text == "0") {
        return false;
    }
    if (text.size() != falseText.size()) {
        return true;
    }
    for (std::size_t i = 0; i < falseText.size(); ++i) {
        const char c = text[i];
        const char lower = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        if (lower != falseText[i]) {
            return true;
        }
    }
    return false;
}

std::optional<std::int64_t> parseInt64(const std::string& text) noexcept
{
    std::string_view number = trimmed(text);
    // std::from_chars does not accept a leading '+'.
    if (number.size() > 1 && number[0] == '+' && number[1] != '-') {
        number.remove_prefix(1);
    }

    std::int64_t value = 0;
    const char* begin = number.data();
    const char* end = begin + number.size();
    const auto result = std::from_chars(begin, end, value);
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
    char* end = nullptr;
    errno = 0;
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
    for (int precision = std::numeric_limits<double>::digits10; precision <= std::numeric_limits<double>::max_digits10;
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

Variant::Variant(unsigned value) noexcept : m_value(static_cast<std::int64_t>(value)) {}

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

Variant::Variant(std::vector<std::string> value) : m_value(std::move(value)) {}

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
                return isTrueText(v);
            } else {
                return defaultValue;
            }
        },
        m_value);
}

std::int64_t Variant::toInt64(std::int64_t defaultValue, bool* ok) const noexcept
{
    // get_if and not std::visit, which may throw.
    std::optional<std::int64_t> converted;
    if (const auto* integer = get<std::int64_t>()) {
        converted = *integer;
    } else if (const auto* flag = get<bool>()) {
        converted = *flag ? 1 : 0;
    } else if (const auto* real = get<double>()) {
        // Halves away from zero, like QVariant.
        const double rounded = std::round(*real);
        // [-2^63, 2^63): the cast is undefined outside of it. NaN fails both comparisons.
        if (rounded >= -9223372036854775808.0 && rounded < 9223372036854775808.0) {
            converted = static_cast<std::int64_t>(rounded);
        }
    } else if (const auto* text = get<std::string>()) {
        converted = parseInt64(*text);
    }

    if (ok) {
        *ok = converted.has_value();
    }
    return converted.value_or(defaultValue);
}

int Variant::toInt(int defaultValue, bool* ok) const noexcept
{
    bool converted = false;
    const std::int64_t value = toInt64(0, &converted);
    converted = converted && value >= INT_MIN && value <= INT_MAX;

    if (ok) {
        *ok = converted;
    }
    return converted ? static_cast<int>(value) : defaultValue;
}

double Variant::toDouble(double defaultValue, bool* ok) const noexcept
{
    std::optional<double> converted;
    if (const auto* real = get<double>()) {
        converted = *real;
    } else if (const auto* integer = get<std::int64_t>()) {
        converted = static_cast<double>(*integer);
    } else if (const auto* flag = get<bool>()) {
        converted = *flag ? 1.0 : 0.0;
    } else if (const auto* text = get<std::string>()) {
        converted = parseDouble(*text);
    }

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
            if constexpr (std::is_same_v<T, bool>) {
                return v ? "true" : "false";
            } else if constexpr (std::is_same_v<T, std::int64_t>) {
                return std::to_string(v);
            } else if constexpr (std::is_same_v<T, double>) {
                return formatDouble(v);
            } else if constexpr (std::is_same_v<T, std::string>) {
                return v;
            } else {
                return {};  // Null, ModelColor and lists have no text.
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
