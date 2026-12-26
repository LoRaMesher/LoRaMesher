/**
 * @file test/test_utils/routing_log_test.cpp
 * @brief Format of the RT_TX, RT_RX, RT_TABLE and NM_COUNTS log lines
 *
 * The strings in this file are the format described in docs/ROUTING_LOG.md.
 * Tools read these lines, so a change here is a change of that format.
 */
#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <regex>
#include <string>
#include <vector>

#include "utils/routing_log.hpp"

using namespace loramesher;
using utils::ManagerCounts;
using utils::RouteVerdict;
using utils::RoutingFrameLogInfo;
using utils::RoutingFrameResult;
using utils::RoutingTableLogRow;

namespace {

RoutingTableEntry Entry(AddressType destination, uint8_t hops,
                        AddressType next_hop, uint8_t quality,
                        uint8_t reception_quality, uint8_t control_index,
                        uint8_t capabilities) {
    RoutingTableEntry entry(destination, hops, quality, 1, capabilities,
                            control_index);
    entry.reception_quality = reception_quality;
    entry.next_hop = next_hop;
    return entry;
}

std::vector<RoutingTableEntry> ThreeEntries() {
    return {Entry(0x6464, 2, 0x77A4, 200, 0, 0, 0x01),
            Entry(0x77A4, 1, 0x77A4, 255, 240, 1, 0x00),
            Entry(0x3428, 1, 0x3428, 180, 175, 0xFF, 0x00)};
}

RoutingFrameLogInfo SentInfo() {
    RoutingFrameLogInfo info;
    info.received = false;
    info.peer = 0xFFFF;
    info.network_manager = 0x6464;
    info.table_version = 12;
    info.control_slot_index = 3;
    info.capabilities = 0x00;
    info.data_slots = 2;
    return info;
}

RoutingFrameLogInfo ReceivedInfo() {
    RoutingFrameLogInfo info = SentInfo();
    info.received = true;
    info.peer = 0x3428;
    info.reception_quality = 240;
    info.result = RoutingFrameResult::kApplied;
    return info;
}

std::string FrameLine(const RoutingFrameLogInfo& info,
                      const std::vector<RoutingTableEntry>& entries,
                      const std::vector<RouteVerdict>& verdicts,
                      size_t part = 0) {
    char line[utils::kRoutingLogLineSize];
    const size_t length = utils::FormatRoutingFrameLine(
        info, entries.data(), verdicts.empty() ? nullptr : verdicts.data(),
        entries.size(), part, line, sizeof(line));
    EXPECT_EQ(length, std::strlen(line));
    return line;
}

}  // namespace

TEST(RoutingLogFormatTest, SentFrameLineIsPinned) {
    EXPECT_EQ(FrameLine(SentInfo(), ThreeEntries(), {}),
              "RT_TX n=3 p=1/1 nr=0 to=FFFF nm=6464 v=12 ci=3 caps=00 ds=2 "
              "e=6464:2:77A4:200:0:0:01:0,77A4:1:77A4:255:240:1:00:0,"
              "3428:1:3428:180:175:-:00:0");
}

TEST(RoutingLogFormatTest, ReceivedFrameLineIsPinned) {
    EXPECT_EQ(FrameLine(ReceivedInfo(), ThreeEntries(),
                        {RouteVerdict::kKept, RouteVerdict::kRefreshed,
                         RouteVerdict::kSelf}),
              "RT_RX n=3 p=1/1 nr=0 from=3428 nm=6464 v=12 ci=3 caps=00 ds=2 "
              "rq=240 res=ok "
              "e=6464:2:77A4:200:0:0:01:K:0,77A4:1:77A4:255:240:1:00:F:0,"
              "3428:1:3428:180:175:-:00:S:0");
}

/**
 * Refresh entries are listed after the full entries, start with ~ and
 * carry destination, hop count and sequence. Their verdicts follow those
 * of the full entries.
 */
