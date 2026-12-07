// Dual issue, the scoreboard and forwarding, unit latencies and the
// double-precision freeze. Expected cycles come from the Handbook (appendix B)
// and the project specification.
#include <gtest/gtest.h>

#include "support/clock_rig.hpp"

using namespace spu;
using namespace spu::test;
using enum spu::Opcode;

namespace {

std::uint32_t even(unsigned rt = 20) { return enc::ri16(i_il, rt, 1); }
std::uint32_t odd(unsigned rt = 40) { return enc::ri7(i_rotqbyi, rt, 1, 0); }

// Issue cycles of the first n words, relative to the first.
std::vector<std::uint64_t> schedule(const std::vector<std::uint32_t>& words,
                                    Profile profile = Profile::Cell) {
  Clock c(profile);
  std::vector<std::uint32_t> program = words;
  program.push_back(stop());
  c.code(0, program);
  c.go();
  std::vector<std::uint64_t> out;
  for (std::uint32_t i = 0; i < words.size(); ++i) out.push_back(c.at(4 * i) - c.at(0));
  return out;
}

using Cycles = std::vector<std::uint64_t>;

}  // namespace

TEST(DualIssue, FirstInstructionsArriveAfterTheFlushFetch) {
  Clock c;
  c.code(0, {nop(), lnop(), stop()});
  c.go();
  EXPECT_EQ(c.at(0), 15u);  // Handbook B.1.4: 15 cycles to load the line buffer
  EXPECT_EQ(c.at(4), 15u);
}

// Handbook tables B-2, B-3 and B-4.
TEST(DualIssue, HandbookExamples) {
  EXPECT_EQ(schedule({even(2), odd(3), even(4), even(5), odd(6), odd(7), odd(8), even(9)}),
            (Cycles{0, 0, 1, 2, 3, 4, 5, 6}));
  EXPECT_EQ(schedule({even(2), odd(3), odd(4), even(5), odd(6), even(7), even(8), odd(9)}),
            (Cycles{0, 0, 1, 2, 3, 4, 5, 5}));
  EXPECT_EQ(schedule({even(2), odd(3), nop(), odd(4), even(5), odd(6), even(7), lnop(),
                      even(8), odd(9)}),
            (Cycles{0, 0, 1, 1, 2, 2, 3, 3, 4, 4}));
}

TEST(DualIssue, ReportsPipeConflictsAndMarksTheSecondOfAPair) {
  Clock c;
  c.code(0, {even(2), odd(3), even(4), even(5), stop()});
  c.go();
  EXPECT_EQ(c.stalls(StallReason::PipeConflict), 1u);
  unsigned dual = 0;
  for (const CycleEvent& e : c.log.events)
    dual += e.kind == EventKind::Issue && (e.flags & kIssueDual) != 0;
  EXPECT_EQ(dual, 1u);
}

TEST(Scoreboard, ConsumersWaitForTheUnitLatency) {
  const auto gap = [](std::uint32_t producer, std::uint32_t consumer) {
    return schedule({producer, lnop(), consumer, lnop()})[2];
  };
  const std::uint32_t use = enc::ri10(i_ai, 9, 5, 1);
  EXPECT_EQ(gap(enc::rr(i_a, 5, 1, 2), use), 2u);      // simple fixed
  EXPECT_EQ(gap(enc::ri7(i_shli, 5, 1, 1), use), 4u);  // word shift
  EXPECT_EQ(gap(enc::rr(i_fa, 5, 1, 2), use), 6u);     // FP6
  EXPECT_EQ(gap(enc::rr(i_mpy, 5, 1, 2), use), 7u);    // FP7
  EXPECT_EQ(schedule({nop(), enc::rr(i_frest, 5, 1), use})[2], 4u);   // odd pipe
  EXPECT_EQ(schedule({nop(), enc::ri10(i_lqd, 5, 1, 0), use})[2], 6u);  // load
}

TEST(Scoreboard, TheOddInstructionDependingOnItsEvenPartnerWaits) {
  EXPECT_EQ(schedule({even(5), enc::ri7(i_rotqbyi, 6, 5, 0)}), (Cycles{0, 2}));
}

TEST(Scoreboard, ForwardsFromThePipeAndReadsTheFileAfterCommit) {
  Clock c;
  std::vector<std::uint32_t> program{enc::ri16(i_il, 5, 7), lnop(), enc::ri10(i_ai, 6, 5, 1),
                                     lnop()};
  for (int i = 0; i < 10; ++i) program.insert(program.end(), {nop(), lnop()});
  program.insert(program.end(), {enc::ri10(i_ai, 7, 5, 2), stop()});
  c.code(0, program);
  c.go();
  EXPECT_EQ(c.spe().gpr[6], splat32(8));
  EXPECT_EQ(c.spe().gpr[7], splat32(9));
  EXPECT_EQ(c.count(EventKind::Bypass, 5), 1u);
  EXPECT_EQ(c.count(EventKind::RegRead, 5), 1u);
}

// Results are written at one depth for every unit, so in program order.
TEST(Scoreboard, CommitsInProgramOrderAtTheRegisterFileStage) {
  Clock c;
  c.code(0, {enc::rr(i_mpy, 5, 1, 2), lnop(), enc::ri16(i_il, 5, 3), lnop(), stop()});
  c.go();
  std::vector<std::uint64_t> writes;
  for (const CycleEvent& e : c.log.events)
    if (e.kind == EventKind::RegWrite) writes.push_back(e.cycle);
  EXPECT_EQ(writes, (Cycles{c.at(0) + 8, c.at(8) + 8}));
  EXPECT_EQ(c.spe().gpr[5], splat32(3));
}

