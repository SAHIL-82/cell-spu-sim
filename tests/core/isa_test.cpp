#include <gtest/gtest.h>

#include <set>
#include <string>

#include "references/tsv.hpp"
#include "spu/encoder.hpp"
#include "spu/exec.hpp"

using namespace spu;
using spu::test::num;
using spu::test::read_tsv;
using spu::test::Row;

namespace {

Opcode by_name(const std::string& name) {
  for (std::size_t i = 0; i < kOpcodeCount; ++i)
    if (insn_info(static_cast<Opcode>(i)).mnemonic == name) return static_cast<Opcode>(i);
  return Opcode::Invalid;
}

int latency(const std::string& s) {
  if (s == "N/A") return kLatencyNone;
  if (s == "N/S") return kLatencyUnsupported;
  return static_cast<int>(num(s));
}

}  // namespace

TEST(InsnTable, MatchesOpcodesTsvRowForRow) {
  const auto rows = read_tsv("opcodes.tsv");
  ASSERT_EQ(kOpcodeCount, 199u);
  ASSERT_EQ(rows.size(), kOpcodeCount);
  const char* formats[] = {"RRR", "RI18", "RI10", "RI16", "RI8", "RR", "RI7", "LBT", "LBTI"};
  for (std::size_t i = 0; i < rows.size(); ++i) {
    const Row& r = rows[i];
    const InsnInfo& info = insn_info(static_cast<Opcode>(i));
    EXPECT_EQ(info.mnemonic, r.at("mnemonic"));
    EXPECT_EQ(formats[static_cast<int>(info.format)], r.at("format")) << r.at("mnemonic");
    EXPECT_EQ(info.opcode11, num(r.at("opcode11")));
    EXPECT_EQ(info.opcode_bits, num(r.at("opcode_bits")));
    EXPECT_EQ(info.pipe, num(r.at("pipe")));
    EXPECT_EQ(info.cell_latency, latency(r.at("cell_latency")));
    EXPECT_EQ(info.cell_stall, latency(r.at("cell_stall")));
    EXPECT_EQ(info.edp_latency, latency(r.at("edp_latency")));
    EXPECT_EQ(info.edp_stall, latency(r.at("edp_stall")));
  }
}

// Every operand pattern of every opcode decodes back to that opcode.
TEST(Decoder, EveryOpcodeWithEveryExtensionBitPattern) {
  for (const Row& r : read_tsv("opcodes.tsv")) {
    const Opcode op = by_name(r.at("mnemonic"));
    const unsigned operand_bits = 32 - num(r.at("opcode_bits"));
    const std::uint32_t base = num(r.at("opcode11")) << 21;
    const std::uint32_t all = (1u << operand_bits) - 1;
    for (const std::uint32_t operands : {0u, all, 0x55555555u & all, 0xAAAAAAAAu & all, 1u})
      EXPECT_EQ(decode_opcode(base | operands), op) << r.at("mnemonic") << " " << operands;
  }
}

TEST(Decoder, UnmappedSlotsAreInvalid) {
  std::array<bool, 2048> used{};
  for (const Row& r : read_tsv("opcodes.tsv"))
    for (std::uint32_t i = 0; i < (1u << (11 - num(r.at("opcode_bits")))); ++i)
      used[num(r.at("opcode11")) + i] = true;
  unsigned unmapped = 0;
  for (std::uint32_t slot = 0; slot < 2048; ++slot) {
    const std::uint32_t word = (slot << 21) | 0x1FFFFF;
    EXPECT_EQ(decode_opcode(word) == Opcode::Invalid, !used[slot]) << slot;
    if (!used[slot]) ++unmapped;
  }
  EXPECT_GT(unmapped, 0u);
}

// Words assembled by hand from the ISA diagrams: op | RT | RB | RA | RC.
TEST(Decoder, RrrTargetIsBits4To10AndRcIsBits25To31) {
  const std::pair<std::uint32_t, const char*> cases[] = {
      {0x8020C104, "selb"}, {0xB020C104, "shufb"}, {0xC020C104, "mpya"},
      {0xD020C104, "fnms"}, {0xE020C104, "fma"},   {0xF020C104, "fms"}};
  for (const auto& [word, name] : cases) {
    const DecodedInsn d = decode(word);
    EXPECT_EQ(insn_info(d.op).mnemonic, name);
    EXPECT_EQ(d.rt, 1) << name;
    EXPECT_EQ(d.rb, 3) << name;
    EXPECT_EQ(d.ra, 2) << name;
    EXPECT_EQ(d.rc, 4) << name;
    EXPECT_EQ(enc::rrr(d.op, 1, 2, 3, 4), word) << name;
  }
}

