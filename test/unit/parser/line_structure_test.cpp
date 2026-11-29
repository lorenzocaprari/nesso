// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <catch2/catch_all.hpp>
#include <parser/line_header.hpp>
#include <parser/line_structure.hpp>
#include <parser/template_mask.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

using nesso::parser::ApplyTemplateVariables;
using nesso::parser::HeaderFields;
using nesso::parser::JoinLineStructure;
using nesso::parser::LineParts;
using nesso::parser::LineStructure;
using nesso::parser::MaskTemplate;
using nesso::parser::ReadHeaderFields;
using nesso::parser::SplitLineStructure;
using nesso::parser::SplitLogLine;

static auto Within(std::string_view outer, std::string_view inner) -> bool
{
    if (inner.empty())
    {
        return true;
    }
    return inner.data() >= outer.data() && inner.data() + inner.size() <= outer.data() + outer.size();
}

static void CheckLine(std::string_view line, std::string_view time, std::string_view host, std::string_view level,
                      std::string_view process)
{
    const LineStructure structure = SplitLineStructure(line);
    const LineParts parts = SplitLogLine(line);
    const HeaderFields fields = ReadHeaderFields(line);
    CHECK(structure.parts.header == parts.header);
    CHECK(structure.parts.message == parts.message);
    CHECK(structure.fields.time == time);
    CHECK(structure.fields.host == host);
    CHECK(structure.fields.level == level);
    CHECK(structure.fields.process == process);
    CHECK(fields.time == time);
    CHECK(fields.host == host);
    CHECK(fields.level == level);
    CHECK(fields.process == process);
    CHECK(structure.templ == MaskTemplate(line));
    CHECK(JoinLineStructure(structure) == line);
    CHECK(ApplyTemplateVariables(structure.templ, structure.variables, structure.placeholder_at) == line);
    CHECK(Within(line, structure.fields.time));
    CHECK(Within(parts.header, structure.fields.time));
    CHECK(Within(parts.header, structure.fields.host));
    CHECK(Within(parts.header, structure.fields.process));
    CHECK(Within(parts.message, structure.fields.level));
    if (!structure.fields.level.empty())
    {
        CHECK(parts.message.starts_with(structure.fields.level));
    }
    if (parts.header.empty())
    {
        CHECK(structure.fields.time.empty());
        CHECK(structure.fields.host.empty());
        CHECK(structure.fields.level.empty());
        CHECK(structure.fields.process.empty());
    }
    else
    {
        CHECK(!structure.fields.time.empty());
    }
    for (const std::string_view variable : structure.variables)
    {
        CHECK(Within(line, variable));
    }
}

TEST_CASE("rule versions stay on the cuts this split reuses", "[line_structure]")
{
    CHECK(nesso::parser::HEADER_RULE_VERSION == "message-v1");
    CHECK(nesso::parser::MASK_RULE_VERSION == "template-v2");
}

TEST_CASE("iso timestamps name the anchor and a leading level", "[line_structure]")
{
    CheckLine("2026-11-23T10:00:00Z payment timeout after 30s", "2026-11-23T10:00:00Z", "", "", "");
    CheckLine("2026-11-23 10:00:00.123+01:00 ERROR db.pool: connection refused", "2026-11-23 10:00:00.123+01:00", "",
              "ERROR", "");
    CheckLine("2015-10-18 18:01:47,978 INFO [main] org.apache.hadoop.mapreduce.v2.app.MRAppMaster: Created MRAppMaster",
              "2015-10-18 18:01:47,978", "", "INFO", "");
    CheckLine("2026-11-23 10:00:00,123 - app.db - ERROR - connection pool exhausted", "2026-11-23 10:00:00,123", "", "",
              "");
    CheckLine("2026-11-23T10:00:00Z\ttab separated", "2026-11-23T10:00:00Z", "", "", "");
    CheckLine("2026-11-23T10:00:00Z node12 4411 WARN fan speed low", "2026-11-23T10:00:00Z", "node12", "WARN", "");
    CheckLine("2026-11-23T10:00:00Z node12 rebooted", "2026-11-23T10:00:00Z", "", "", "");
    CheckLine("2026-11-23T10:00:00Z [main] [req-7] ERROR worker failed", "2026-11-23T10:00:00Z", "", "ERROR", "");
    CheckLine("2026-11-23T10:00:00Z <info> started", "2026-11-23T10:00:00Z", "", "<info>", "");
    CheckLine("2026-11-23T10:00:00Z Error: disk full", "2026-11-23T10:00:00Z", "", "Error:", "");
    CheckLine("2026-11-23T10:00:00Z app: {\"msg\":\"payment declined\"}", "2026-11-23T10:00:00Z", "", "", "app");
    CheckLine("2026-11-23T10:00:00Z app[42]: ERROR failed", "2026-11-23T10:00:00Z", "", "ERROR", "app");
    CheckLine("20171223-22:15:29:606|Step_LSC|30002312|ERROR onStandStepChanged", "20171223-22:15:29:606", "", "ERROR",
              "");
    CheckLine("2026-11-23T10:00:00Z INFO", "2026-11-23T10:00:00Z", "", "INFO", "");
}