TEST(RoutingLogFormatTest, RefreshEntriesFollowTheFullEntries) {
    const RoutingRefreshEntry refresh[2] = {{0x2001, 5, 2}, {0x2002, 255, 3}};
    RoutingFrameLogInfo sent = SentInfo();
    sent.refresh = refresh;
    sent.refresh_count = 2;
    EXPECT_EQ(FrameLine(sent, {Entry(0x1002, 1, 0x1002, 9, 8, 7, 0)}, {}),
              "RT_TX n=1 p=1/1 nr=2 to=FFFF nm=6464 v=12 ci=3 caps=00 ds=2 "
              "e=1002:1:1002:9:8:7:00:0,~2001:2:5,~2002:3:255");

    RoutingFrameLogInfo received = ReceivedInfo();
    received.refresh = refresh;
    received.refresh_count = 2;
    EXPECT_EQ(
        FrameLine(received, {Entry(0x1002, 1, 0x1002, 9, 8, 7, 0)},
                  {RouteVerdict::kAdded, RouteVerdict::kRefreshed,
                   RouteVerdict::kKept}),
        "RT_RX n=1 p=1/1 nr=2 from=3428 nm=6464 v=12 ci=3 caps=00 ds=2 "
        "rq=240 res=ok e=1002:1:1002:9:8:7:00:A:0,~2001:2:5:F,~2002:3:255:K");

    // A frame of refresh entries only
    EXPECT_EQ(FrameLine(sent, {}, {}),
              "RT_TX n=0 p=1/1 nr=2 to=FFFF nm=6464 v=12 ci=3 caps=00 ds=2 "
              "e=~2001:2:5,~2002:3:255");
}

TEST(RoutingLogFormatTest, EveryVerdictHasItsLetter) {
    const std::vector<std::pair<RouteVerdict, char>> letters = {
        {RouteVerdict::kNotEvaluated, '-'}, {RouteVerdict::kAdded, 'A'},
        {RouteVerdict::kUpdated, 'U'},      {RouteVerdict::kRefreshed, 'F'},
        {RouteVerdict::kKept, 'K'},         {RouteVerdict::kWaiting, 'W'},
        {RouteVerdict::kSelf, 'S'},         {RouteVerdict::kSplitHorizon, 'H'},
        {RouteVerdict::kHopLimit, 'X'},     {RouteVerdict::kInvalid, 'Z'},
        {RouteVerdict::kTableFull, 'T'}};
    for (const auto& [verdict, letter] : letters) {
        const std::string line = FrameLine(
            ReceivedInfo(), {Entry(0x1002, 1, 0x1002, 9, 8, 7, 0)}, {verdict});
        EXPECT_EQ(line.substr(line.find(" e=")),
                  std::string(" e=1002:1:1002:9:8:7:00:") + letter + ":0");
    }
}

TEST(RoutingLogFormatTest, FrameResultsArePinned) {
    RoutingFrameLogInfo info = ReceivedInfo();
    const std::vector<std::pair<RoutingFrameResult, const char*>> results = {
        {RoutingFrameResult::kApplied, " res=ok e="},
        {RoutingFrameResult::kOtherNetwork, " res=foreign e="},
        {RoutingFrameResult::kSourceNotDirect, " res=nosrc e="},
        {RoutingFrameResult::kUndecodable, " res=bad e="}};
    for (const auto& [result, text] : results) {
        info.result = result;
        EXPECT_NE(FrameLine(info, ThreeEntries(), {}).find(text),
                  std::string::npos)
            << text;
    }
}

TEST(RoutingLogFormatTest,
     ReceivedFrameWithoutVerdictsMarksEntriesUnevaluated) {
    RoutingFrameLogInfo info = ReceivedInfo();
    info.result = RoutingFrameResult::kOtherNetwork;
    EXPECT_EQ(FrameLine(info, {Entry(0x1002, 1, 0x1002, 9, 8, 7, 0)}, {}),
              "RT_RX n=1 p=1/1 nr=0 from=3428 nm=6464 v=12 ci=3 caps=00 ds=2 "
              "rq=240 res=foreign e=1002:1:1002:9:8:7:00:-:0");
}

