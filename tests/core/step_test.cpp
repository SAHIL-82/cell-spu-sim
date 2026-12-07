#include <gtest/gtest.h>

#include "support/spu_harness.hpp"

using namespace spu;
using namespace spu::test;
using enum spu::Opcode;

namespace {

// One-register channel used to exercise the Phase 4 boundary.
class FakeChannels final : public ChannelInterface {
 public:
  ChannelStatus next = ChannelStatus::Ok;
  std::uint32_t value = 0;
  std::uint32_t count(const SPEState&, unsigned channel) const override { return channel + 1; }
  ChannelStatus read(SPEState&, unsigned, std::uint32_t& out) override {
    out = value;
    return next;
  }
  ChannelStatus write(SPEState&, unsigned, std::uint32_t in) override {
    if (next == ChannelStatus::Ok) value = in;
    return next;
  }
};

}  // namespace

TEST(Stop, LatchesTheSignalTypeAndStops) {
  for (const std::uint32_t code : {0u, 1u, 0x2000u, 0x3FFFu}) {
    Harness h;
    EXPECT_EQ(h.step(code), StepResult::Stopped);
    EXPECT_EQ(h.spe.status, (code << 16) | 0x2);
    EXPECT_EQ(h.spe.pc, 0x1004u);
    EXPECT_EQ(step_insn(h.spe), StepResult::NotRunning);
    EXPECT_EQ(h.spe.pc, 0x1004u);
    start(h.spe);
    EXPECT_EQ(h.spe.status, 0x1u);
  }
  Harness h;
  EXPECT_EQ(h.step(enc::rr(i_stopd, 1, 2, 3)), StepResult::Stopped);
  EXPECT_EQ(h.spe.status, 0x3FFF0002u);
}

TEST(Stop, KeepsIsolationBits) {
  Harness h;
  put_word(h.spe, 0, 0x00000005);
  h.spe.status = status::kRunning | status::kIsolated;
  step_insn(h.spe);
  EXPECT_EQ(h.spe.status, 0x00050082u);
}

TEST(Invalid, SetsTheStatusBitAndLeavesThePc) {
  Harness h;
  const auto gpr = h.spe.gpr;
  EXPECT_EQ(h.step(0x00800000), StepResult::Stopped);
  EXPECT_EQ(h.spe.status, 0x20u);
  EXPECT_EQ(h.spe.pc, kPc);
  EXPECT_EQ(h.spe.gpr, gpr);
}

TEST(NoEffect, HintsSyncsAndSpecialRegisters) {
  const std::uint32_t words[] = {
      enc::rr(i_nop, 5),        enc::rr(i_lnop),
      enc::rr(i_sync),          enc::with_flags(enc::rr(i_sync), kFlagC),
      enc::rr(i_dsync),         enc::lbti(i_hbr, 4, 5),
      enc::lbt(i_hbra, 4, 5),   enc::lbt(i_hbrr, 4, 5),
      enc::with_flags(enc::lbti(i_hbr, 0, 0), kFlagP),
      enc::rr(i_mtspr, 5, 2)};
  for (const std::uint32_t word : words) {
    Harness h;
    h.spe.gpr[5] = splat32(0x1234);
    const SPEState before = h.spe;
    EXPECT_EQ(h.step(word), StepResult::Ok) << disassemble(word);
    EXPECT_EQ(h.spe.gpr, before.gpr) << disassemble(word);
    EXPECT_EQ(h.spe.pc, 0x1004u);
  }
  Harness h;
  h.spe.gpr[5] = splat32(0x1234);
  h.step(enc::rr(i_mfspr, 5, 3));
  EXPECT_EQ(h.spe.gpr[5], Vec128{});
}

// ISA: stop and stopd set PC <- PC + 4 & LSLR, so a host that restarts the SPU
// after servicing a stop continues at the next word.
TEST(Stop, ResumesAtTheNextWord) {
  for (const std::uint32_t word : {enc::opcode_word(i_stop) | 0x2101u, enc::rr(i_stopd, 0, 0, 0)}) {
    Harness h;
    EXPECT_EQ(h.step(word), StepResult::Stopped);
    EXPECT_EQ(h.spe.pc, kPc + 4);
    put_word(h.spe, kPc + 4, enc::ri16(i_il, 7, 42));
    start(h.spe);
    EXPECT_EQ(step_insn(h.spe), StepResult::Ok);
    EXPECT_EQ(h.spe.gpr[7], splat32(42));

    Harness top;  // wraps through LSLR
    EXPECT_EQ(top.step(word, kDefaultLslr - 3), StepResult::Stopped);
    EXPECT_EQ(top.spe.pc, 0u);
  }
}