TEST_CASE("syslog shapes name the host and the program", "[line_structure]")
{
    CheckLine("Jun 14 15:16:01 combo sshd(pam_unix)[19939]: authentication failure; logname= uid=0", "Jun 14 15:16:01",
              "combo", "", "sshd");
    CheckLine("Jun  9 06:06:20 combo kernel: Linux version 2.6.5", "Jun  9 06:06:20", "combo", "", "kernel");
    CheckLine("Dec 10 06:55:46 LabSZ sshd[24200]: reversed mapping checking getaddrinfo failed", "Dec 10 06:55:46",
              "LabSZ", "", "sshd");
    CheckLine("<34>Oct 11 22:14:15 mymachine su: 'su root' failed for lonvick on /dev/pts/8", "Oct 11 22:14:15",
              "mymachine", "", "su");
    CheckLine("Jun 14 15:16:01 2005 combo cron[12]: job started", "Jun 14 15:16:01 2005", "combo", "", "cron");
    CheckLine("Jun 14 15:16:01 combo ERROR cron[12]: job failed", "Jun 14 15:16:01", "combo", "ERROR", "");
    CheckLine("Jun  9 06:06:20 combo syslogd 1.4.1: restart.", "Jun  9 06:06:20", "", "", "");
}

TEST_CASE("rfc 5424 names the timestamp and the host", "[line_structure]")
{
    CheckLine("<34>1 2003-10-11T22:14:15.003Z mymachine.example.com su - ID47 - 'su root' failed for lonvick",
              "2003-10-11T22:14:15.003Z", "mymachine.example.com", "", "");
    CheckLine("<14>1 - host app 12 - - no timestamp recorded", "-", "host", "", "");
}

TEST_CASE("bracketed timestamps keep the level token", "[line_structure]")
{
    CheckLine("[Sun Dec 04 04:47:44 2005] [notice] workerEnv.init() ok", "[Sun Dec 04 04:47:44 2005]", "", "[notice]",
              "");
    CheckLine("[2026-11-23T10:00:00Z] [WARN] disk almost full", "[2026-11-23T10:00:00Z]", "", "[WARN]", "");
    CheckLine("[23/Nov/2026:10:00:00 +0000] GET /index.html took 3 ms", "[23/Nov/2026:10:00:00 +0000]", "", "", "");
}

TEST_CASE("epoch, compact, and file-name anchors name only the anchor time", "[line_structure]")
{
    CheckLine("- 1117838570 2005.06.03 R02-M1-N0-C:J12-U11 2005-06-03-15.42.50.675872 R02-M1-N0-C:J12-U11 RAS KERNEL "
              "INFO instruction cache parity error corrected",
              "1117838570 2005.06.03", "R02-M1-N0-C:J12-U11", "", "");
    CheckLine("- 1131566461 2005.11.09 dn228 Nov 9 12:01:01 dn228/dn228 crond(pam_unix)[2915]: session closed for user "
              "root",
              "1131566461 2005.11.09", "dn228", "", "crond");
    CheckLine("KERNDTLB 1131566461 2005.11.09 tbird-sm1 Nov 10 00:13:10 src@tbird-sm1 kernel: data TLB error interrupt",
              "1131566461 2005.11.09", "tbird-sm1", "", "kernel");
    CheckLine("1700000000123 2026-11-23 millisecond epoch", "1700000000123 2026-11-23", "", "", "");
    CheckLine("081109 203615 148 INFO dfs.DataNode$PacketResponder: PacketResponder 1 for block blk_38865049064139660 "
              "terminating",
              "081109 203615", "", "INFO", "");
    CheckLine("20171223-22:15:29:606|Step_LSC|30002312|onStandStepChanged 3579", "20171223-22:15:29:606", "", "", "");
    CheckLine("20171223-22:15:29 4411 | Step_LSC|x", "20171223-22:15:29", "", "", "");
    CheckLine("20171223-22:15:29 | pipe after a blank", "20171223-22:15:29", "", "", "");
    CheckLine("app-server.log.1.2026-11-23_10:00:00 2026-11-23 10:00:00.008 25746 INFO api.server.wsgi status 200",
              "2026-11-23 10:00:00.008", "", "INFO", "");
    CheckLine("/var/log/app.log 2026-11-23T10:00:00Z rotated", "2026-11-23T10:00:00Z", "", "", "");
}

