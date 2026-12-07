// Internal consistency of the reference tables. Expected values are stated here
// independently of the extraction scripts.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <set>

#include "tsv.hpp"

using spu::test::num;
using spu::test::read_tsv;
using spu::test::Row;

namespace {

std::map<std::string, Row> opcodes_by_name() {
  std::map<std::string, Row> out;
  for (const Row& r : read_tsv("opcodes.tsv")) out[r.at("mnemonic")] = r;
  return out;
}

}  // namespace

TEST(Opcodes, HasExactly199UniqueInstructions) {
  EXPECT_EQ(read_tsv("opcodes.tsv").size(), 199u);
  EXPECT_EQ(opcodes_by_name().size(), 199u);
}

TEST(Opcodes, FormatWidthsAndOpcodeColumnsAgree) {
  const std::map<std::string, std::uint32_t> width{
      {"RRR", 4}, {"RI18", 7}, {"LBT", 7}, {"RI10", 8}, {"RI16", 9},
      {"RI8", 10}, {"RR", 11},  {"RI7", 11}, {"LBTI", 11}};
  std::set<std::string> formats;
  for (const Row& r : read_tsv("opcodes.tsv")) {
    const auto bits = num(r.at("opcode_bits"));
    EXPECT_EQ(bits, width.at(r.at("format"))) << r.at("mnemonic");
    EXPECT_EQ(num(r.at("opcode")) << (11 - bits), num(r.at("opcode11"))) << r.at("mnemonic");
    formats.insert(r.at("format"));
  }
  EXPECT_EQ(formats.size(), 9u);
}

TEST(Opcodes, PrefixExpansionNeverOverlaps) {
  std::array<std::string, 2048> slot;
  for (const Row& r : read_tsv("opcodes.tsv")) {
    const std::uint32_t first = num(r.at("opcode11"));
    const std::uint32_t count = 1u << (11 - num(r.at("opcode_bits")));
    ASSERT_LE(first + count, slot.size());
    for (std::uint32_t i = first; i < first + count; ++i) {
      ASSERT_TRUE(slot[i].empty()) << r.at("mnemonic") << " overlaps " << slot[i];
      slot[i] = r.at("mnemonic");
    }
  }
}

TEST(Opcodes, SpotChecksAgainstIsaEncodingDiagrams) {
  const auto op = opcodes_by_name();
  EXPECT_EQ(num(op.at("fi").at("opcode11")), 0b01111010100u);
  EXPECT_EQ(num(op.at("frest").at("opcode11")), 0b00110111000u);
  EXPECT_EQ(num(op.at("fscrwr").at("opcode11")), 0b01110111010u);
  EXPECT_EQ(num(op.at("selb").at("opcode")), 0b1000u);
  EXPECT_EQ(num(op.at("shufb").at("opcode")), 0b1011u);
  EXPECT_EQ(num(op.at("fma").at("opcode")), 0b1110u);
}

TEST(Opcodes, PipesAndLatenciesMatchHandbookClasses) {
  const auto op = opcodes_by_name();
  const auto check = [&](const char* name, const char* pipe, const char* latency) {
    EXPECT_EQ(op.at(name).at("pipe"), pipe) << name;
    EXPECT_EQ(op.at(name).at("cell_latency"), latency) << name;
  };
  check("a", "0", "2");
  check("shl", "0", "4");
  check("cntb", "0", "4");
  check("fma", "0", "6");
  check("mpy", "0", "7");
  check("fi", "0", "7");
  check("shufb", "1", "4");
  check("frest", "1", "4");
  check("lqd", "1", "6");
  check("rdch", "1", "6");
  check("dfa", "0", "13");
  EXPECT_EQ(op.at("dfa").at("cell_stall"), "6");
  EXPECT_EQ(op.at("dfa").at("edp_latency"), "9");
}

TEST(Opcodes, PowerXCell8iDoublePrecisionTimingMatchesDecisions) {
  const auto op = opcodes_by_name();
  const auto edp = [&](const char* name) {
    return op.at(name).at("edp_latency") + "/" + op.at(name).at("edp_stall");
  };
  for (const char* name : {"dfa", "dfs", "dfm", "dfma", "dfms", "dfnma", "dfnms"})
    EXPECT_EQ(edp(name), "9/0") << name;
  for (const char* name : {"fesd", "frds"}) EXPECT_EQ(edp(name), "9/0") << name;
  EXPECT_EQ(edp("fscrrd"), "13/6");
}

