// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <parser/json_fields.hpp>

#include <parser/line_header.hpp>

#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>

#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nesso::parser
{

static void AppendPiece(std::string &out, std::string_view piece)
{
    if (piece.empty())
    {
        return;
    }
    if (!out.empty())
    {
        out.push_back(' ');
    }
    out.append(piece);
}

static auto ChildPath(const std::string &parent, std::string_view key) -> std::string
{
    std::string child;
    child.reserve(parent.size() + key.size() + 1);
    child.append(parent);
    child.push_back('.');
    child.append(key);
    return child;
}

static void AppendJsonValue(std::string &out, std::string path, const nlohmann::json &root)
{
    struct PendingValue
    {
        std::string path;
        const nlohmann::json *value = nullptr;
    };
    std::vector<PendingValue> pending;
    pending.push_back({.path = std::move(path), .value = &root});
    while (!pending.empty())
    {
        const PendingValue current = std::move(pending.back());
        pending.pop_back();
        const nlohmann::json &value = *current.value;
        if (value.is_null() || current.path.empty())
        {
            continue;
        }
        if (value.is_object())
        {
            std::vector<std::string> keys;
            keys.reserve(value.size());
            for (const auto &item : value.items())
            {
                keys.push_back(item.key());
            }
            std::ranges::sort(keys);
            for (std::size_t index = keys.size(); index > 0; --index)
            {
                const std::string &key = keys[index - 1];
                pending.push_back({.path = ChildPath(current.path, key), .value = &value.at(key)});
            }
            continue;
        }
        if (value.is_array())
        {
            for (std::size_t index = value.size(); index > 0; --index)
            {
                pending.push_back({.path = current.path, .value = &value.at(index - 1)});
            }
            continue;
        }
        if (value.is_string())
        {
            AppendPiece(out, current.path);
            AppendPiece(out, value.get_ref<const std::string &>());
            continue;
        }
        if (value.is_boolean() || value.is_number())
        {
            AppendPiece(out, current.path);
            AppendPiece(out, value.dump());
        }
    }
}

static auto HeaderString(const nlohmann::json &document, const char *key) -> std::string
{
    if (!document.is_object())
    {
        return {};
    }
    const auto found = document.find(key);
    if (found == document.end() || !found->is_string())
    {
        return {};
    }
    std::string text = found->get_ref<const std::string &>();
    if (text.empty())
    {
        return {};
    }
    return text;
}

// W3C trace and span ids of all zeros are the invalid id, so they are absent.
static auto ZeroId(std::string_view value) noexcept -> bool
{
    return value.find_first_not_of('0') == std::string_view::npos;
}

static auto FirstString(const nlohmann::json &object, std::initializer_list<const char *> keys) -> std::string
{
    for (const char *key : keys)
    {
        std::string text = HeaderString(object, key);
        if (!text.empty())
        {
            return text;
        }
    }
    return {};
}

static auto FirstId(const nlohmann::json &object, std::initializer_list<const char *> keys) -> std::string
{
    for (const char *key : keys)
    {
        std::string text = HeaderString(object, key);
        if (!text.empty() && !ZeroId(text))
        {
            return text;
        }
    }
    return {};
}

// A string under `attributes`, either a map or an OpenTelemetry key/value list.
static auto AttributeString(const nlohmann::json &owner, std::string_view name) -> std::string
{
    if (!owner.is_object())
    {
        return {};
    }
    const auto attributes = owner.find("attributes");
    if (attributes == owner.end())
    {
        return {};
    }
    if (attributes->is_object())
    {
        const auto found = attributes->find(name);
        if (found != attributes->end() && found->is_string())
        {
            std::string text = found->get_ref<const std::string &>();
            if (!text.empty())
            {
                return text;
            }
        }
        return {};
    }
    if (!attributes->is_array())
    {
        return {};
    }
    for (const nlohmann::json &entry : *attributes)
    {
        if (!entry.is_object() || HeaderString(entry, "key") != name)
        {
            continue;
        }
        const auto value = entry.find("value");
        if (value == entry.end())
        {
            continue;
        }
        std::string text = HeaderString(*value, "stringValue");
        if (text.empty() && value->is_string())
        {
            text = value->get_ref<const std::string &>();
        }
        if (!text.empty())
        {
            return text;
        }
    }
    return {};
}

static auto FirstIdFromAttributes(const nlohmann::json &owner, std::initializer_list<const char *> keys) -> std::string
{
    for (const char *key : keys)
    {
        std::string text = AttributeString(owner, key);
        if (!text.empty() && !ZeroId(text))
        {
            return text;
        }
    }
    return {};
}

static auto ChildObject(const nlohmann::json &document, const char *key) -> const nlohmann::json *
{
    if (!document.is_object())
    {
        return nullptr;
    }
    const auto found = document.find(key);
    if (found == document.end() || !found->is_object())
    {
        return nullptr;
    }
    return &*found;
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): field name, then the kept field text.
auto FlattenJsonLexicalText(const nlohmann::json &document, std::string_view json_field, std::string_view field_text)
    -> std::string
{
    if (!document.is_object())
    {
        return {};
    }
    std::string out;
    AppendPiece(out, json_field);
    AppendPiece(out, field_text);
    std::vector<std::string> keys;
    keys.reserve(document.size());
    for (const auto &item : document.items())
    {
        if (item.key() != json_field)
        {
            keys.push_back(item.key());
        }
    }
    std::ranges::sort(keys);
    for (const std::string &key : keys)
    {
        AppendJsonValue(out, key, document.at(key));
    }
    return out;
}

auto ReadJsonHeaderFields(const nlohmann::json &document) -> JsonHeaderFields
{
    JsonHeaderFields headers{.time = HeaderString(document, "time"),
                             .host = HeaderString(document, "host"),
                             .level = FirstString(document, {"level", "severity", "severityText"}),
                             .process = HeaderString(document, "process")};
    headers.service = FirstString(document, {"service", "service.name", "serviceName"});
    if (headers.service.empty())
    {
        if (const nlohmann::json *service = ChildObject(document, "service"); service != nullptr)
        {
            headers.service = HeaderString(*service, "name");
        }
    }
    if (headers.service.empty())
    {
        headers.service = AttributeString(document, "service.name");
    }
    if (headers.service.empty())
    {
        if (const nlohmann::json *resource = ChildObject(document, "resource"); resource != nullptr)
        {
            headers.service = FirstString(*resource, {"service.name", "serviceName"});
            if (headers.service.empty())
            {
                headers.service = AttributeString(*resource, "service.name");
            }
        }
    }
    headers.trace_id = FirstId(document, {"trace_id", "traceId", "traceID"});
    headers.span_id = FirstId(document, {"span_id", "spanId", "spanID"});
    if (headers.trace_id.empty())
    {
        headers.trace_id = FirstIdFromAttributes(document, {"trace_id", "traceId", "traceID"});
    }
    if (headers.span_id.empty())
    {
        headers.span_id = FirstIdFromAttributes(document, {"span_id", "spanId", "spanID"});
    }
    return headers;
}

void ApplyJsonHeaderFields(HeaderFields &fields, const JsonHeaderFields &json) noexcept
{
    if (!json.time.empty())
    {
        fields.time = json.time;
    }
    if (!json.host.empty())
    {
        fields.host = json.host;
    }
    if (!json.level.empty())
    {
        fields.level = json.level;
    }
    if (!json.process.empty())
    {
        fields.process = json.process;
    }
    if (!json.service.empty())
    {
        fields.service = json.service;
    }
    if (!json.trace_id.empty())
    {
        fields.trace_id = json.trace_id;
    }
    if (!json.span_id.empty())
    {
        fields.span_id = json.span_id;
    }
}

} // namespace nesso::parser