TEST(Decoder, HandAssembledWordsOfTheOtherFormats) {
  DecodedInsn d = decode(0x18014203);  // a $3,$4,$5
  EXPECT_EQ(d.op, Opcode::i_a);
  EXPECT_EQ(d.rt, 3);
  EXPECT_EQ(d.ra, 4);
  EXPECT_EQ(d.rb, 5);
  d = decode(0x40FFFF83);  // il $3,-1
  EXPECT_EQ(d.op, Opcode::i_il);
  EXPECT_EQ(d.imm, -1);
  d = decode(0x34004082);  // lqd $2,16($1): I10 = 1
  EXPECT_EQ(d.op, Opcode::i_lqd);
  EXPECT_EQ(d.imm, 1);
  EXPECT_EQ(d.ra, 1);
  d = decode(0x43FFFF83);  // ila $3,0x3ffff
  EXPECT_EQ(d.op, Opcode::i_ila);
  EXPECT_EQ(d.imm, 0x3FFFF);
  EXPECT_EQ(decode(0x00002000).imm, 0x2000);  // stop
  EXPECT_EQ(decode(0x40200000).op, Opcode::i_nop);
  EXPECT_EQ(decode(0x00200000).op, Opcode::i_lnop);
}

TEST(Decoder, SignAndZeroExtensionOfImmediates) {
  EXPECT_EQ(decode(enc::ri7(Opcode::i_shli, 1, 2, 0x40)).imm, -64);
  EXPECT_EQ(decode(enc::ri8(Opcode::i_cflts, 1, 2, 0xFF)).imm, 255);
  EXPECT_EQ(decode(enc::ri10(Opcode::i_ai, 1, 2, 0x200)).imm, -512);
  EXPECT_EQ(decode(enc::ri10(Opcode::i_ai, 1, 2, 0x1FF)).imm, 511);
  EXPECT_EQ(decode(enc::ri16(Opcode::i_il, 1, 0x8000)).imm, -32768);
}

TEST(Decoder, HintOffsetsAreNineBitsSplitInTwoFields) {
  for (const int ro : {0, 1, 127, 128, 255, -1, -128, -256}) {
    const DecodedInsn r = decode(enc::lbt(Opcode::i_hbrr, ro, -2));
    EXPECT_EQ(r.op, Opcode::i_hbrr);
    EXPECT_EQ(r.hint_offset, ro);
    EXPECT_EQ(r.imm, -2);
    const DecodedInsn i = decode(enc::lbti(Opcode::i_hbr, ro, 9));
    EXPECT_EQ(i.op, Opcode::i_hbr);
    EXPECT_EQ(i.hint_offset, ro);
    EXPECT_EQ(i.ra, 9);
  }
}

TEST(Decoder, FeatureBitsOnlyWhereTheModifierTableDefinesThem) {
  std::set<std::string> with;
  for (const Row& r : read_tsv("modifier_forms.tsv")) {
    const Opcode base = by_name(r.at("base"));
    with.insert(r.at("base"));
    const auto flags = static_cast<std::uint8_t>(num(r.at("flag_bits")));
    EXPECT_EQ(decode(enc::with_flags(enc::rr(base), flags)).flags, flags) << r.at("mnemonic");
  }
  EXPECT_EQ(with.size(), 10u);
  EXPECT_EQ(decode(enc::rr(Opcode::i_a, 1, 2, 0x70)).flags, 0);
}

TEST(OperandMetadata, SelectedInstructions) {
  const auto check = [](Opcode op, bool ra, bool rb, bool rc, bool rt_in, bool rt_out) {
    const InsnInfo& i = insn_info(op);
    EXPECT_EQ(i.reads_ra, ra) << i.mnemonic;
    EXPECT_EQ(i.reads_rb, rb) << i.mnemonic;
    EXPECT_EQ(i.reads_rc, rc) << i.mnemonic;
    EXPECT_EQ(i.reads_rt, rt_in) << i.mnemonic;
    EXPECT_EQ(i.writes_rt, rt_out) << i.mnemonic;
  };
  using enum Opcode;
  check(i_selb, true, true, true, false, true);
  check(i_a, true, true, false, false, true);
  check(i_addx, true, true, false, true, true);
  check(i_mpyhha, true, true, false, true, true);
  check(i_iohl, false, false, false, true, true);
  check(i_stqx, true, true, false, true, false);
  check(i_brz, false, false, false, true, false);
  check(i_biz, true, false, false, true, false);
  check(i_bisl, true, false, false, false, true);
  check(i_heq, true, true, false, false, false);
  check(i_nop, false, false, false, false, false);
}

