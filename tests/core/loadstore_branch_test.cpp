#include <gtest/gtest.h>

#include "support/spu_harness.hpp"

using namespace spu;
using namespace spu::test;
using enum spu::Opcode;

namespace {
Vec128 w0(std::uint32_t v) { return Vec128::from_words(v, 0, 0, 0); }
}  // namespace

TEST(LoadStore, AddressFormation) {
  struct Case {
    std::uint32_t word;
    std::uint32_t ra, rb, expected;
  };
  const Case cases[] = {
      {enc::ri10(i_lqd, kT, kA, 1), 0x2007, 0, 0x2010},        // low bits dropped after add
      {enc::ri10(i_lqd, kT, kA, -512), 0x4000, 0, 0x2000},     // -512 * 16
      {enc::ri10(i_lqd, kT, kA, 511), 0, 0, 0x1FF0},
      {enc::ri10(i_lqd, kT, kA, -1), 0, 0, 0x3FFF0},           // wraps
      {enc::rr(i_lqx, kT, kA, kB), 0x2008, 0x0009, 0x2010},    // sum first, then align
      {enc::rr(i_lqx, kT, kA, kB), 0xFFFFFFF0, 0x2010, 0x2000},
      {enc::ri16(i_lqa, kT, 0x800), 0, 0, 0x2000},
      {enc::ri16(i_lqa, kT, -4), 0, 0, 0x3FFF0},
      {enc::ri16(i_lqr, kT, 0x400), 0, 0, 0x2000},             // PC 0x1000 + 0x1000
      {enc::ri16(i_lqr, kT, -0x401), 0, 0, 0x3FFF0},
  };
  for (const Case& c : cases) {
    Harness h;
    h.spe.ls.write_quad(c.expected, ramp(0x30));
    h.spe.gpr[kA] = w0(c.ra);
    h.spe.gpr[kB] = w0(c.rb);
    EXPECT_EQ(h.step(c.word), StepResult::Ok);
    EXPECT_EQ(h.spe.gpr[kT], ramp(0x30)) << disassemble(c.word) << " ra=" << c.ra;
  }
}

TEST(LoadStore, StoresUseTheSameAddressing) {
  const std::pair<std::uint32_t, std::uint32_t> cases[] = {
      {enc::ri10(i_stqd, kT, kA, 2), 0x2020},
      {enc::rr(i_stqx, kT, kA, kB), 0x2040},
      {enc::ri16(i_stqa, kT, 0xC00), 0x3000},
      {enc::ri16(i_stqr, kT, 0x800), 0x3000}};
  for (const auto& [word, address] : cases) {
    Harness h;
    h.spe.gpr[kT] = ramp(0x50);
    h.spe.gpr[kA] = w0(0x2005);
    h.spe.gpr[kB] = w0(0x0040);
    h.step(word);
    EXPECT_EQ(h.spe.ls.read_quad(address), ramp(0x50)) << disassemble(word);
    EXPECT_EQ(h.spe.gpr[kT], ramp(0x50));
  }
}

TEST(LoadStore, HonoursLslr) {
  Harness h;
  h.spe.ls.set_lslr(0x7FFF);
  h.spe.ls.write_quad(0x10, ramp(1));
  h.spe.gpr[kA] = w0(0x8010);
  h.step(enc::ri10(i_lqd, kT, kA, 0));
  EXPECT_EQ(h.spe.gpr[kT], ramp(1));
}

TEST(Branch, TargetsAreAlignedAndWrap) {
  struct Case {
    std::uint32_t word, ra, expected;
  };
  const Case cases[] = {
      {enc::ri16(i_br, 0, 4), 0, 0x1010},
      {enc::ri16(i_br, 0, -0x401), 0, 0x3FFFC},
      {enc::ri16(i_bra, 0, 0x100), 0, 0x400},
      {enc::ri16(i_bra, 0, -1), 0, 0x3FFFC},
      {enc::rr(i_bi, 0, kA), 0x2003, 0x2000},
      {enc::rr(i_bi, 0, kA), 0xFFFFFFFF, 0x3FFFC},
  };
  for (const Case& c : cases) {
    Harness h;
    h.spe.gpr[kA] = w0(c.ra);
    h.step(c.word);
    EXPECT_EQ(h.spe.pc, c.expected) << disassemble(c.word, kPc);
  }
}