TEST(Opcodes, ExactlyFiveInstructionsAreUnsupportedOnCell) {
  std::set<std::string> unsupported;
  for (const Row& r : read_tsv("opcodes.tsv"))
    if (r.at("cell_latency") == "N/S") unsupported.insert(r.at("mnemonic"));
  EXPECT_EQ(unsupported,
            (std::set<std::string>{"dfceq", "dfcmeq", "dfcgt", "dfcmgt", "dftsv"}));
}

TEST(Opcodes, AliasesAndModifierFormsReferToRealInstructions) {
  const auto op = opcodes_by_name();
  for (const Row& r : read_tsv("aliases.tsv")) {
    EXPECT_FALSE(op.contains(r.at("alias")));
    EXPECT_TRUE(op.contains(r.at("canonical")));
  }
  for (const Row& r : read_tsv("modifier_forms.tsv"))
    EXPECT_TRUE(op.contains(r.at("base"))) << r.at("mnemonic");
}

TEST(Fpscr, FieldsCover128BitsWithoutGapsOrOverlap) {
  std::uint32_t next = 0;
  for (const Row& r : read_tsv("fpscr.tsv")) {
    EXPECT_EQ(num(r.at("first_bit")), next);
    next = num(r.at("last_bit")) + 1;
  }
  EXPECT_EQ(next, 128u);
}

TEST(Channels, CoverZeroToThirtyWithExpectedCapacities) {
  const auto rows = read_tsv("channels.tsv");
  ASSERT_EQ(rows.size(), 31u);
  for (std::uint32_t i = 0; i < rows.size(); ++i) EXPECT_EQ(num(rows[i].at("number")), i);
  EXPECT_EQ(rows[21].at("max_entries"), "16");
  EXPECT_EQ(rows[29].at("max_entries"), "4");
  for (std::uint32_t reserved : {5u, 6u, 10u}) EXPECT_EQ(rows[reserved].at("mnemonic"), "reserved");
}

TEST(Events, TwelveBitsWithMsb0Masks) {
  const auto rows = read_tsv("events.tsv");
  EXPECT_EQ(rows.size(), 12u);
  for (const Row& r : rows) EXPECT_EQ(num(r.at("mask")), 1u << (31 - num(r.at("bit"))));
}

TEST(Mmio, OffsetsAreUniquePerArea) {
  std::set<std::string> seen;
  for (const Row& r : read_tsv("mmio.tsv"))
    EXPECT_TRUE(seen.insert(r.at("area") + r.at("offset")).second) << r.at("name");
}

TEST(MfcCommands, OpcodesUniqueAndModifierBitsMatchNames) {
  std::map<std::string, std::uint32_t> cmd;
  std::set<std::uint32_t> opcodes;
  for (const Row& r : read_tsv("mfc_commands.tsv")) {
    cmd[r.at("mnemonic")] = num(r.at("opcode"));
    EXPECT_TRUE(opcodes.insert(num(r.at("opcode"))).second);
  }
  EXPECT_EQ(cmd.at("putb"), cmd.at("put") | 0x01);
  EXPECT_EQ(cmd.at("putf"), cmd.at("put") | 0x02);
  EXPECT_EQ(cmd.at("putl"), cmd.at("put") | 0x04);
  EXPECT_EQ(cmd.at("gets"), cmd.at("get") | 0x08);
  EXPECT_EQ(cmd.at("putr"), cmd.at("put") | 0x10);
  EXPECT_EQ(cmd.at("getllar"), 0xD0u);
  EXPECT_EQ(cmd.at("putllc"), 0xB4u);
}

TEST(EibRing, TwelveElementsAndNeverMoreThanSixHops) {
  const auto rows = read_tsv("eib_ring.tsv");
  ASSERT_EQ(rows.size(), 12u);
  std::set<std::string> names;
  for (std::uint32_t i = 0; i < rows.size(); ++i) {
    EXPECT_EQ(num(rows[i].at("unit_id")), i);
    names.insert(rows[i].at("element"));
  }
  EXPECT_EQ(names.size(), 12u);
  std::uint32_t longest = 0;
  for (std::uint32_t a = 0; a < 12; ++a)
    for (std::uint32_t b = 0; b < 12; ++b)
      longest = std::max(longest, std::min((b + 12 - a) % 12, (a + 12 - b) % 12));
  EXPECT_EQ(longest, 6u);
}