// Exactly the Phase 3 instructions are unimplemented in execute().
TEST(Execute, OnlyFloatingPointIsUnimplemented) {
  const std::set<std::string> fp{
      "fa",    "fs",     "fm",    "fma",    "fms",   "fnms",   "fi",     "frest",  "frsqest",
      "fceq",  "fcmeq",  "fcgt",  "fcmgt",  "dfa",   "dfs",    "dfm",    "dfma",   "dfms",
      "dfnms", "dfnma",  "dfceq", "dfcmeq", "dfcgt", "dfcmgt", "dftsv",  "fesd",   "frds",
      "cflts", "cfltu",  "csflt", "cuflt",  "fscrrd", "fscrwr"};
  ASSERT_EQ(fp.size(), 33u);
  for (std::size_t i = 0; i < kOpcodeCount; ++i) {
    const InsnInfo& info = insn_info(static_cast<Opcode>(i));
    const DecodedInsn d = decode(static_cast<std::uint32_t>(info.opcode11) << 21);
    const ExecResult r = execute(d, Operands{}, ExecContext{});
    EXPECT_EQ(r.unimplemented, fp.contains(std::string(info.mnemonic))) << info.mnemonic;
  }
}

// For every implemented instruction, the result depends on exactly the operands
// the table says it reads. Catches a wrong dependency digit and a handler that
// uses the wrong register.
TEST(OperandMetadata, ResultDependsOnExactlyTheListedOperands) {
  std::uint64_t seed = 0x9E3779B97F4A7C15;  // fixed: the test is deterministic
  const auto next = [&seed] {
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return seed;
  };
  // Edge words appear often, so compares, carries and conditions go both ways.
  const auto random_vec = [&] {
    const auto word = [&]() -> std::uint32_t {
      // includes the immediates below at every lane width
      const std::uint32_t edges[] = {0, 1, 5, 0xFFFFFFFF, 0xFFFFFFFB, 0x00050005, 0x05050505};
      return next() % 2 == 0 ? edges[next() % 7] : static_cast<std::uint32_t>(next());
    };
    return next() % 4 == 0 ? Vec128{} : Vec128::from_words(word(), word(), word(), word());
  };
  const auto same = [](const ExecResult& a, const ExecResult& b) {
    return a.rt == b.rt && a.next_pc == b.next_pc && a.address == b.address && a.stop == b.stop &&
           a.branch_taken == b.branch_taken && a.mem == b.mem;
  };

  for (std::size_t i = 0; i < kOpcodeCount; ++i) {
    const auto op = static_cast<Opcode>(i);
    const InsnInfo& info = insn_info(op);
    DecodedInsn d = decode(static_cast<std::uint32_t>(info.opcode11) << 21);
    if (execute(d, Operands{}, ExecContext{}).unimplemented) continue;
    // These list a register that has no functional effect: iret ignores RA
    // (spec); stopd, hbr and mtspr read only for issue timing.
    const bool timing_only = op == Opcode::i_iret || op == Opcode::i_stopd ||
                             op == Opcode::i_hbr || op == Opcode::i_mtspr;

    Vec128 Operands::*const members[] = {&Operands::ra, &Operands::rb, &Operands::rc,
                                         &Operands::rt};
    const bool listed[] = {info.reads_ra, info.reads_rb, info.reads_rc, info.reads_rt};
    for (int k = 0; k < 4; ++k) {
      bool changed = false;
      for (int trial = 0; trial < 400 && !changed; ++trial) {
        Operands x{random_vec(), random_vec(), random_vec(), random_vec()};
        Operands y = x;
        y.*members[k] = random_vec();
        ExecContext context;
        context.pc = 0x100;
        context.external_condition = true;
        d.imm = trial % 2 == 0 ? 5 : -5;  // right shifts take negative counts
        changed = !same(execute(d, x, context), execute(d, y, context));
      }
      const bool expected = listed[k] && !timing_only;
      EXPECT_EQ(changed, expected) << info.mnemonic << " operand " << k;
    }
  }
}
