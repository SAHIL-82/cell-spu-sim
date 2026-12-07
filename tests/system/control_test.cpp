// PPE MMIO control, the channel access facility and isolation (CBEA v1.02
// chapters 8, 11 and 16).
#include <algorithm>

#include "references/tsv.hpp"
#include "support/system_rig.hpp"

using namespace spu;
using namespace spu::test;
using enum spu::Opcode;

TEST(Mmio, EveryRegisterInTheTableIsHandled) {
  Rig r;
  for (const Row& row : read_tsv("mmio.tsv")) {
    const auto area = row.at("area") == "problem" ? MmioArea::Problem : MmioArea::Privilege2;
    const std::uint32_t offset = num(row.at("offset"));
    if (row.at("access") != "W") r.m.mmio_read(0, area, offset);
    if (row.at("access") != "R") r.m.mmio_write(0, area, offset, 0);
  }
  EXPECT_EQ(r.count_events(EventKind::Warning), 0u);
  r.ps(0x1234);
  EXPECT_EQ(r.count_events(EventKind::Warning), 1u);
}

TEST(RunControl, RunStopAndNextPc) {
  Rig r;
  put_word(r.spe(), 0x200, enc::ri16(i_stop, 0, 0));
  r.ps_w(0x4034, 0x200);
  r.ps_w(0x401C, 1);
  EXPECT_EQ(r.ps(0x401C), 1u);
  EXPECT_EQ(r.ps(0x4024), 1u);
  r.ps_w(0x4034, 0x800);  // ignored while running
  r.ps_w(0x401C, 0);
  EXPECT_EQ(r.ps(0x4024), 0u);
  EXPECT_EQ(r.ps(0x4034), 0x200u);
  EXPECT_EQ(r.m.step_insn(0), StepResult::NotRunning);
}

TEST(RunControl, StopWhileBlockedKeepsTheWaitBit) {
  Rig r;
  put_word(r.spe(), 0, enc::rr(i_rdch, 1, 29));
  r.ps_w(0x401C, 1);
  r.m.step_insn(0);
  r.ps_w(0x401C, 0);
  EXPECT_EQ(r.ps(0x4024), 0x8u);
}

TEST(PrivCntl, SingleStep) {
  Rig r;
  r.p2_w(0x4040, 1);
  r.ps_w(0x401C, 1);
  put_word(r.spe(), 0, enc::ri16(i_il, 1, 1));
  EXPECT_EQ(r.m.step_insn(0), StepResult::Stopped);
  EXPECT_EQ(r.ps(0x4024), 0x10u);
  EXPECT_EQ(r.ps(0x4034), 4u);
}

TEST(Lslr, IsSetThroughPrivilege2) {
  Rig r;
  r.p2_w(0x4058, 0xFFFF);
  EXPECT_EQ(r.p2(0x4058), 0xFFFFu);
}

TEST(ChannelAccess, SavesAndRestoresDataAndCountsSeparately) {
  Rig r;
  r.ps_w(0x400C, 1);
  r.ps_w(0x400C, 2);
  r.wr(1, 0);
  r.p2_w(0x4060, 0);
  EXPECT_EQ(r.p2(0x4070), 0x10u);  // pending events, unmasked
  r.p2_w(0x4060, 29);
  EXPECT_EQ(r.p2(0x4068), 2u);
  EXPECT_EQ(r.p2(0x4070), 1u);  // oldest first
  EXPECT_EQ(r.p2(0x4070), 2u);

  Rig to;
  to.p2_w(0x4060, 29);
  to.p2_w(0x4070, 1);
  to.p2_w(0x4070, 2);
  EXPECT_EQ(to.cnt(29), 0u);  // data alone does not change the count
  to.p2_w(0x4068, 2);
  EXPECT_EQ(to.rd(29), 1u);
  EXPECT_EQ(to.rd(29), 2u);
  for (const unsigned ch : {3u, 4u, 24u, 25u, 27u}) {
    to.p2_w(0x4060, ch);
    to.p2_w(0x4070, 100 + ch);
    to.p2_w(0x4068, 1);
    EXPECT_EQ(to.rd(ch), 100 + ch);
  }
  for (const unsigned ch : {28u, 30u}) {
    to.p2_w(0x4060, ch);
    to.p2_w(0x4068, 0);
    EXPECT_EQ(to.cnt(ch), 0u);
    to.p2_w(0x4068, 1);
    EXPECT_EQ(to.cnt(ch), 1u);
  }
}

