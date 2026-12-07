// Static not-taken prediction, the six branch-hint rules and the synchronizing
// instructions (spec: project specification "ILB and HBR"; ref: Handbook
// 24.3.3).
#include <gtest/gtest.h>

#include "support/clock_rig.hpp"

using namespace spu;
using namespace spu::test;
using enum spu::Opcode;

namespace {

constexpr std::uint32_t kTarget = 0x800;

std::uint32_t br(std::uint32_t from, std::uint32_t to) {
  return enc::ri16(i_br, 0, (static_cast<std::int32_t>(to) - static_cast<std::int32_t>(from)) / 4);
}
std::uint32_t hbrr(std::uint32_t from, std::uint32_t branch, std::uint32_t target) {
  return enc::lbt(i_hbrr, (static_cast<std::int32_t>(branch) - static_cast<std::int32_t>(from)) / 4,
                  (static_cast<std::int32_t>(target) - static_cast<std::int32_t>(from)) / 4);
}

// nop;hbrr, `pairs` nop;lnop pairs, then nop;br to kTarget.
struct Hinted : Clock {
  std::uint32_t branch = 0;
  explicit Hinted(unsigned pairs) {
    branch = 8 + 8 * pairs + 4;
    std::vector<std::uint32_t> program{nop(), hbrr(4, branch, kTarget)};
    for (unsigned i = 0; i < pairs; ++i) program.insert(program.end(), {nop(), lnop()});
    program.insert(program.end(), {nop(), br(branch, kTarget)});
    code(0, program);
    code(kTarget, {stop()});
  }
  // Cycles from the hint to the branch, and from the branch to its target.
  std::uint64_t to_branch() const { return at(branch) - at(4); }
  std::uint64_t to_target() const { return at(kTarget) - at(branch); }
};

}  // namespace

// spec: 18 cycles of penalty on top of the single cycle a predicted branch takes.
TEST(Branch, UnhintedTakenBranchCostsEighteenCycles) {
  Clock c;
  c.code(0, {nop(), br(4, kTarget)});
  c.code(kTarget, {stop()});
  c.go();
  EXPECT_EQ(c.at(kTarget) - c.at(4), 19u);
  EXPECT_EQ(c.flushes(FlushReason::Mispredict), 1u);
  EXPECT_EQ(c.stalls(StallReason::BranchFlush), 3u);  // cycles before it resolves
}

TEST(Branch, UntakenAndNextInstructionBranchesAreFree) {
  Clock c;
  c.code(0, {nop(), enc::ri16(i_brnz, 1, 100), nop(), br(12, 16), nop(), stop()});
  c.go();
  EXPECT_EQ(c.at(8) - c.at(4), 1u);
  EXPECT_EQ(c.at(16) - c.at(12), 1u);
  EXPECT_EQ(c.flushes(FlushReason::Mispredict), 0u);
}

// Rule 1: 11 cycles + 4 pairs ahead, the target follows the branch.
TEST(Hint, FarEnoughAheadCostsNothing) {
  Hinted c(14);
  c.go();
  EXPECT_EQ(c.to_branch(), 15u);
  EXPECT_EQ(c.to_target(), 1u);
  EXPECT_EQ(c.hints(HintPhase::Hit), 1u);
  EXPECT_EQ(c.stalls(StallReason::HintStall), 0u);
  EXPECT_EQ(c.flushes(FlushReason::Mispredict), 0u);
}

// Rule 2: closer, but past 4 pairs, the branch waits for the target fetch.
TEST(Hint, InsideTheStallWindowTheBranchWaits) {
  for (const unsigned pairs : {4u, 8u, 13u}) {
    Hinted c(pairs);
    c.go();
    EXPECT_EQ(c.to_branch(), 15u) << pairs;
    EXPECT_EQ(c.to_target(), 1u) << pairs;
    EXPECT_EQ(c.stalls(StallReason::HintStall), 14u - pairs) << pairs;
  }
}

// Rule 3: closer than 4 pairs + 1 cycle the hint is ignored.
TEST(Hint, TooCloseIsIgnored) {
  for (const unsigned pairs : {0u, 3u}) {
    Hinted c(pairs);
    c.go();
    EXPECT_EQ(c.to_branch(), pairs + 1u) << pairs;
    EXPECT_EQ(c.to_target(), 19u) << pairs;
    EXPECT_EQ(c.hints(HintPhase::Ignored), 1u) << pairs;
    EXPECT_EQ(c.stalls(StallReason::HintStall), 0u) << pairs;
  }
}

// Rule 4: one entry; a second hint cancels the first.
TEST(Hint, ANewHintReplacesTheOldOne) {
  constexpr std::uint32_t kBranch = 0x84;
  Clock c;
  std::vector<std::uint32_t> program{nop(), hbrr(4, kBranch, kTarget), nop(),
                                     hbrr(12, 0x400, 0x600)};
  while (program.size() < kBranch / 4 - 1) program.insert(program.end(), {nop(), lnop()});
  program.insert(program.end(), {nop(), br(kBranch, kTarget)});
  c.code(0, program);
  c.code(kTarget, {stop()});
  c.go();
  EXPECT_EQ(c.hints(HintPhase::Cancelled), 1u);
  EXPECT_EQ(c.hints(HintPhase::Hit), 0u);
  EXPECT_EQ(c.at(kTarget) - c.at(kBranch), 19u);
}