TEST(RoutingLogFormatTest, NotableVerdictsAreThoseThatChangeOrRefuse) {
    for (RouteVerdict verdict :
         {RouteVerdict::kAdded, RouteVerdict::kUpdated, RouteVerdict::kWaiting,
          RouteVerdict::kHopLimit, RouteVerdict::kInvalid,
          RouteVerdict::kTableFull}) {
        EXPECT_TRUE(utils::IsNotableVerdict(verdict))
            << static_cast<char>(verdict);
    }
    for (RouteVerdict verdict :
         {RouteVerdict::kRefreshed, RouteVerdict::kKept, RouteVerdict::kSelf,
          RouteVerdict::kSplitHorizon, RouteVerdict::kNotEvaluated}) {
        EXPECT_FALSE(utils::IsNotableVerdict(verdict))
            << static_cast<char>(verdict);
    }
}

TEST(RoutingLogFormatTest, NotableDetailListsOnlyNotableEntries) {
    const std::vector<RoutingTableEntry> entries = ThreeEntries();
    const std::vector<RouteVerdict> verdicts = {
        RouteVerdict::kKept, RouteVerdict::kUpdated, RouteVerdict::kSelf};
    char line[utils::kRoutingLogLineSize];
    utils::FormatRoutingFrameLine(
        ReceivedInfo(), entries.data(), verdicts.data(), entries.size(), 0,
        line, sizeof(line), utils::RoutingEntryDetail::kNotable);
    // n= is the size of the frame, e= holds the one entry that changed
    EXPECT_STREQ(
        line,
        "RT_RX n=3 p=1/1 nr=0 from=3428 nm=6464 v=12 ci=3 caps=00 ds=2 "
        "rq=240 res=ok e=77A4:1:77A4:255:240:1:00:U:0");
}

TEST(RoutingLogFormatTest, NotableDetailWithNothingNotableHasADash) {
    const std::vector<RoutingTableEntry> entries = ThreeEntries();
    const std::vector<RouteVerdict> verdicts = {RouteVerdict::kRefreshed,
                                                RouteVerdict::kSplitHorizon,
                                                RouteVerdict::kSelf};
    char line[utils::kRoutingLogLineSize];
    utils::FormatRoutingFrameLine(
        ReceivedInfo(), entries.data(), verdicts.data(), entries.size(), 0,
        line, sizeof(line), utils::RoutingEntryDetail::kNotable);
    EXPECT_STREQ(
        line,
        "RT_RX n=3 p=1/1 nr=0 from=3428 nm=6464 v=12 ci=3 caps=00 ds=2 "
        "rq=240 res=ok e=-");

    // Without verdicts no entry is notable
    utils::FormatRoutingFrameLine(ReceivedInfo(), entries.data(), nullptr,
                                  entries.size(), 0, line, sizeof(line),
                                  utils::RoutingEntryDetail::kNotable);
    EXPECT_STREQ(
        line,
        "RT_RX n=3 p=1/1 nr=0 from=3428 nm=6464 v=12 ci=3 caps=00 ds=2 "
        "rq=240 res=ok e=-");
}