// spec: Cell/B.E. freezes both pipes for T+1..T+6; latency 13.
TEST(DoublePrecision, CellFreezesBothPipesForSixCycles) {
  const std::uint32_t dp = enc::rr(i_dfa, 5, 1, 2);
  EXPECT_EQ(schedule({dp, odd(8), enc::rr(i_dfa, 6, 1, 2), lnop()}), (Cycles{0, 7, 8, 8 + 7}));
  EXPECT_EQ(schedule({dp, lnop(), enc::rr(i_dfm, 6, 5, 2)})[2], 13u);  // dependent

  Clock c;
  c.code(0, {dp, stop()});
  c.go();
  EXPECT_EQ(c.stalls(StallReason::DpFreeze), 7u);  // the partner, then six cycles
}

TEST(DoublePrecision, EdpIsFullyPipelinedAtNineCycles) {
  const auto dp = [](unsigned rt, unsigned ra = 1) { return enc::rr(i_dfma, rt, ra, 2); };
  EXPECT_EQ(schedule({dp(5), odd(10), dp(6), odd(11), dp(7), odd(12)}, Profile::CellEdp),
            (Cycles{0, 0, 1, 1, 2, 2}));
  EXPECT_EQ(schedule({dp(5), lnop(), dp(6, 5)}, Profile::CellEdp)[2], 9u);
}

// ref: GCC spu.md schedules fesd and frds like other double precision on
// celledp; fscrrd keeps the Handbook's 13 with a 6-cycle stall.
TEST(DoublePrecision, EdpConversionsArePipelinedAndFscrrdIsNot) {
  for (const spu::Opcode op : {i_fesd, i_frds}) {
    EXPECT_EQ(schedule({enc::rr(op, 5, 1), lnop(), enc::rr(op, 6, 1)}, Profile::CellEdp)[2], 1u);
    EXPECT_EQ(schedule({enc::rr(op, 5, 1), lnop(), enc::rr(op, 6, 1)})[2], 8u);  // cell
  }
  EXPECT_EQ(schedule({enc::rr(i_fscrrd, 5), lnop(), even(6)}, Profile::CellEdp)[2], 8u);
}

TEST(Fpscr, ReadsWaitForTheInstructionsThatChangeIt) {
  // fa raises no flag on zeros; frds of a denormal sets one at commit (age 14).
  Clock c;
  c.spe().gpr[1] = Vec128::from_words(0, 1, 0, 1);
  c.code(0, {enc::rr(i_frds, 5, 1), lnop(), enc::rr(i_fscrrd, 6), stop()});
  c.go();
  EXPECT_GT(c.at(8) - c.at(0), 13u);
  EXPECT_NE(c.spe().gpr[6], Vec128{});
}

TEST(Channels, SecondAccessWithinFiveCyclesIsRetriedWithAFlush) {
  Clock c;
  c.code(0, {nop(), enc::rr(i_wrch, 1, 7), nop(), enc::rr(i_wrch, 1, 7), stop()});
  c.go();
  EXPECT_EQ(c.flushes(FlushReason::ChannelRetry), 1u);
  // Detected one cycle after the first, resolved 4 later, refetched in 15.
  EXPECT_EQ(c.at(12) - c.at(4), 1u + 4u + 15u);
  EXPECT_EQ(c.count(EventKind::ChannelWrite, 7), 2u);
}

TEST(Channels, RetryWindowAndTheEventChannelGroup) {
  const auto retries = [](unsigned first, unsigned second, unsigned padding) {
    Clock c;
    std::vector<std::uint32_t> program{nop(), enc::rr(i_wrch, 1, first)};
    for (unsigned i = 0; i < padding; ++i) program.insert(program.end(), {nop(), lnop()});
    program.insert(program.end(), {nop(), enc::rr(i_wrch, 1, second), stop()});
    c.code(0, program);
    c.go();
    return c.flushes(FlushReason::ChannelRetry);
  };
  EXPECT_EQ(retries(7, 7, 4), 1u);  // 5 cycles apart
  EXPECT_EQ(retries(7, 7, 5), 0u);  // 6
  EXPECT_EQ(retries(7, 14, 0), 0u);
  EXPECT_EQ(retries(1, 2, 0), 1u);  // event mask then acknowledge
}

TEST(Channels, ABlockedReadHoldsIssueUntilDataArrives) {
  Clock c;
  c.code(0, {nop(), enc::rr(i_rdch, 5, 29), stop()});
  c.m.start(0);
  c.steps(100);
  EXPECT_EQ(c.spe().status, 0x9u);  // running, waiting
  EXPECT_TRUE(c.issues(4).empty());
  EXPECT_GT(c.stalls(StallReason::ChannelBlocked), 50u);
  c.ps_w(0x400C, 0x1234);
  c.resume();
  EXPECT_EQ(c.at(4), 100u);
  EXPECT_EQ(c.spe().gpr[5], Vec128::from_words(0x1234, 0, 0, 0));
}

TEST(Channels, AReservedChannelDoesNotStopTheClockedSpu) {
  Clock c;
  c.spe().gpr[5] = splat32(9);
  c.code(0, {nop(), enc::rr(i_rdch, 5, 6), stop()});
  c.go();
  EXPECT_EQ(c.spe().status, status::kStoppedByStop);
  EXPECT_EQ(c.spe().gpr[5], Vec128{});
}