TEST(Branch, LinkFormsWriteWordZeroAndClearTheRest) {
  const std::uint32_t forms[] = {enc::ri16(i_brsl, kT, 4), enc::ri16(i_brasl, kT, 0x404),
                                 enc::rr(i_bisl, kT, kA)};
  for (const std::uint32_t word : forms) {
    Harness h;
    h.spe.gpr[kT] = splat32(0xFFFFFFFF);
    h.spe.gpr[kA] = w0(0x1010);
    h.step(word);
    EXPECT_EQ(h.spe.gpr[kT], w0(0x1004)) << disassemble(word, kPc);
    EXPECT_EQ(h.spe.pc, 0x1010u);
  }
  Harness h;  // link wraps at the top of Local Store
  h.step(enc::ri16(i_brsl, kT, 4), 0x3FFFC);
  EXPECT_EQ(h.spe.gpr[kT], w0(0));
  EXPECT_EQ(h.spe.pc, 0xCu);
}

TEST(Branch, BislReadsTheTargetBeforeWritingTheSameRegister) {
  Harness h;
  h.spe.gpr[kA] = w0(0x2000);
  h.step(enc::rr(i_bisl, kA, kA));
  EXPECT_EQ(h.spe.pc, 0x2000u);
  EXPECT_EQ(h.spe.gpr[kA], w0(0x1004));
}

TEST(Branch, ConditionsTestThePreferredWordOrHalfword) {
  struct Case {
    Opcode relative, indirect;
    std::uint32_t value;
    bool taken;
  };
  const Case cases[] = {
      {i_brz, i_biz, 0, true},           {i_brz, i_biz, 0x00010000, false},
      {i_brnz, i_binz, 0, false},        {i_brnz, i_binz, 0x80000000, true},
      {i_brhz, i_bihz, 0xFFFF0000, true}, {i_brhz, i_bihz, 1, false},
      {i_brhnz, i_bihnz, 0xFFFF0000, false}, {i_brhnz, i_bihnz, 0x8000, true}};
  for (const Case& c : cases) {
    for (const bool indirect : {false, true}) {
      Harness h;
      // words 1..3 must not influence the condition
      h.spe.gpr[kT] = Vec128::from_words(c.value, c.taken ? 0xFFFFFFFF : 0, 1, 1);
      h.spe.gpr[kA] = w0(0x2000);
      h.step(indirect ? enc::rr(c.indirect, kT, kA) : enc::ri16(c.relative, kT, 0x400));
      EXPECT_EQ(h.spe.pc, c.taken ? 0x2000u : 0x1004u)
          << insn_info(indirect ? c.indirect : c.relative).mnemonic << " " << c.value;
    }
  }
}

TEST(Interrupts, FeatureBitsActOnlyWhenTheBranchIsTaken) {
  const std::uint32_t always[] = {enc::rr(i_bi, 0, kA), enc::rr(i_bisl, kT, kA),
                                  enc::rr(i_iret, 0, 0)};
  const std::uint32_t conditional[] = {enc::rr(i_biz, kB, kA), enc::rr(i_bihz, kB, kA)};
  const auto run_with = [](std::uint32_t word, std::uint8_t flag, bool before,
                           std::uint32_t condition) {
    Harness h;
    h.spe.interrupts_enabled = before;
    h.spe.gpr[kA] = w0(0x2000);
    h.spe.gpr[kB] = w0(condition);
    h.step(enc::with_flags(word, flag));
    return h.spe.interrupts_enabled;
  };
  for (const std::uint32_t word : always) {
    EXPECT_TRUE(run_with(word, kFlagE, false, 0));
    EXPECT_FALSE(run_with(word, kFlagD, true, 0));
    EXPECT_TRUE(run_with(word, 0, true, 0));
    EXPECT_FALSE(run_with(word, 0, false, 0));
  }
  for (const std::uint32_t word : conditional) {
    EXPECT_TRUE(run_with(word, kFlagE, false, 0));   // taken
    EXPECT_FALSE(run_with(word, kFlagE, false, 1));  // not taken
    EXPECT_FALSE(run_with(word, kFlagD, true, 0));
    EXPECT_TRUE(run_with(word, kFlagD, true, 1));
  }
}