// Rule 5: a hint hoisted out of a loop serves every iteration.
TEST(Hint, PersistsAcrossLoopIterations) {
  const auto run = [](bool hinted) {
    constexpr std::uint32_t kLoop = 0x80, kBranch = 0x94;
    Clock c;
    std::vector<std::uint32_t> head{enc::ri16(i_il, 3, 10),
                                    hinted ? hbrr(4, kBranch, kLoop) : lnop()};
    while (head.size() < kLoop / 4) head.insert(head.end(), {nop(), lnop()});
    c.code(0, head);
    c.code(kLoop, {enc::ri10(i_ai, 3, 3, -1), lnop(), enc::ri10(i_ai, 4, 4, 1), lnop(), nop(),
                   enc::ri16(i_brnz, 3, (static_cast<int>(kLoop) - static_cast<int>(kBranch)) / 4),
                   stop()});
    c.go();
    EXPECT_EQ(c.spe().gpr[4], splat32(10));
    return std::pair{c.flushes(FlushReason::Mispredict), c.hints(HintPhase::Hit)};
  };
  EXPECT_EQ(run(false).first, 9u);  // every taken iteration
  // Hinted: nine free iterations; only the exit is mispredicted.
  EXPECT_EQ(run(true), (std::pair<std::size_t, std::size_t>{1, 9}));
}

TEST(Hint, IndirectFormTakesItsTargetFromTheRegister) {
  Clock c;
  c.spe().gpr[7] = splat32(kTarget);
  std::vector<std::uint32_t> program{nop(), enc::lbti(i_hbr, 31, 7)};  // names word 0x80
  while (program.size() < 0x80 / 4) program.insert(program.end(), {nop(), lnop()});
  program.insert(program.end(), {nop(), nop()});
  c.code(0, program);
  c.code(0x80, {enc::rr(i_bi, 0, 7)});
  c.code(kTarget, {stop()});
  c.go();
  EXPECT_EQ(c.hints(HintPhase::Hit), 1u);
  EXPECT_EQ(c.at(kTarget) - c.at(0x80), 1u);
}

// Rule 6: sync drains the pipe, refetches and forgets the hint.
TEST(Sync, DrainsFlushesAndInvalidatesTheHint) {
  Clock c;
  c.code(0, {enc::rr(i_mpy, 5, 1, 2), hbrr(4, 0x100, kTarget), nop(), enc::rr(i_sync), stop()});
  c.go();
  EXPECT_EQ(c.at(12) - c.at(0), 9u);   // waits for the nop ahead of it to commit
  EXPECT_EQ(c.at(16) - c.at(12), 19u);  // then the pipeline is refilled
  EXPECT_EQ(c.flushes(FlushReason::Sync), 1u);
  EXPECT_EQ(c.hints(HintPhase::Cancelled), 1u);
}

TEST(Sync, DsyncWaitsForLoadsAndStoresOnly) {
  Clock c;
  c.code(0, {nop(), enc::ri10(i_lqd, 5, 1, 0), nop(), enc::rr(i_dsync), stop()});
  c.go();
  EXPECT_EQ(c.at(12) - c.at(4), 6u);
  EXPECT_EQ(c.flushes(FlushReason::Sync), 0u);
}

TEST(Sync, SelfModifiedCodeIsSeenAfterSync) {
  const auto run = [](std::uint32_t barrier) {
    Clock c;
    c.spe().gpr[1] = splat32(enc::ri16(i_il, 9, 2));  // the new instruction
    std::vector<std::uint32_t> program{nop(), enc::ri16(i_stqa, 1, 0x40 / 4), nop(), barrier};
    while (program.size() < 0x40 / 4) program.insert(program.end(), {nop(), lnop()});
    program.insert(program.end(), {enc::ri16(i_il, 9, 1), lnop(), lnop(), lnop(), stop()});
    c.code(0, program);
    c.go();
    return c.spe().gpr[9];
  };
  EXPECT_EQ(run(enc::rr(i_sync)), splat32(2));
  EXPECT_EQ(run(lnop()), splat32(1));  // the stale prefetched copy runs
}

TEST(Interrupts, AreTakenOnTheClockAfterThePipesDrain) {
  Clock c;
  c.code(0, {stop()});
  c.code(0x100, {enc::ri16(i_il, 8, 1), stop()});
  c.ps_w(0x4034, 0x101);  // NPC 0x100, interrupts enabled
  c.wr(1, 0x10);
  c.ps_w(0x400C, 1);
  c.go();
  EXPECT_EQ(c.spe().srr0, 0x100u);
  EXPECT_EQ(c.flushes(FlushReason::Interrupt), 1u);
}

TEST(Interrupts, EndAChannelWait) {
  Clock c;
  c.code(0x100, {nop(), enc::rr(i_rdch, 5, 29)});
  c.code(0, {stop()});
  c.ps_w(0x4034, 0x101);
  c.m.start(0);
  c.steps(40);
  EXPECT_EQ(c.spe().status, 0x9u);  // running, waiting
  c.spe().events.count = 1;
  c.resume();
  EXPECT_EQ(c.spe().status, status::kStoppedByStop);
}
