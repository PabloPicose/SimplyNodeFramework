#pragma once

/**
 * @file JsonVariant.h
 * @brief Conversion between snf::JsonValue and snf::Variant.
 */

#include "SNFCore/Variant.h"
#include "SNFJson/JsonValue.h"

namespace snf {

/**
 * @brief Converts a JSON value to a Variant.
 *
 * - Boolean → Bool
 * - Integer → Int64; Double if it does not fit
 * - Float   → Double
 * - String  → String
 * - Array   → StringList, each item converted and read with Variant::toString();
 *             nested arrays, objects and nulls become empty strings
 * - Null and Object → Null
 */
Variant toVariant(const JsonValue& value);

/**
 * @brief Converts a Variant to a JSON value.
 *
 * Bool, Int64, Double and String keep their type and StringList becomes an array of strings.
 * Null and Color become null.
 */
JsonValue toJsonValue(const Variant& value);

}  // namespace snf