TEST(RoutingLogFormatTest, NotableDetailSplitsOnTheListedEntries) {
    std::vector<RoutingTableEntry> entries;
    std::vector<RouteVerdict> verdicts;
    for (uint16_t i = 0; i < 24; ++i) {
        entries.push_back(Entry(static_cast<AddressType>(0x2000 + i), 2, 0x1001,
                                100, 0, static_cast<uint8_t>(i), 0));
        // Entries 0, 4, 8, 12, 16 and 20 only refresh a route
        verdicts.push_back(i % 4 == 0 ? RouteVerdict::kRefreshed
                                      : RouteVerdict::kAdded);
    }
    const auto detail = utils::RoutingEntryDetail::kNotable;
    ASSERT_EQ(utils::RoutingLogListedEntries(verdicts.data(), 24, detail), 18u);
    ASSERT_EQ(utils::RoutingLogListedEntries(verdicts.data(), 24,
                                             utils::RoutingEntryDetail::kAll),
              24u);

    char line[utils::kRoutingLogLineSize];
    utils::FormatRoutingFrameLine(ReceivedInfo(), entries.data(),
                                  verdicts.data(), 24, 0, line, sizeof(line),
                                  detail);
    const std::string first = line;
    utils::FormatRoutingFrameLine(ReceivedInfo(), entries.data(),
                                  verdicts.data(), 24, 1, line, sizeof(line),
                                  detail);
    const std::string second = line;

    EXPECT_EQ(first.substr(0, 17), "RT_RX n=24 p=1/2 ");
    EXPECT_EQ(second.substr(0, 17), "RT_RX n=24 p=2/2 ");
    EXPECT_EQ(std::count(first.begin(), first.end(), ','), 15);
    EXPECT_EQ(std::count(second.begin(), second.end(), ','), 1);
    EXPECT_NE(first.find(" e=2001:2:1001:100:0:1:00:A:0,2002:"),
              std::string::npos);
    EXPECT_EQ(first.find("2004:"), std::string::npos);
    // The 16 listed entries of the first line end at entry 21
    EXPECT_EQ(first.substr(first.size() - 27), "2015:2:1001:100:0:21:00:A:0");
    EXPECT_EQ(second.substr(second.find(" e=")),
              " e=2016:2:1001:100:0:22:00:A:0,2017:2:1001:100:0:23:00:A:0");
}

TEST(RoutingLogFormatTest, FrameWithoutEntriesHasADash) {
    RoutingFrameLogInfo info = SentInfo();
    info.control_slot_index = 0xFF;
    EXPECT_EQ(
        FrameLine(info, {}, {}),
        "RT_TX n=0 p=1/1 nr=0 to=FFFF nm=6464 v=12 ci=- caps=00 ds=2 e=-");
}

TEST(RoutingLogFormatTest, LongFrameIsSplitInNumberedLines) {
    std::vector<RoutingTableEntry> entries;
    for (uint16_t i = 0; i < 24; ++i) {
        entries.push_back(Entry(static_cast<AddressType>(0x2000 + i), 2, 0x1001,
                                100, 0, static_cast<uint8_t>(i), 0));
    }
    ASSERT_EQ(utils::RoutingLogParts(entries.size()), 2u);

    const std::string first = FrameLine(SentInfo(), entries, {}, 0);
    const std::string second = FrameLine(SentInfo(), entries, {}, 1);

    EXPECT_EQ(first.rfind("RT_TX n=24 p=1/2 nr=0 to=FFFF ", 0), 0u);
    EXPECT_EQ(second.rfind("RT_TX n=24 p=2/2 nr=0 to=FFFF ", 0), 0u);
    // 16 entries in the first line, the other 8 in the second
    EXPECT_EQ(std::count(first.begin(), first.end(), ','), 15);
    EXPECT_EQ(std::count(second.begin(), second.end(), ','), 7);
    EXPECT_NE(first.find("e=2000:2:1001:100:0:0:00:0,"), std::string::npos);
    EXPECT_NE(first.find(",200F:2:1001:100:0:15:00:0"), std::string::npos);
    EXPECT_NE(second.find("e=2010:2:1001:100:0:16:00:0,"), std::string::npos);
    EXPECT_EQ(second.substr(second.rfind(',')), ",2017:2:1001:100:0:23:00:0");
}

TEST(RoutingLogFormatTest, PartCountFollowsTheEntryCount) {
    EXPECT_EQ(utils::RoutingLogParts(0), 1u);
    EXPECT_EQ(utils::RoutingLogParts(1), 1u);
    EXPECT_EQ(utils::RoutingLogParts(16), 1u);
    EXPECT_EQ(utils::RoutingLogParts(17), 2u);
    EXPECT_EQ(utils::RoutingLogParts(32), 2u);
    EXPECT_EQ(utils::RoutingLogParts(33), 3u);
}

