// Copyright (c) 2026 Lorenzo Caprari
// SPDX-License-Identifier: Apache-2.0

#include <catch2/catch_all.hpp>
#include <parser/log_chunker.hpp>
#include <parser/record_formats.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iostream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <sstream>
#include <streambuf>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>
#include <vector>
#include <zlib.h>

using nesso::parser::Chunker;
using nesso::parser::DetectJsonObjectFormat;
using nesso::parser::DetectLineFormat;
using nesso::parser::IsJournalExportRecord;
using nesso::parser::ParseCriLine;
using nesso::parser::ParsedChunk;
using nesso::parser::ParseError;
using nesso::parser::ParseStats;
using nesso::parser::RecordFormat;
using namespace std::string_view_literals;

namespace
{

class TempDir
{
  public:
    TempDir() : path_(std::filesystem::temp_directory_path() / ("nesso-formats-" + std::to_string(getpid())))
    {
        std::filesystem::remove_all(path_);
        std::filesystem::create_directories(path_);
    }

    TempDir(const TempDir &) = delete;
    auto operator=(const TempDir &) -> TempDir & = delete;
    ~TempDir() { std::filesystem::remove_all(path_); }

    [[nodiscard]] auto Write(const std::string &name, std::string_view bytes) const -> std::filesystem::path
    {
        const std::filesystem::path path = path_ / name;
        std::ofstream output(path, std::ios::binary);
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        REQUIRE(output);
        return path;
    }

    [[nodiscard]] auto WriteGzip(const std::string &name, std::string_view bytes) const -> std::filesystem::path
    {
        const std::filesystem::path path = path_ / name;
        gzFile file = gzopen(path.c_str(), "wbe");
        REQUIRE(file != nullptr);
        REQUIRE(gzwrite(file, bytes.data(), static_cast<unsigned>(bytes.size())) == static_cast<int>(bytes.size()));
        REQUIRE(gzclose(file) == Z_OK);
        return path;
    }