namespace {

struct FakeLoader final : IsolationAuthenticator {
  bool accept = true;
  std::uint64_t seen = 0;
  bool load(std::uint64_t ea, std::span<const std::uint8_t>, LocalStore& store,
            std::uint32_t& entry) override {
    seen = ea;
    if (!accept) return false;
    const auto secret = pattern(64, 3);
    store.write_bytes(0x100, secret);
    entry = 0x400;
    return true;
  }
};

// Status bits [E, L, IS, R] of CBEA figure 11-1.
constexpr std::uint32_t kLoadState = 0x281, kLoadFailed = 0x280, kIsoRun = 0x81,
                        kIsoStopped = 0x80, kExit = 0x481;

struct Isolated : Rig {
  FakeLoader loader;
  Isolated() : Rig(2) {
    m.set_authenticator(&loader);
    ps_w(0x1400C, 0x12);
    ps_w(0x1C00C, 0x3400);
    p2_w(0x4040, 4);  // load enable
  }
  void enter() {
    ps_w(0x401C, 3);
    steps(1);
    ASSERT_EQ(ps(0x4024), kIsoRun);
  }
};

}  // namespace

TEST(Isolation, LoadNeedsTheEnableBitAndAStoppedSpu) {
  Isolated r;
  r.p2_w(0x4040, 0);
  r.ps_w(0x401C, 3);
  EXPECT_EQ(r.ps(0x4024), 0u);
  r.p2_w(0x4040, 4);
  r.p2_w(0x4058, 0xFFFF);
  r.ps_w(0x401C, 3);
  EXPECT_EQ(r.ps(0x4024), kLoadState);
  EXPECT_EQ(r.p2(0x4058), 0x3FFFFu);  // forced to the maximum
  EXPECT_EQ(r.m.step_insn(0), StepResult::NotRunning);
  r.steps(1);
  EXPECT_EQ(r.ps(0x4024), kIsoRun);
  EXPECT_EQ(r.loader.seen, 0x1200003400u);
  EXPECT_EQ(r.spe().pc, 0x400u);
  EXPECT_EQ(r.rd(13), 2u);
}

TEST(Isolation, ExternalAccessReachesOnlyTheOpenArea) {
  Isolated r;
  r.enter();
  const auto secret = pattern(64, 3);
  const std::vector<std::uint8_t> zeros(64);
  EXPECT_EQ(r.peek(r.m.ls_alias(0) + 0x100, 64), zeros);
  r.poke(r.m.ls_alias(0) + 0x100, pattern(64, 99));
  EXPECT_EQ(r.ls(0x100, 64), secret);
  r.poke(r.m.ls_alias(0) + 0x3E000, pattern(64, 5));
  EXPECT_EQ(r.peek(r.m.ls_alias(0) + 0x3E000, 64), pattern(64, 5));
  // Another SPE's DMA, and a proxy command from the PPE.
  r.dma(mfc::kGet, 0, r.m.ls_alias(0) + 0x100, 64, 0, 1);
  r.drain(1);
  EXPECT_EQ(r.ls(0, 64, 1), zeros);
  r.proxy(mfc::kPut, 0x100, 0x8000, 64);
  r.drain();
  EXPECT_EQ(r.peek(0x8000, 64), zeros);
  // The SPU's own commands are not external.
  r.dma(mfc::kPut, 0x100, 0x9000, 64);
  r.drain();
  EXPECT_EQ(r.peek(0x9000, 64), secret);
  EXPECT_EQ(r.m.load_elf(0, {}), ElfError::Isolated);
  EXPECT_GE(r.count_events(EventKind::IsoBlocked), 4u);
}