TEST_CASE("a line without a header names nothing", "[line_structure]")
{
    for (const std::string_view line :
         {"", "   ", "database connection refused", "2026-11-23T10:00:00Z", "2026-11-23T10:00:00Z ",
          "Jun  9 06:06:20 12345 678", R"({"ts":"2026-11-23T10:00:00Z","msg":"x"})",
          "time=2026-11-23T10:00:00Z level=error msg=x", " 2026-11-23T10:00:00Z leading blank",
          "May the force be with you", "2026-13-01 10:00:00 month thirteen"})
    {
        CheckLine(line, "", "", "", "");
    }
}

TEST_CASE("a literal placeholder stays a literal when the variables are put back", "[line_structure]")
{
    CheckLine("2026-11-23T10:00:00Z keep <*> and 42", "2026-11-23T10:00:00Z", "", "", "");
    const LineStructure structure = SplitLineStructure("<*> 42 <*>");
    CHECK(structure.parts.header.empty());
    CHECK(structure.templ == "<*> <*> <*>");
    REQUIRE(structure.variables.size() == 1);
    CHECK(structure.variables[0] == "42");
    CHECK(JoinLineStructure(structure) == "<*> 42 <*>");
}

TEST_CASE("every structured split joins the generated line", "[line_structure]")
{
    static constexpr std::array<std::string_view, 24> PIECES{"2026-11-23T10:00:00Z",
                                                             "Jun  9 06:06:20",
                                                             "<34>",
                                                             "1 ",
                                                             "[",
                                                             "]",
                                                             " ",
                                                             "\t",
                                                             "|",
                                                             " - ",
                                                             "INFO",
                                                             "sshd[42]:",
                                                             "host7",
                                                             "1117838570",
                                                             "2005.06.03",
                                                             "081109 203615",
                                                             ":",
                                                             "\xff",
                                                             "\x00",
                                                             "\r",
                                                             "msg",
                                                             "RAS",
                                                             "app.log",
                                                             "{\"a\":1}"};
    std::uint64_t state = 0x9e3779b97f4a7c15ULL;
    const auto next = [&state] -> std::uint64_t
    {
        state ^= state << 13U;
        state ^= state >> 7U;
        state ^= state << 17U;
        return state;
    };
    for (int round = 0; round < 10000; ++round)
    {
        std::string line;
        const std::size_t count = next() % 12;
        for (std::size_t piece = 0; piece < count; ++piece)
        {
            if (next() % 4 == 0)
            {
                line.push_back(static_cast<char>(next() & 0xFFU));
            }
            else
            {
                line += PIECES[next() % PIECES.size()];
            }
        }
        const LineStructure structure = SplitLineStructure(line);
        const LineParts parts = SplitLogLine(line);
        CHECK(JoinLineStructure(structure) == line);
        CHECK(structure.parts.header == parts.header);
        CHECK(structure.parts.message == parts.message);
        CHECK(structure.templ == MaskTemplate(line));
        CHECK(ReadHeaderFields(line).time == structure.fields.time);
        CHECK(ReadHeaderFields(line).host == structure.fields.host);
        CHECK(ReadHeaderFields(line).level == structure.fields.level);
        CHECK(ReadHeaderFields(line).process == structure.fields.process);
        CHECK(Within(line, structure.fields.time));
        CHECK(Within(parts.header, structure.fields.time));
        CHECK(Within(parts.header, structure.fields.host));
        CHECK(Within(parts.header, structure.fields.process));
        CHECK(Within(parts.message, structure.fields.level));
        if (!structure.fields.level.empty())
        {
            CHECK(parts.message.starts_with(structure.fields.level));
        }
        if (parts.header.empty())
        {
            CHECK(structure.fields.time.empty());
        }
        else
        {
            CHECK(!structure.fields.time.empty());
        }
        const LineStructure again = SplitLineStructure(line);
        CHECK(again.parts.header.size() == structure.parts.header.size());
        CHECK(again.fields.time == structure.fields.time);
        CHECK(again.templ == structure.templ);
    }
}
