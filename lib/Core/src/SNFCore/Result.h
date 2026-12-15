#pragma once

/**
 * @file Result.h
 * @brief Value-or-error return type for C++17 builds.
 * @ingroup SNFCore
 */

#include <cstddef>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <variant>

namespace snf {

/**
 * @class BadResultAccess
 * @ingroup SNFCore
 * @brief Thrown when the side that a Result does not hold is accessed.
 */
class BadResultAccess : public std::logic_error
{
public:
    using std::logic_error::logic_error;
};

/**
 * @class Result
 * @ingroup SNFCore
 * @brief Holds either a value of type @p T or an error of type @p E.
 *
 * For failures that are expected and whose cause matters to the caller. Build it
 * with ok() or err(); @p T and @p E may be the same type.
 *
 * @code
 * auto result = snf::JsonDocument::tryParse(text);
 * if (!result) {
 *     std::cerr << result.error().what() << '\n';
 *     return;
 * }
 * const snf::JsonDocument& document = result.value();
 * @endcode
 */
template <typename T, typename E>
class [[nodiscard]] Result
{
public:
    using value_type = T;
    using error_type = E;

    /** @brief Builds a successful result. */
    static Result ok(T value) { return Result(std::in_place_index<0>, std::move(value)); }

    /** @brief Builds a failed result. */
    static Result err(E error) { return Result(std::in_place_index<1>, std::move(error)); }

    bool isOk() const noexcept { return m_data.index() == 0; }
    bool isErr() const noexcept { return ! isOk(); }
    explicit operator bool() const noexcept { return isOk(); }

    /**
     * @brief Returns the value.
     * @throws BadResultAccess if this result holds an error.
     */
    T& value() &
    {
        requireValue();
        return *std::get_if<0>(&m_data);
    }

    const T& value() const&
    {
        requireValue();
        return *std::get_if<0>(&m_data);
    }

    T&& value() &&
    {
        requireValue();
        return std::move(*std::get_if<0>(&m_data));
    }

    /**
     * @brief Returns the error.
     * @throws BadResultAccess if this result holds a value.
     */
    E& error() &
    {
        requireError();
        return *std::get_if<1>(&m_data);
    }

    const E& error() const&
    {
        requireError();
        return *std::get_if<1>(&m_data);
    }

    E&& error() &&
    {
        requireError();
        return std::move(*std::get_if<1>(&m_data));
    }

    /** @brief Returns the value, or @p fallback if this result holds an error. */
    T valueOr(T fallback) const& { return isOk() ? *std::get_if<0>(&m_data) : std::move(fallback); }

    T valueOr(T fallback) && { return isOk() ? std::move(*std::get_if<0>(&m_data)) : std::move(fallback); }

    /**
     * @brief Applies @p function to the value; an error is passed on unchanged.
     * @p function must return a value, not @c void.
     */
    template <typename F>
    auto map(F&& function) const -> Result<std::decay_t<std::invoke_result_t<F, const T&>>, E>
    {
        using Mapped = Result<std::decay_t<std::invoke_result_t<F, const T&>>, E>;
        if (isErr()) {
            return Mapped::err(*std::get_if<1>(&m_data));
        }

        return Mapped::ok(std::forward<F>(function)(*std::get_if<0>(&m_data)));
    }

    /**
     * @brief Like map(), for a @p function that can fail itself.
     * @p function must return a Result with the same error type.
     */
    template <typename F>
    auto andThen(F&& function) const -> std::decay_t<std::invoke_result_t<F, const T&>>
    {
        using Next = std::decay_t<std::invoke_result_t<F, const T&>>;
        static_assert(std::is_same_v<typename Next::error_type, E>,
                      "andThen() needs a function returning a Result with the same error type");
        if (isErr()) {
            return Next::err(*std::get_if<1>(&m_data));
        }

        return std::forward<F>(function)(*std::get_if<0>(&m_data));
    }

private:
    template <std::size_t Index, typename U>
    Result(std::in_place_index_t<Index> index, U&& data) : m_data(index, std::forward<U>(data))
    {
    }

    void requireValue() const
    {
        if (isErr()) {
            throw BadResultAccess("snf::Result holds an error, not a value");
        }
    }

    void requireError() const
    {
        if (isOk()) {
            throw BadResultAccess("snf::Result holds a value, not an error");
        }
    }

private:
    std::variant<T, E> m_data;
};

/**
 * @class Result<void, E>
 * @ingroup SNFCore
 * @brief Result of an operation that returns nothing when it succeeds.
 *
 * value() does nothing on success and throws BadResultAccess on error, so that a caller who wants
 * exceptions can write `result.value();`. map() and andThen() take a function without arguments.
 */
template <typename E>
class [[nodiscard]] Result<void, E>
{
public:
    using value_type = void;
    using error_type = E;

    /** @brief Builds a successful result. */
    static Result ok() { return Result(); }

    /** @brief Builds a failed result. */
    static Result err(E error) { return Result(std::move(error)); }

    bool isOk() const noexcept { return ! m_error.has_value(); }
    bool isErr() const noexcept { return m_error.has_value(); }
    explicit operator bool() const noexcept { return isOk(); }

    /** @brief Does nothing on success. @throws BadResultAccess if this result holds an error. */
    void value() const
    {
        if (isErr()) {
            throw BadResultAccess("snf::Result holds an error, not a value");
        }
    }

    /**
     * @brief Returns the error.
     * @throws BadResultAccess if this result is successful.
     */
    E& error() &
    {
        requireError();
        return *m_error;
    }

    const E& error() const&
    {
        requireError();
        return *m_error;
    }

    E&& error() &&
    {
        requireError();
        return std::move(*m_error);
    }

    /**
     * @brief Calls @p function on success; an error is passed on unchanged.
     * @p function takes no arguments and must return a value, not @c void.
     */
    template <typename F>
    auto map(F&& function) const -> Result<std::decay_t<std::invoke_result_t<F>>, E>
    {
        using Mapped = Result<std::decay_t<std::invoke_result_t<F>>, E>;
        if (isErr()) {
            return Mapped::err(*m_error);
        }

        return Mapped::ok(std::forward<F>(function)());
    }

    /**
     * @brief Like map(), for a @p function that can fail itself.
     * @p function takes no arguments and must return a Result with the same error type.
     */
    template <typename F>
    auto andThen(F&& function) const -> std::decay_t<std::invoke_result_t<F>>
    {
        using Next = std::decay_t<std::invoke_result_t<F>>;
        static_assert(std::is_same_v<typename Next::error_type, E>,
                      "andThen() needs a function returning a Result with the same error type");
        if (isErr()) {
            return Next::err(*m_error);
        }

        return std::forward<F>(function)();
    }

private:
    Result() = default;
    explicit Result(E error) : m_error(std::move(error)) {}

    void requireError() const
    {
        if (isOk()) {
            throw BadResultAccess("snf::Result holds a value, not an error");
        }
    }

private:
    std::optional<E> m_error;  ///< Empty when the result is successful.
};

}  // namespace snf