TEST(Isolation, SupervisoryPauseAndInspectionAreDisabled) {
  Isolated r;
  r.enter();
  r.ps_w(0x401C, 0);
  EXPECT_EQ(r.ps(0x4024), kIsoRun);
  r.p2_w(0x4040, 1);
  EXPECT_EQ(r.p2(0x4040) & 1, 0u);
  EXPECT_EQ(r.ps(0x4034), 0u);
  r.p2_w(0x4058, 0xFF);
  EXPECT_EQ(r.p2(0x4058), 0x3FFFFu);
  r.spe().events.pending = 0x10;
  r.p2_w(0x4060, 0);
  EXPECT_EQ(r.p2(0x4070), 0u);
}

TEST(Isolation, StoppedIsolatedSpuResumesButKeepsItsPc) {
  Isolated r;
  r.enter();
  put_word(r.spe(), 0x400, enc::ri16(i_stop, 0, 0));
  r.m.step_insn(0);
  EXPECT_EQ(r.ps(0x4024), kIsoStopped | 0x2);
  r.ps_w(0x4034, 0x800);
  r.ps_w(0x401C, 1);
  EXPECT_EQ(r.ps(0x4024), kIsoRun);
  EXPECT_EQ(r.spe().pc, 0x404u);
}

TEST(Isolation, ExitAndCancellationEraseLocalStoreAndRegisters) {
  for (const bool stopped_first : {false, true}) {
    Isolated r;
    r.enter();
    for (Vec128& g : r.spe().gpr) g = splat32(0x5EC2E7);
    r.ls_w(0x3FFF0, pattern(16));  // open area is erased too
    r.wr(14, 0x44);
    r.ps_w(0x400C, 7);
    if (stopped_first) r.spe().status = kIsoStopped | 0x2;
    r.ps_w(0x401C, 2);
    EXPECT_EQ(r.ps(0x4024), kExit);
    EXPECT_EQ(r.peek(r.m.ls_alias(0) + 0x100, 4), std::vector<std::uint8_t>(4));
    r.steps(1);
    EXPECT_EQ(r.ps(0x4024), 0u);
    EXPECT_EQ(r.spe().isolation, IsolationPhase::Normal);
    EXPECT_TRUE(std::ranges::all_of(r.spe().ls.bytes(), [](std::uint8_t b) { return b == 0; }));
    for (const Vec128& g : r.spe().gpr) ASSERT_EQ(g, Vec128{});
    EXPECT_EQ(r.spe().srr0, 0u);
    EXPECT_EQ(r.cnt(29), 0u);
  }
}

TEST(Isolation, FailedLoadStaysClosedUntilExit) {
  Isolated r;
  r.loader.accept = false;
  r.ls_w(0x100, pattern(16));
  r.ps_w(0x401C, 3);
  r.steps(1);
  EXPECT_EQ(r.ps(0x4024), kLoadFailed);
  EXPECT_EQ(r.peek(r.m.ls_alias(0) + 0x100, 16), std::vector<std::uint8_t>(16));
  r.ps_w(0x401C, 1);
  EXPECT_EQ(r.ps(0x4024), kLoadFailed);
  r.ps_w(0x401C, 2);
  r.steps(1);
  EXPECT_EQ(r.ps(0x4024), 0u);
  EXPECT_EQ(r.ls(0x100, 16), std::vector<std::uint8_t>(16));
  EXPECT_EQ(r.count_events(EventKind::IsoTransition), 4u);
}

TEST(Determinism, ObservationAndRepetitionDoNotChangeAMixedRun) {
  const auto run = [](bool observe) {
    MachineConfig config;
    config.spe_count = 4;
    auto m = Machine::create(config).value();
    EventRecorder rec;
    if (observe) m.add_observer(rec);
    for (unsigned i = 0; i < 4; ++i) {
      ChannelUnit u;
      m.spe(i).decrementer = {100, true};
      for (const std::uint32_t op : {mfc::kGetllar, mfc::kPut, mfc::kGet}) {
        u.write(m.spe(i), 16, 0x100 * i);
        u.write(m.spe(i), 18, op == mfc::kGetllar ? 0x1000 : 0x1000 + 0x40 * i);
        u.write(m.spe(i), 19, 128 - (op == mfc::kGetllar ? 0 : 64));
        u.write(m.spe(i), 21, op);
      }
    }
    for (unsigned c = 0; c < 200; ++c) m.step_cycle();
    return m.snapshot();
  };
  EXPECT_EQ(run(false), run(true));
  EXPECT_EQ(run(false), run(false));
}