  private:
    std::filesystem::path path_;
};

auto Fixture(const std::string &name) -> std::string
{
    std::ifstream input(std::filesystem::path{NESSO_TEST_FIXTURES} / name, std::ios::binary);
    REQUIRE(input);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

auto Records(const std::filesystem::path &path, ParseStats *stats = nullptr, std::string_view field = "message",
             size_t max_length = 4096) -> std::vector<ParsedChunk>
{
    std::vector<ParsedChunk> chunks;
    const auto walked = Chunker::ForEachRecord(path, max_length, stats, field,
                                               [&](ParsedChunk chunk) -> void { chunks.push_back(std::move(chunk)); });
    REQUIRE(walked.has_value());
    return chunks;
}

auto Texts(const std::vector<ParsedChunk> &chunks) -> std::vector<std::string>
{
    std::vector<std::string> texts;
    for (const ParsedChunk &chunk : chunks)
    {
        if (!chunk.skipped)
        {
            texts.push_back(chunk.text);
        }
    }
    return texts;
}

auto BinaryField(std::string_view name, std::string_view value) -> std::string
{
    std::string out{name};
    out.push_back('\n');
    std::uint64_t size = value.size();
    for (int index = 0; index < 8; ++index)
    {
        out.push_back(static_cast<char>(size & 0xFFU));
        size >>= 8U;
    }
    out.append(value);
    out.push_back('\n');
    return out;
}

} // namespace

TEST_CASE("JSON objects are detected by their keys", "[formats]")
{
    const auto detect = [](std::string_view text) -> RecordFormat
    { return DetectJsonObjectFormat(nlohmann::json::parse(text)); };

    CHECK(detect(R"({"resourceLogs":[]})") == RecordFormat::OtelJson);
    CHECK(detect(R"({"resourceLogs":{}})") == RecordFormat::None);
    CHECK(detect(R"({"log":"a","stream":"stdout","time":"t"})") == RecordFormat::DockerJson);
    CHECK(detect(R"({"log":"a","stream":"stdout"})") == RecordFormat::None);
    CHECK(detect(R"({"log":1,"stream":"stdout","time":"t"})") == RecordFormat::None);
    CHECK(detect(R"({"__CURSOR":"c","__REALTIME_TIMESTAMP":"1"})") == RecordFormat::JournalJson);
    CHECK(detect(R"({"__CURSOR":"c"})") == RecordFormat::None);
    CHECK(detect(R"(["resourceLogs"])") == RecordFormat::None);
    CHECK(DetectLineFormat(R"(  {"resourceLogs":[]})") == RecordFormat::OtelJson);
    CHECK(DetectLineFormat(R"({"resourceLogs":[])") == RecordFormat::None);
    CHECK(DetectLineFormat("plain text") == RecordFormat::None);
    CHECK(DetectLineFormat("\xEF\xBB\xBF{\"log\":\"a\",\"stream\":\"s\",\"time\":\"t\"}") == RecordFormat::DockerJson);
    CHECK(DetectLineFormat("\r {\"resourceLogs\":[]}") == RecordFormat::OtelJson);
    CHECK(DetectLineFormat("2026-01-02T03:04:05Z stdout F hi") == RecordFormat::Cri);
}

TEST_CASE("CRI lines need a timestamp, a stream, and a tag", "[formats]")
{
    CHECK(ParseCriLine("2026-01-02T03:04:05.123456789Z stdout F hello world") == "hello world"sv);
    CHECK(ParseCriLine("2026-01-02T03:04:05+01:00 stderr P part") == "part"sv);
    CHECK(ParseCriLine("2026-01-02T03:04:05.1-07:30 stderr F x") == "x"sv);
    CHECK(ParseCriLine("2026-01-02T03:04:05Z stdout F ") == ""sv);
    for (const std::string_view line : {
             "2026-01-02 03:04:05Z stdout F x"sv,
             "2026-01-02T03:04:05 stdout F x"sv,
             "2026-01-02T03:04:05.Z stdout F x"sv,
             "2026-01-02T03:04:05.1234567890Z stdout F x"sv,
             "2026-01-02T03:04:05+0100 stdout F x"sv,
             "2026-01-02T03:04:05Z stdin F x"sv,
             "2026-01-02T03:04:05Z stdout X x"sv,
             "2026-01-02T03:04:05Z stdout F"sv,
             "2026-01-0"sv,
             ""sv,
         })
    {
        CAPTURE(line);
        CHECK_FALSE(ParseCriLine(line).has_value());
    }
}

TEST_CASE("a journald export is detected by a cursor or a timestamp anywhere in its first record", "[formats]")
{
    CHECK(IsJournalExportRecord("__CURSOR=a\nMESSAGE=b\n\n"));
    CHECK(IsJournalExportRecord("_PID=1\nMESSAGE=b\n__REALTIME_TIMESTAMP=5\n"));
    CHECK(IsJournalExportRecord(BinaryField("MESSAGE", "two\n\nlines") + "__CURSOR=a\n"));
    CHECK(IsJournalExportRecord("__CURSOR=a"));
    CHECK(IsJournalExportRecord("\n\n__CURSOR=a\n"));
    // Cut inside a binary size, and inside binary data.
    CHECK(IsJournalExportRecord("__CURSOR=a\nMESSAGE\n\x05"sv));
    CHECK(IsJournalExportRecord("__CURSOR=a\nMESSAGE\n\x40\0\0\0\0\0\0\0abc"sv));

    CHECK_FALSE(IsJournalExportRecord(""));
    CHECK_FALSE(IsJournalExportRecord("\n\n"));
    CHECK_FALSE(IsJournalExportRecord("MESSAGE=b\n\n__CURSOR=a\n"));
    CHECK_FALSE(IsJournalExportRecord("cursor is __CURSOR=a\n"));
    CHECK_FALSE(IsJournalExportRecord("__CURSOR=a\nlowercase=b\n"));
    CHECK_FALSE(IsJournalExportRecord("__CURSOR=a\nplain words\n"));
    CHECK_FALSE(IsJournalExportRecord("__CURSOR\n"));
    // The data of a binary field is followed by something other than a newline.
    CHECK_FALSE(IsJournalExportRecord("__CURSOR=a\nMESSAGE\n\x01\0\0\0\0\0\0\0abc"sv));
}

TEST_CASE("each OpenTelemetry log record is one numbered element", "[formats]")
{
    const TempDir dir;
    const std::string line =
        R"({"resourceLogs":[{"resource":{"attributes":[{"key":"service.name","value":{"stringValue":"checkout"}}]},)"
        R"("scopeLogs":[{"scope":{"name":"app"},"logRecords":[{"severityText":"ERROR","body":{"stringValue":"first"}},)"
        R"({"body":{"intValue":"3"}},{"body":{"stringValue":"  "}},7]}]},{"scopeLogs":5},4]})";
    const std::string bytes =
        line + "\n" + R"({"resourceMetrics":[]})" + "\n" + R"({"message":"kept as today"})" + "\n\nnot json\n" +
        R"({"resourceLogs":[{"scopeLogs":[{"logRecords":[{"body":{"stringValue":"last"}}]}]}]})" + "\n";

    for (const char *name : {"otel.jsonl", "otel.log"})
    {
        CAPTURE(name);
        ParseStats stats{};
        const auto chunks = Records(dir.Write(name, bytes), &stats);
        REQUIRE(chunks.size() == 9);
        for (std::size_t index = 0; index < chunks.size(); ++index)
        {
            CHECK(chunks[index].line_number == index + 1);
            CHECK(chunks[index].array_element);
            CHECK(chunks[index].store_text);
        }
        CHECK(chunks[0].text == "first");
        CHECK(chunks[0].byte_offset == 0);
        CHECK(chunks[0].byte_length == line.size());
        CHECK(chunks[0].lexical_text.starts_with("body first"));
        CHECK(chunks[0].lexical_text.contains("severityText ERROR"));
        CHECK(chunks[0].lexical_text.contains("resource.attributes.value.stringValue checkout"));
        CHECK(chunks[0].lexical_text.contains("scope.name app"));
        CHECK(chunks[0].json_headers.level.empty());
        CHECK(chunks[1].skipped);
        CHECK(chunks[2].skipped);
        CHECK(chunks[3].skipped);
        CHECK(chunks[8].text == "last");
    }
    ParseStats stats{};
    const auto lines = Records(dir.Write("stats.jsonl", bytes), &stats);
    CHECK(Texts(lines) == std::vector<std::string>{"first", "kept as today", "last"});
    CHECK(stats.missing_field_lines == 3);
    CHECK(stats.empty_lines == 2);
    CHECK(stats.malformed_lines == 1);
}

TEST_CASE("an OpenTelemetry document and array are numbered by record", "[formats]")
{
    const TempDir dir;
    const std::string object =
        R"({"resourceLogs":[{"scopeLogs":[{"logRecords":[{"body":{"stringValue":"a"}},{"body":{"stringValue":"b"}}]}]}]})";
    for (const std::string &bytes : {object, "[" + object + "]"})
    {
        const auto chunks = Records(dir.Write("doc.json", bytes));
        REQUIRE(chunks.size() == 2);
        CHECK(chunks[1].text == "b");
        CHECK(chunks[1].line_number == 2);
        CHECK(chunks[1].array_element);
        CHECK(chunks[1].store_text);
    }
}

TEST_CASE("a .json file of export lines is read line by line", "[formats]")
{
    const TempDir dir;
    const auto chunks = Records(dir.Write("export.json", Fixture("journal.json")));
    REQUIRE(chunks.size() == 2);
    CHECK(chunks[0].text == "database connection refused");
    CHECK(chunks[1].line_number == 2);
    CHECK(chunks[0].store_text);

    // Not an export: the document stays one malformed record.
    for (const std::string_view bytes :
         {"{\"message\":\"a\"}\n{\"message\":\"b\"}\n"sv, "2026-01-02T03:04:05Z stdout F x\n"sv, "\n"sv})
    {
        ParseStats stats{};
        const auto skipped = Records(dir.Write("lines.json", bytes), &stats);
        REQUIRE(skipped.size() == 1);
        CHECK(skipped.front().skipped);
        CHECK(stats.malformed_lines == 1);
    }
}

TEST_CASE("Docker records print the log line in every input form", "[formats]")
{
    const TempDir dir;
    const std::string bytes = Fixture("docker-json.log");
    const std::vector<std::string> expected{"database connection refused", "retry scheduled"};

    for (const auto &path : {dir.Write("abc-json.log", bytes), dir.Write("abc-json.log.1", bytes),
                             dir.WriteGzip("abc-json.log.gz", bytes), dir.Write("abc.jsonl", bytes)})
    {
        CAPTURE(path);
        const auto chunks = Records(path);
        CHECK(Texts(chunks) == expected);
        REQUIRE_FALSE(chunks.empty());
        CHECK(chunks.front().line_number == 1);
        CHECK_FALSE(chunks.front().array_element);
        CHECK(chunks.front().store_text);
        CHECK(chunks.front().lexical_text.starts_with("log database connection refused"));
        CHECK(chunks.front().lexical_text.contains("stream stderr"));
    }

    // A line that is not a record stays a plain line. A record cut to the
    // maximum length cuts the BM25 text with it.
    ParseStats stats{};
    const auto mixed =
        Records(dir.Write("mixed.log", bytes + "plain line\n" + R"({"log":"\r\n","stream":"stdout","time":"t"})" +
                                           "\n" + R"({"log":"abcdefgh\r\n","stream":"stdout","time":"t"})"),
                &stats, "message", 40);
    REQUIRE(mixed.size() == 5);
    CHECK(mixed[2].text == "plain line");
    CHECK_FALSE(mixed[2].store_text);
    CHECK(mixed[2].lexical_text.empty());
    CHECK(mixed[3].skipped);
    CHECK(mixed[4].text == "abcdefgh");
    CHECK(stats.empty_lines == 1);
    const auto cut = Records(dir.Write("cut.log", bytes), nullptr, "message", 8);
    REQUIRE_FALSE(cut.empty());
    CHECK(cut.front().text == "database");
    CHECK(cut.front().lexical_text.starts_with("log database stream"));
}

TEST_CASE("CRI records print the payload and search the line", "[formats]")
{
    const TempDir dir;
    const std::string bytes = Fixture("cri.log") + "2026-01-02T03:04:07Z stdout F \nnot cri\n";
    ParseStats stats{};
    const auto chunks = Records(dir.Write("0.log", bytes), &stats);
    CHECK(Texts(chunks) == std::vector<std::string>{"database connection refused", "retry scheduled", "not cri"});
    CHECK(stats.empty_lines == 1);
    REQUIRE_FALSE(chunks.empty());
    CHECK(chunks.front().lexical_text == "2026-01-02T03:04:05.000000001Z stderr F database connection refused");
    CHECK(chunks.front().store_text);
    CHECK_FALSE(chunks.back().store_text);

    const auto cut = Records(dir.Write("cut.log", Fixture("cri.log")), nullptr, "message", 8);
    REQUIRE_FALSE(cut.empty());
    CHECK(cut.front().text == "database");
    CHECK(cut.front().lexical_text == "2026-01-02T03:04:05.000000001Z stderr F database");
}

TEST_CASE("journald JSON records print MESSAGE", "[formats]")
{
    const TempDir dir;
    const std::string bytes =
        Fixture("journal.json") + R"({"__CURSOR":"c","__REALTIME_TIMESTAMP":"1","MESSAGE":[1,2]})" + "\n";
    for (const char *name : {"j.jsonl", "j.log"})
    {
        ParseStats stats{};
        const auto chunks = Records(dir.Write(name, bytes), &stats);
        CHECK(Texts(chunks) == std::vector<std::string>{"database connection refused", "retry scheduled"});
        CHECK(stats.missing_field_lines == 1);
        REQUIRE_FALSE(chunks.empty());
        CHECK(chunks.front().lexical_text.starts_with("MESSAGE database connection refused"));
        CHECK(chunks.front().lexical_text.contains("_SYSTEMD_UNIT app.service"));
    }
}

TEST_CASE("a journald export record is one chunk", "[formats]")
{
    const TempDir dir;
    const std::string bytes = Fixture("journal.export");
    REQUIRE(bytes.substr(0, 4096).contains('\0'));
    for (const auto &path :
         {dir.Write("journal.export", bytes), dir.Write("journal.log", bytes), dir.WriteGzip("journal.log.gz", bytes),
          dir.Write("journal.jsonl", bytes), dir.Write("journal.json", bytes)})
    {
        CAPTURE(path);
        const auto chunks = Records(path);
        REQUIRE(chunks.size() == 2);
        CHECK(chunks[0].text == "database connection refused\nafter 3 attempts");
        CHECK(chunks[0].line_number == 1);
        CHECK(chunks[0].byte_offset == 0);
        CHECK(chunks[0].store_text);
        CHECK(chunks[0].lexical_text.contains("_SYSTEMD_UNIT app.service"));
        CHECK_FALSE(chunks[0].lexical_text.contains("COREDUMP"));
        CHECK(chunks[1].text == "retry scheduled");
        CHECK(bytes.substr(chunks[0].byte_offset, chunks[0].byte_length).ends_with('\x02'));
        CHECK(bytes.substr(chunks[1].byte_offset, chunks[1].byte_length) ==
              "__CURSOR=s=abc;i=2\nMESSAGE=retry scheduled");
        // Line numbers count every newline before the record, binary ones too.
        const auto before = std::string_view{bytes}.substr(0, chunks[1].byte_offset);
        CHECK(chunks[1].line_number == static_cast<std::uint64_t>(std::ranges::count(before, '\n')) + 1);
    }
}

TEST_CASE("journald export records without a usable MESSAGE are skipped", "[formats]")
{
    const TempDir dir;
    const std::string bytes = "\n__CURSOR=a\nMESSAGE=one\nMESSAGE=two\nTAG=\xff\n\n\n"
                              "__CURSOR=b\n\n"
                              "__CURSOR=c\nMESSAGE=   \n\n"
                              "__CURSOR=d\n" +
                              BinaryField("MESSAGE", "a\0b"sv) +
                              "\n"
                              "__CURSOR=e\nbad line\n\n"
                              "__CURSOR=f\nMESSAGE\n\x7f";
    // Blank lines before the first record do not hide it.
    const auto leading = Records(dir.Write("leading.log", "\n\n__CURSOR=a\nMESSAGE=hello\n\n"));
    REQUIRE(leading.size() == 1);
    CHECK(leading.front().text == "hello");
    CHECK(leading.front().line_number == 3);

    ParseStats stats{};
    const auto chunks = Records(dir.Write("skips.log", bytes), &stats);
    REQUIRE(chunks.size() == 6);
    CHECK(chunks[0].text == "one");
    CHECK(chunks[0].lexical_text.contains("MESSAGE one"));
    CHECK_FALSE(chunks[0].lexical_text.contains("TAG"));
    CHECK(stats.missing_field_lines == 1);
    CHECK(stats.empty_lines == 1);
    CHECK(stats.malformed_lines == 3);

    // A later MESSAGE with a NUL byte makes the record malformed too.
    ParseStats second{};
    const auto later = Records(
        dir.Write("later.log", "__CURSOR=a\nMESSAGE=ready\n" + BinaryField("MESSAGE", "x\0y"sv) + "\n"), &second);
    REQUIRE(later.size() == 1);
    CHECK(later.front().skipped);
    CHECK(second.malformed_lines == 1);

    // A binary field whose data is not followed by a newline.
    ParseStats bad{};
    const auto unterminated = Records(
        dir.Write("unterminated.log", "__CURSOR=a\nMESSAGE=x\n\n__CURSOR=b\nMESSAGE\n\x01\0\0\0\0\0\0\0ab"sv), &bad);
    REQUIRE(unterminated.size() == 2);
    CHECK(bad.malformed_lines == 1);
}

TEST_CASE("the NUL probe is skipped only for a journald export", "[formats]")
{
    const TempDir dir;
    const std::string binary{"hello\0world\n", 12};
    for (const auto &path : {dir.Write("b.log", binary), dir.WriteGzip("b.log.gz", binary)})
    {
        const auto walked = Chunker::ForEach(path, 4096, nullptr, "message", [](const ParsedChunk &) -> void {});
        REQUIRE_FALSE(walked.has_value());
        CHECK(walked.error() == ParseError::BinaryFile);
    }
    // The identifying field comes after more than the 4 KiB probe.
    const std::string late = BinaryField("MESSAGE", std::string_view{"x\0y", 3}) +
                             BinaryField("PADDING", std::string(5000, 'p')) + "__CURSOR=a\n";
    const auto walked =
        Chunker::ForEach(dir.Write("late.log", late), 4096, nullptr, "message", [](const ParsedChunk &) -> void {});
    CHECK(walked.has_value());
}

TEST_CASE("FromLogFile reads a journald export by its messages", "[formats]")
{
    const TempDir dir;
    const auto chunks = Chunker::FromLogFile(dir.Write("j.log", Fixture("journal.export")));
    REQUIRE(chunks.has_value());
    REQUIRE(chunks->size() == 2);
    CHECK(chunks->back().text == "retry scheduled");
}

TEST_CASE("a read error inside a journald record drops that record", "[formats]")
{
    // The buffer ends in the middle of the second record, then the next read throws.
    class FailingTail final : public std::streambuf
    {
      public:
        explicit FailingTail(std::string bytes) : bytes_(std::move(bytes))
        {
            setg(bytes_.data(), bytes_.data(), bytes_.data() + bytes_.size());
        }

      private:
        auto underflow() -> int_type override { throw std::ios_base::failure("read failed"); }
        std::string bytes_;
    };
    FailingTail buffer{"__CURSOR=a\nMESSAGE=one\n\n__CURSOR=b\nMESSAGE=ready\n"};
    std::istream input{&buffer};
    nesso::parser::JournalExportCursor cursor;
    nesso::parser::JournalExportRecord record;
    REQUIRE(nesso::parser::ReadJournalExportRecord(input, cursor, record));
    CHECK(record.message == "one");
    CHECK_FALSE(nesso::parser::ReadJournalExportRecord(input, cursor, record));
    CHECK(input.bad());
}

TEST_CASE("stdin is detected like a file", "[formats]")
{
    std::istringstream input{Fixture("journal.export")};
    std::streambuf *previous = std::cin.rdbuf(input.rdbuf());
    std::vector<ParsedChunk> chunks;
    const auto walked = Chunker::ForEachRecord("-", 4096, nullptr, "message",
                                               [&](ParsedChunk chunk) -> void { chunks.push_back(std::move(chunk)); });
    std::cin.rdbuf(previous);
    std::cin.clear();
    REQUIRE(walked.has_value());
    REQUIRE(chunks.size() == 2);
    CHECK(chunks[0].text == "database connection refused\nafter 3 attempts");
}

TEST_CASE("input read before these formats is unchanged", "[formats][unchanged]")
{
    const TempDir dir;

    SECTION("existing fixtures are not detected")
    {
        for (const char *name : {"grep_sample.log", "sample.json", "sample.jsonl", "sample.log", "sample_array.json",
                                 "sample_invalid.json", "sample_malformed.jsonl"})
        {
            CAPTURE(name);
            const std::string bytes = Fixture(name);
            CHECK_FALSE(IsJournalExportRecord(bytes));
            CHECK(DetectLineFormat(std::string_view{bytes}.substr(0, bytes.find('\n'))) == RecordFormat::None);
        }
    }

    SECTION("a kept JSON record keeps its field, headers, and numbers")
    {
        for (const std::string_view line :
             {R"({"message":"m","log":"l","stream":"stdout","time":"t"})"sv,
              R"({"message":"m","__CURSOR":"c","__REALTIME_TIMESTAMP":"1","MESSAGE":"M","time":"t"})"sv})
        {
            const auto chunks = Records(dir.Write("kept.jsonl", line));
            REQUIRE(chunks.size() == 1);
            CHECK(chunks[0].text == "m");
            CHECK(chunks[0].json_headers.time == "t");
            CHECK_FALSE(chunks[0].store_text);
            CHECK_FALSE(chunks[0].array_element);
        }
    }

    SECTION("lines that only look like a format stay raw lines")
    {
        for (const std::string_view line : {
                 "2026-01-02T03:04:05 stdout F no zone"sv,
                 "the field __CURSOR=abc was missing"sv,
                 R"({"log":"only a log key"})"sv,
                 "__REALTIME_TIMESTAMP is not set"sv,
             })
        {
            const auto chunks = Records(dir.Write("near.log", line));
            REQUIRE(chunks.size() == 1);
            CHECK(chunks[0].text == line);
            CHECK_FALSE(chunks[0].store_text);
            CHECK(chunks[0].lexical_text.empty());
        }
    }

    SECTION("a record after an undetected first record is not a format record")
    {
        const std::string docker = R"({"log":"x","stream":"stdout","time":"t"})";
        const auto lines = Records(dir.Write("late.log", "plain\n" + docker + "\n2026-01-02T03:04:05Z stdout F x\n"));
        CHECK(Texts(lines) == std::vector<std::string>{"plain", docker, "2026-01-02T03:04:05Z stdout F x"});
        ParseStats stats{};
        const auto json = Records(dir.Write("late.jsonl", "{\"message\":\"plain\"}\n" + docker + "\n"), &stats);
        CHECK(Texts(json) == std::vector<std::string>{"plain"});
        CHECK(stats.missing_field_lines == 1);
        const auto array = Records(dir.Write("late.json", "[{\"message\":\"plain\"}," + docker + "]"));
        CHECK(Texts(array) == std::vector<std::string>{"plain"});
        CHECK(Records(dir.Write("empty.json", "[]")).empty());
    }
}