TEST(RoutingLogFormatTest, WidestFrameLineFitsTheLineBuffer) {
    std::vector<RoutingTableEntry> entries(
        24, Entry(0xFFFE, 254, 0xFFFE, 255, 255, 254, 0xFF));
    std::vector<RouteVerdict> verdicts(24, RouteVerdict::kSplitHorizon);
    RoutingFrameLogInfo info;
    info.received = true;
    info.peer = 0xFFFE;
    info.network_manager = 0xFFFE;
    info.table_version = 255;
    info.control_slot_index = 254;
    info.capabilities = 0xFF;
    info.data_slots = 255;
    info.reception_quality = 255;
    info.result = RoutingFrameResult::kOtherNetwork;

    const std::string line = FrameLine(info, entries, verdicts, 0);

    EXPECT_GT(line.size(), 500u);
    EXPECT_LT(line.size(), utils::kRoutingLogLineSize);
}

TEST(RoutingLogFormatTest, TableLineIsPinned) {
    RoutingTableLogRow rows[3];
    rows[0] = {0x6464, 0x77A4, 2, true, 200, 0, 0x01, 12};
    rows[1] = {0x77A4, 0x77A4, 1, true, 255, 1, 0x00, 3};
    rows[2] = {0x3428, 0x3428, 1, false, 90, 0xFF, 0x00, 412};
    char line[utils::kRoutingLogLineSize];

    ASSERT_GT(
        utils::FormatRoutingTableLine(rows, 3, 3, 0, false, line, sizeof(line)),
        0u);
    EXPECT_STREQ(line,
                 "RT_TABLE n=3 p=1/1 why=change "
                 "e=6464:2:77A4:A:200:0:01:12,77A4:1:77A4:A:255:1:00:3,"
                 "3428:1:3428:I:90:-:00:412");

    ASSERT_GT(
        utils::FormatRoutingTableLine(rows, 1, 3, 0, true, line, sizeof(line)),
        0u);
    EXPECT_STREQ(line,
                 "RT_TABLE n=3 p=1/1 why=timer e=6464:2:77A4:A:200:0:01:12");
}

TEST(RoutingLogFormatTest, EmptyTableLineHasADash) {
    char line[utils::kRoutingLogLineSize];
    ASSERT_GT(utils::FormatRoutingTableLine(nullptr, 0, 0, 0, false, line,
                                            sizeof(line)),
              0u);
    EXPECT_STREQ(line, "RT_TABLE n=0 p=1/1 why=change e=-");
}

TEST(RoutingLogFormatTest, TableLineNumbersItsPartAndCapsTheAge) {
    RoutingTableLogRow rows[utils::kRoutingLogEntriesPerLine];
    for (auto& row : rows) {
        row = {0xFFFE, 0xFFFE, 255, false, 255, 254, 0xFF, 4000000u};
    }
    char line[utils::kRoutingLogLineSize];

    const size_t length =
        utils::FormatRoutingTableLine(rows, utils::kRoutingLogEntriesPerLine,
                                      255, 15, false, line, sizeof(line));

    ASSERT_GT(length, 500u);
    EXPECT_LT(length, utils::kRoutingLogLineSize);
    const std::string text(line);
    EXPECT_EQ(text.rfind("RT_TABLE n=255 p=16/16 why=change e=", 0), 0u);
    EXPECT_EQ(text.substr(text.rfind(',')),
              ",FFFE:255:FFFE:I:255:254:FF:99999");
}

