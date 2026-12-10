// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <catch2/catch_all.hpp>
#include <nlohmann/json.hpp>
#include <parser/json_fields.hpp>
#include <parser/line_header.hpp>
#include <parser/line_structure.hpp>

#include <string>
#include <string_view>

using nesso::parser::ApplyJsonHeaderFields;
using nesso::parser::FlattenJsonLexicalText;
using nesso::parser::HeaderFields;
using nesso::parser::JsonHeaderFields;
using nesso::parser::LineStructure;
using nesso::parser::ReadHeaderFields;
using nesso::parser::ReadJsonHeaderFields;
using nesso::parser::SplitLineStructure;
using nesso::parser::SplitLogLine;

TEST_CASE("JSON lexical text keeps the selected field first and flattens the rest", "[json_fields][parser][Unit]")
{
    const auto document = nlohmann::json::parse(R"({
        "z": "last",
        "message": "packet timeout",
        "pid": 42,
        "level": "INFO",
        "component": "dfs.DataNode",
        "ok": false,
        "gone": null,
        "tags": ["a", "b"],
        "error": {"type": "Timeout", "code": 7},
        "service": "hdfs",
        "nested": [{"level": "DEBUG"}, null, true]
    })");

    const std::string lexical = FlattenJsonLexicalText(document, "message", "packet timeout");
    CHECK(lexical == "message packet timeout component dfs.DataNode error.code 7 error.type Timeout "
                     "level INFO nested.level DEBUG nested true ok false pid 42 service hdfs tags a tags b z last");

    const JsonHeaderFields headers = ReadJsonHeaderFields(document);
    CHECK(headers.level == "INFO");
    CHECK(headers.time.empty());
    CHECK(headers.host.empty());
    CHECK(headers.process.empty());
}

TEST_CASE("JSON numbers booleans and empty strings are lexical text and not header slots",
          "[json_fields][parser][Unit]")
{
    const auto document = nlohmann::json::parse(R"({
        "msg": "kept",
        "message": "other",
        "pid": 1.5,
        "flag": true,
        "note": "",
        "level": 3,
        "process": ["sshd"],
        "host": null,
        "time": " "
    })");

    CHECK(FlattenJsonLexicalText(document, "msg", "kept") ==
          "msg kept flag true level 3 message other note pid 1.5 process sshd time  ");

    const JsonHeaderFields headers = ReadJsonHeaderFields(document);
    CHECK(headers.level.empty());
    CHECK(headers.process.empty());
    CHECK(headers.host.empty());
    CHECK(headers.time == " ");
    CHECK(ReadJsonHeaderFields(nlohmann::json::parse("[]")).level.empty());
    CHECK(FlattenJsonLexicalText(nlohmann::json::parse("[1]"), "message", "kept").empty());
}

TEST_CASE("a JSON level overlays HeaderFields without a second cut", "[json_fields][parser][Unit]")
{
    const std::string message = "Jun 14 15:16:01 combo ERROR cron[12]: job failed";
    const HeaderFields named = ReadHeaderFields(message);
    CHECK(named.level == "ERROR");
    const LineStructure structure = SplitLineStructure(message);
    CHECK(structure.fields.level == "ERROR");
    CHECK(structure.parts.message == SplitLogLine(message).message);
    CHECK(nesso::parser::HEADER_RULE_VERSION == "message-v1");

    HeaderFields overlaid = named;
    const JsonHeaderFields json{.time = {}, .host = "json-host", .level = "WARN", .process = "json-proc"};
    ApplyJsonHeaderFields(overlaid, json);
    CHECK(overlaid.time == named.time);
    CHECK(overlaid.host == "json-host");
    CHECK(overlaid.level == "WARN");
    CHECK(overlaid.process == "json-proc");
    CHECK(SplitLogLine(message).message.starts_with("ERROR"));
    CHECK(ReadHeaderFields(message).level == "ERROR");

    const std::string prose = "ERROR disk full";
    HeaderFields plain = ReadHeaderFields(prose);
    CHECK(plain.level.empty());
    CHECK(SplitLogLine(prose).message == prose);
    const JsonHeaderFields info{.time = {}, .host = {}, .level = "INFO", .process = {}};
    ApplyJsonHeaderFields(plain, info);
    CHECK(plain.level == "INFO");
    CHECK(SplitLineStructure(prose).fields.level.empty());

    HeaderFields untouched = named;
    ApplyJsonHeaderFields(untouched, {});
    CHECK(untouched.level == "ERROR");
    CHECK(untouched.host == named.host);
}

TEST_CASE("service and trace slots come only from a record's own fields", "[json_fields][parser][Unit]")
{
    HeaderFields fields = ReadHeaderFields("Jun 14 15:16:01 combo ERROR cron[12]: job failed");
    CHECK(fields.service.empty());
    ApplyJsonHeaderFields(fields, JsonHeaderFields{});
    CHECK(fields.trace_id.empty());
    CHECK(fields.span_id.empty());
    const JsonHeaderFields json{.service = "checkout", .trace_id = "abc", .span_id = "def"};
    ApplyJsonHeaderFields(fields, json);
    CHECK(fields.service == "checkout");
    CHECK(fields.trace_id == "abc");
    CHECK(fields.span_id == "def");
    CHECK(fields.level == "ERROR");
}

TEST_CASE("flat JSON reads trace, span, service, and level aliases", "[json_fields][parser][Unit]")
{
    const JsonHeaderFields snake = ReadJsonHeaderFields(nlohmann::json::parse(
        R"({"body":"payment timeout","trace_id":"4bf92f3577b34da6a3ce929d0e0e4736","span_id":"00f067aa0ba902b7","severity":"ERROR","service":"checkout"})"));
    CHECK(snake.trace_id == "4bf92f3577b34da6a3ce929d0e0e4736");
    CHECK(snake.span_id == "00f067aa0ba902b7");
    CHECK(snake.level == "ERROR");
    CHECK(snake.service == "checkout");

    const JsonHeaderFields camel = ReadJsonHeaderFields(nlohmann::json::parse(
        R"({"body":"x","traceId":"abc","spanId":"def","severityText":"WARN","service.name":"gateway"})"));
    CHECK(camel.trace_id == "abc");
    CHECK(camel.span_id == "def");
    CHECK(camel.level == "WARN");
    CHECK(camel.service == "gateway");

    const JsonHeaderFields caps =
        ReadJsonHeaderFields(nlohmann::json::parse(R"({"traceID":"abc","spanID":"def","serviceName":"pay"})"));
    CHECK(caps.trace_id == "abc");
    CHECK(caps.span_id == "def");
    CHECK(caps.service == "pay");

    const JsonHeaderFields zeros =
        ReadJsonHeaderFields(nlohmann::json::parse(R"({"trace_id":"0000","traceId":"abc"})"));
    CHECK(zeros.trace_id == "abc");

    const JsonHeaderFields nested = ReadJsonHeaderFields(nlohmann::json::parse(
        R"({"body":"x","attributes":[{"key":"trace_id","value":{"stringValue":"nested"}},{"key":"service.name","value":{"stringValue":"payments"}}]})"));
    CHECK(nested.trace_id == "nested");
    CHECK(nested.service == "payments");

    const JsonHeaderFields resource = ReadJsonHeaderFields(nlohmann::json::parse(
        R"({"body":"x","resource":{"attributes":[{"key":"service.name","value":{"stringValue":"frontend"}}]}})"));
    CHECK(resource.service == "frontend");
    CHECK(resource.trace_id.empty());
}