TEST(Interrupts, BothBitsChangeNothingAndWarn) {
  Harness h;
  CycleEventStream stream;
  EventRecorder recorder;
  stream.add_observer(recorder);
  h.spe.interrupts_enabled = true;
  h.step(enc::with_flags(enc::rr(i_bi, 0, kA), kFlagD | kFlagE), kPc, {&stream, 0, nullptr});
  EXPECT_TRUE(h.spe.interrupts_enabled);
  bool warned = false;
  for (const CycleEvent& e : recorder.events) warned |= e.kind == EventKind::Warning;
  EXPECT_TRUE(warned);
}

TEST(Interrupts, IretReturnsToSrr0) {
  Harness h;
  h.spe.srr0 = 0x2002;
  h.step(enc::rr(i_iret));
  EXPECT_EQ(h.spe.pc, 0x2000u);
}

TEST(Bisled, BranchesOnTheEventChannelCountAndAlwaysLinks) {
  for (const bool pending : {false, true}) {
    Harness h;
    h.spe.events.count = pending;
    h.spe.gpr[kA] = w0(0x2000);
    h.spe.gpr[kT] = splat32(7);
    h.step(enc::with_flags(enc::rr(i_bisled, kT, kA), kFlagE));
    EXPECT_EQ(h.spe.pc, pending ? 0x2000u : 0x1004u);
    EXPECT_EQ(h.spe.gpr[kT], w0(0x1004));
    EXPECT_EQ(h.spe.interrupts_enabled, pending);
  }
}

TEST(Halt, SignedAndLogicalComparisons) {
  struct Case {
    std::uint32_t word, a, b;
    bool halts;
  };
  const Case cases[] = {
      {enc::rr(i_heq, 0, kA, kB), 5, 5, true},
      {enc::rr(i_heq, 0, kA, kB), 5, 6, false},
      {enc::rr(i_hgt, 0, kA, kB), 1, 0xFFFFFFFF, true},
      {enc::rr(i_hgt, 0, kA, kB), 0x80000000, 0x7FFFFFFF, false},
      {enc::rr(i_hlgt, 0, kA, kB), 0x80000000, 0x7FFFFFFF, true},
      {enc::rr(i_hlgt, 0, kA, kB), 1, 0xFFFFFFFF, false},
      {enc::ri10(i_heqi, 0, kA, -1), 0xFFFFFFFF, 0, true},
      {enc::ri10(i_hgti, 0, kA, -1), 0, 0, true},
      {enc::ri10(i_hgti, 0, kA, 0), 0, 0, false},
      {enc::ri10(i_hlgti, 0, kA, -1), 0, 0, false},
      {enc::ri10(i_hlgti, 0, kA, 1), 2, 0, true}};
  for (const Case& c : cases) {
    Harness h;
    h.spe.gpr[kA] = w0(c.a);
    h.spe.gpr[kB] = w0(c.b);
    const StepResult result = h.step(c.word);
    EXPECT_EQ(result, c.halts ? StepResult::Stopped : StepResult::Ok) << disassemble(c.word);
    EXPECT_EQ(h.spe.status, c.halts ? 0x4u : 0x1u) << disassemble(c.word);
    EXPECT_EQ(h.spe.pc, 0x1004u);
  }
}
