#include "SNFJson/JsonVariant.h"

#include "SNFJson/JsonArray.h"

#include <climits>
#include <string>
#include <vector>

namespace snf {

Variant toVariant(const JsonValue& value)
{
    if (value.isBool()) {
        return value.asBool();
    }
    // Before isInteger(), which is also true for unsigned numbers.
    if (value.isUnsigned()) {
        const unsigned long long number = value.asUInt64();
        if (number > static_cast<unsigned long long>(INT64_MAX)) {
            return static_cast<double>(number);
        }
        return static_cast<std::int64_t>(number);
    }
    if (value.isInteger()) {
        return static_cast<std::int64_t>(value.asInt64());
    }
    if (value.isFloat()) {
        return value.asDouble();
    }
    if (value.isString()) {
        return value.asString();
    }
    if (value.isArray()) {
        std::vector<std::string> list;
        for (const auto& item : value.asArray().values()) {
            list.push_back(toVariant(item).toString());
        }
        return list;
    }
    return {};
}

JsonValue toJsonValue(const Variant& value)
{
    switch (value.type()) {
        case Variant::Type::Bool:
            return value.toBool();
        case Variant::Type::Int64:
            return static_cast<long long>(value.toInt64());
        case Variant::Type::Double:
            return value.toDouble();
        case Variant::Type::String:
            return value.toString();
        case Variant::Type::StringList: {
            JsonArray array;
            for (const auto& item : value.toStringList()) {
                array.append(item);
            }
            return array;
        }
        case Variant::Type::Null:
        case Variant::Type::Color:
            break;
    }
    return nullptr;
}

}  // namespace snf