TEST(Unimplemented, UnattachedChannelsChangeNothing) {
  for (const std::uint32_t word : {enc::rr(i_rdch, 1, 3), enc::rr(i_wrch, 1, 3),
                                   enc::rr(i_rchcnt, 1, 3)}) {
    Harness h;
    h.spe.gpr[1] = splat32(9);
    put_word(h.spe, kPc, word);
    h.spe.pc = kPc;
    h.spe.status = status::kRunning;
    const SPEState before = h.spe;
    EXPECT_EQ(step_insn(h.spe), StepResult::Unimplemented) << disassemble(word);
    EXPECT_EQ(h.spe, before);
  }
}

TEST(Channels, RouteThroughTheInterface) {
  FakeChannels channels;
  const StepOptions options{nullptr, 0, &channels};
  Harness h;
  h.spe.gpr[1] = Vec128::from_words(0xABCD, 1, 1, 1);
  EXPECT_EQ(h.step(enc::rr(i_wrch, 1, 28), kPc, options), StepResult::Ok);
  EXPECT_EQ(channels.value, 0xABCDu);
  h.step(enc::rr(i_rdch, 2, 29), kPc, options);
  EXPECT_EQ(h.spe.gpr[2], Vec128::from_words(0xABCD, 0, 0, 0));
  h.step(enc::rr(i_rchcnt, 3, 7), kPc, options);
  EXPECT_EQ(h.spe.gpr[3], Vec128::from_words(8, 0, 0, 0));

  channels.next = ChannelStatus::Blocked;
  h.spe.gpr[2] = splat32(5);
  EXPECT_EQ(h.step(enc::rr(i_rdch, 2, 29), kPc, options), StepResult::ChannelBlocked);
  EXPECT_EQ(h.spe.pc, kPc);
  EXPECT_EQ(h.spe.gpr[2], splat32(5));

  channels.next = ChannelStatus::Invalid;
  EXPECT_EQ(h.step(enc::rr(i_rdch, 2, 99), kPc, options), StepResult::Stopped);
  EXPECT_EQ(h.spe.status, status::kInvalidChannel);
  EXPECT_EQ(h.spe.gpr[2], splat32(5));
}

TEST(Events, DescribeEachInstruction) {
  CycleEventStream stream;
  EventRecorder recorder;
  stream.add_observer(recorder);
  Harness h;
  h.spe.gpr[1] = splat32(0x2000);
  h.spe.gpr[2] = splat32(3);
  const std::uint32_t word = enc::ri10(i_stqd, 2, 1, 0);
  h.step(word, kPc, {&stream, 3, nullptr});
  ASSERT_EQ(recorder.events.size(), 2u);
  const CycleEvent& store = recorder.events[0];
  EXPECT_EQ(store.kind, EventKind::MemWrite);
  EXPECT_EQ(store.args[0], 0x2000u);
  EXPECT_EQ(store.args[1], 0x0000000300000003u);
  const CycleEvent& done = recorder.events[1];
  EXPECT_EQ(done.kind, EventKind::InsnExecute);
  EXPECT_EQ(done.pc, kPc);
  EXPECT_EQ(done.insn, word);
  EXPECT_EQ(done.spe, 3);
  EXPECT_EQ(done.args[0], static_cast<std::uint64_t>(i_stqd));
  EXPECT_EQ(done.args[1], 0x1004u);
  EXPECT_EQ(done.flags, 0);

  recorder.events.clear();
  h.step(enc::ri16(i_brsl, 5, 8), kPc, {&stream, 0, nullptr});
  ASSERT_EQ(recorder.events.size(), 2u);
  EXPECT_EQ(recorder.events[0].kind, EventKind::RegWrite);
  EXPECT_EQ(recorder.events[0].flags, 5);
  EXPECT_EQ(recorder.events[0].args[2], std::uint64_t{0x1004} << 32);
  EXPECT_EQ(recorder.events[1].flags, kInsnIsBranch | kInsnBranchTaken);
  EXPECT_EQ(recorder.events[1].args[1], 0x1020u);
  EXPECT_EQ(recorder.events[1].seq, 1u);
}