TEST(RoutingLogFormatTest, ManagerCountsLineIsPinned) {
    char line[128];
    const ManagerCounts before{24, 3, 2, 1290};

    ASSERT_GT(utils::FormatManagerCountsLine(before, {28, 4, 2, 1290}, false,
                                             line, sizeof(line)),
              0u);
    EXPECT_STREQ(line,
                 "NM_COUNTS slots=24>28 ctrl=3>4 depth=2>2 slot_ms=1290>1290 "
                 "why=ctrl_up");

    ASSERT_GT(utils::FormatManagerCountsLine(before, {20, 2, 3, 1290}, false,
                                             line, sizeof(line)),
              0u);
    EXPECT_STREQ(line,
                 "NM_COUNTS slots=24>20 ctrl=3>2 depth=2>3 slot_ms=1290>1290 "
                 "why=ctrl_down+depth_up");

    ASSERT_GT(utils::FormatManagerCountsLine(before, {30, 3, 1, 1290}, false,
                                             line, sizeof(line)),
              0u);
    EXPECT_STREQ(line,
                 "NM_COUNTS slots=24>30 ctrl=3>3 depth=2>1 slot_ms=1290>1290 "
                 "why=depth_down");

    ASSERT_GT(utils::FormatManagerCountsLine(before, {30, 3, 2, 1290}, false,
                                             line, sizeof(line)),
              0u);
    EXPECT_STREQ(line,
                 "NM_COUNTS slots=24>30 ctrl=3>3 depth=2>2 slot_ms=1290>1290 "
                 "why=slots");

    ASSERT_GT(utils::FormatManagerCountsLine(before, {24, 3, 2, 500}, false,
                                             line, sizeof(line)),
              0u);
    EXPECT_STREQ(line,
                 "NM_COUNTS slots=24>24 ctrl=3>3 depth=2>2 slot_ms=1290>500 "
                 "why=slot_ms");
}

TEST(RoutingLogFormatTest, FirstManagerCountsLineHasNoOldValues) {
    char line[128];
    ASSERT_GT(utils::FormatManagerCountsLine({}, {16, 1, 1, 1290}, true, line,
                                             sizeof(line)),
              0u);
    EXPECT_STREQ(
        line,
        "NM_COUNTS slots=->16 ctrl=->1 depth=->1 slot_ms=->1290 why=first");
}

TEST(RoutingLogFormatTest, WidestManagerCountsLineFits128Bytes) {
    char line[128];
    const size_t length = utils::FormatManagerCountsLine(
        {65535, 255, 0, 65534}, {65534, 0, 255, 65535}, false, line,
        sizeof(line));
    ASSERT_GT(length, 0u);
    EXPECT_STREQ(line,
                 "NM_COUNTS slots=65535>65534 ctrl=255>0 depth=0>255 "
                 "slot_ms=65534>65535 why=ctrl_down+depth_up+slot_ms");
}

TEST(RoutingLogFormatTest, TextThatDoesNotFitGivesAnEmptyLine) {
    char line[40];
    std::memset(line, 'x', sizeof(line));
    const auto entries = ThreeEntries();

    EXPECT_EQ(
        utils::FormatRoutingFrameLine(SentInfo(), entries.data(), nullptr,
                                      entries.size(), 0, line, sizeof(line)),
        0u);
    EXPECT_EQ(line[0], '\0');

    EXPECT_EQ(utils::FormatRoutingFrameLine(SentInfo(), entries.data(), nullptr,
                                            entries.size(), 0, line, 0),
              0u);
    EXPECT_EQ(
        utils::FormatRoutingTableLine(nullptr, 0, 0, 0, false, nullptr, 16),
        0u);
    EXPECT_EQ(utils::FormatManagerCountsLine({}, {}, true, line, 10), 0u);
}

