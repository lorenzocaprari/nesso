// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <parser/json_fields.hpp>

#include <parser/line_header.hpp>

#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>

#include <algorithm>
#include <cstddef>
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
    return {.time = HeaderString(document, "time"),
            .host = HeaderString(document, "host"),
            .level = HeaderString(document, "level"),
            .process = HeaderString(document, "process")};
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