// The patterns given in docs/ROUTING_LOG.md for tools.
TEST(RoutingLogFormatTest, DocumentedPatternsMatchTheLines) {
    const std::regex frame(
        R"(RT_(TX|RX) n=(\d+) p=(\d+)/(\d+) nr=(\d+) (to|from)=([0-9A-F]{4}) nm=([0-9A-F]{4}) v=(\d+) ci=(\d+|-) caps=([0-9A-F]{2}) ds=(\d+)(?: rq=(\d+) res=(\w+))? e=(\S+))");
    const std::regex entry(
        R"(([0-9A-F]{4}):(\d+):([0-9A-F]{4}):(\d+):(\d+):(\d+|-):([0-9A-F]{2})(?::([A-Z-]))?:(\d+))");
    const std::regex table(
        R"(RT_TABLE n=(\d+) p=(\d+)/(\d+) why=(change|timer) e=(\S+))");
    const std::regex row(
        R"(([0-9A-F]{4}):(\d+):([0-9A-F]{4}):([AI]):(\d+):(\d+|-):([0-9A-F]{2}):(\d+))");
    const std::regex counts(
        R"(NM_COUNTS slots=(\d+|-)>(\d+) ctrl=(\d+|-)>(\d+) depth=(\d+|-)>(\d+) slot_ms=(\d+|-)>(\d+) why=(\S+))");

    std::smatch match;
    const std::string sent = FrameLine(SentInfo(), ThreeEntries(), {});
    ASSERT_TRUE(std::regex_match(sent, match, frame));
    EXPECT_EQ(match[1], "TX");
    EXPECT_EQ(match[5], "0");
    EXPECT_EQ(match[7], "FFFF");
    EXPECT_FALSE(match[13].matched);

    const std::string received = FrameLine(
        ReceivedInfo(), ThreeEntries(),
        {RouteVerdict::kKept, RouteVerdict::kRefreshed, RouteVerdict::kSelf});
    ASSERT_TRUE(std::regex_match(received, match, frame));
    EXPECT_EQ(match[14], "ok");
    const std::string list = match[15];
    size_t matched_entries = 0;
    for (std::sregex_iterator it(list.begin(), list.end(), entry), end;
         it != end; ++it) {
        ++matched_entries;
        EXPECT_TRUE((*it)[8].matched);
        EXPECT_TRUE((*it)[9].matched);
    }
    EXPECT_EQ(matched_entries, 3u);

    // A frame with refresh entries: the full entry pattern matches the
    // full entries only, the refresh pattern the items that start with ~
    const std::regex refresh_entry(
        R"(~([0-9A-F]{4}):(\d+):(\d+)(?::([A-Z-]))?)");
    const RoutingRefreshEntry refresh[2] = {{0x2001, 5, 2}, {0x2002, 9, 3}};
    RoutingFrameLogInfo with_refresh = ReceivedInfo();
    with_refresh.refresh = refresh;
    with_refresh.refresh_count = 2;
    const std::string mixed = FrameLine(
        with_refresh, ThreeEntries(),
        {RouteVerdict::kKept, RouteVerdict::kRefreshed, RouteVerdict::kSelf,
         RouteVerdict::kRefreshed, RouteVerdict::kKept});
    ASSERT_TRUE(std::regex_match(mixed, match, frame));
    EXPECT_EQ(match[5], "2");
    const std::string mixed_list = match[15];
    size_t full_items = 0;
    size_t refresh_items = 0;
    for (std::sregex_iterator it(mixed_list.begin(), mixed_list.end(), entry),
         end;
         it != end; ++it) {
        ++full_items;
    }
    for (std::sregex_iterator
             it(mixed_list.begin(), mixed_list.end(), refresh_entry),
         end;
         it != end; ++it) {
        ++refresh_items;
        EXPECT_TRUE((*it)[4].matched);
    }
    EXPECT_EQ(full_items, 3u);
    EXPECT_EQ(refresh_items, 2u);

    RoutingTableLogRow rows[1] = {{0x6464, 0x77A4, 2, true, 200, 0, 0x01, 12}};
    char line[utils::kRoutingLogLineSize];
    utils::FormatRoutingTableLine(rows, 1, 1, 0, false, line, sizeof(line));
    const std::string table_line(line);
    ASSERT_TRUE(std::regex_match(table_line, match, table));
    const std::string rows_text = match[5];
    EXPECT_TRUE(std::regex_match(rows_text, row));

    utils::FormatManagerCountsLine({}, {16, 1, 1, 1290}, true, line,
                                   sizeof(line));
    const std::string counts_line(line);
    EXPECT_TRUE(std::regex_match(counts_line, counts));
}
