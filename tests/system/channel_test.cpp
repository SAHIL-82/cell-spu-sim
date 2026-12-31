// Channels, mailboxes, signals, events, decrementer and interrupts. Expected
// values: CBEA v1.02 chapter 9 and references/channels.tsv.
#include <set>
#include <string>

#include "references/tsv.hpp"
#include "support/system_rig.hpp"

using namespace spu;
using namespace spu::test;
using enum spu::Opcode;

// Every channel accepts both accesses; the illegal ones (reserved, or against
// the table's direction) read zero or are dropped, with a warning.
TEST(ChannelMap, DirectionsAndReservedChannelsFollowTheTable) {
  std::set<unsigned> readable, writable;
  for (const Row& r : read_tsv("channels.tsv")) {
    if (r.at("access") == "R") readable.insert(num(r.at("number")));
    if (r.at("access") == "W") writable.insert(num(r.at("number")));
  }
  EXPECT_EQ(readable.size() + writable.size(), 28u);
  for (unsigned ch = 0; ch < 128; ++ch) {
    for (const bool write : {false, true}) {
      SPEState spe;
      CycleEventStream stream;
      EventRecorder log;
      stream.add_observer(log);
      ChannelUnit u(&stream);
      std::uint32_t v = 0xDEADBEEF;
      const bool legal = write ? writable.contains(ch) : readable.contains(ch);
      const ChannelStatus status = write ? u.write(spe, ch, 5) : u.read(spe, ch, v);
      EXPECT_NE(status, ChannelStatus::Invalid) << ch;
      std::size_t warnings = 0;
      for (const CycleEvent& e : log.events) {
        const bool illegal_access =
            e.kind == EventKind::Warning &&
            (e.args[0] == static_cast<std::uint64_t>(WarningCode::ReservedChannel) ||
             e.args[0] == static_cast<std::uint64_t>(WarningCode::WrongChannelDirection));
        warnings += illegal_access;
      }
      EXPECT_EQ(warnings, legal ? 0u : 1u) << ch << " write " << write;
      if (legal) continue;
      EXPECT_EQ(status, ChannelStatus::Ok) << ch;
      EXPECT_EQ(spe, SPEState{}) << ch;
      if (!write) {
        EXPECT_EQ(v, 0u) << ch;
      }
    }
  }
}

TEST(ChannelMap, InitialCountsAndBlockingFollowTheTable) {
  Rig r;
  for (const Row& row : read_tsv("channels.tsv")) {
    const unsigned ch = num(row.at("number"));
    std::uint32_t expected = 1;
    if (row.at("access") == "-") expected = 0;
    // Event status, signals, tag, stall and atomic status, inbound mailbox
    // start empty (CBEA 16.3.3); the command queue starts with 16 free slots.
    if (std::set<unsigned>{0, 3, 4, 24, 25, 27, 29}.contains(ch)) expected = 0;
    if (ch == 21) expected = 16;
    EXPECT_EQ(r.cnt(ch), expected) << ch;
    if (row.at("access") == "R") {
      EXPECT_EQ(r.blocks(ch), row.at("blocking") == "yes") << ch;
    }
  }
  for (unsigned ch = 31; ch < 128; ++ch) EXPECT_EQ(r.cnt(ch), 0u);
}

TEST(ChannelInstructions, BlockSetsTheWaitingBitAndResumes) {
  Rig r;
  put_word(r.spe(), 0, enc::rr(i_rdch, 5, 29));
  r.m.start(0);
  EXPECT_EQ(r.m.step_insn(0), StepResult::ChannelBlocked);
  EXPECT_EQ(r.ps(0x4024), 0x9u);  // running, waiting
  EXPECT_EQ(r.spe().pc, 0u);
  r.ps_w(0x400C, 0x1234);
  EXPECT_EQ(r.m.step_insn(0), StepResult::Ok);
  EXPECT_EQ(r.spe().gpr[5], Vec128::from_words(0x1234, 0, 0, 0));
  EXPECT_EQ(r.ps(0x4024), 0x1u);
  EXPECT_EQ(r.count_events(EventKind::ChannelBlock), 1u);
}

// Handbook 17.1.3: reserved channels read as zero and drop writes.
TEST(ChannelInstructions, ReservedChannelsReadZeroDropWritesAndWarn) {
  for (const unsigned ch : {5u, 6u, 10u, 31u, 127u}) {
    for (const bool write : {false, true}) {
      Rig r;
      r.spe().gpr[1] = splat32(7);
      put_word(r.spe(), 0, enc::rr(write ? i_wrch : i_rdch, 1, ch));
      r.m.start(0);
      EXPECT_EQ(r.m.step_insn(0), StepResult::Ok) << ch;
      EXPECT_EQ(r.spe().status, 1u) << ch;
      EXPECT_EQ(r.spe().gpr[1], write ? splat32(7) : Vec128{}) << ch;
      EXPECT_EQ(r.count_events(EventKind::Warning), 1u) << ch;
    }
  }
}

// Handbook 17.1.3: retail processors do not stop on a wrong-direction access.
TEST(ChannelInstructions, WrongDirectionReadsZeroDropsWritesAndWarns) {
  for (const bool write : {false, true}) {
    Rig r;
    r.spe().gpr[1] = splat32(7);
    // rdch of the write-only outbound mailbox, wrch to the read-only inbound one.
    put_word(r.spe(), 0, write ? enc::rr(i_wrch, 1, 29) : enc::rr(i_rdch, 1, 28));
    r.m.start(0);
    EXPECT_EQ(r.m.step_insn(0), StepResult::Ok);
    EXPECT_EQ(r.spe().status, 1u);
    EXPECT_EQ(r.spe().gpr[1], write ? splat32(7) : Vec128{});
    EXPECT_EQ(r.cnt(29), 0u);
    EXPECT_EQ(r.count_events(EventKind::Warning), 1u);
  }
}

TEST(ChannelInstructions, RchcntOfAReservedChannelIsZero) {
  Rig r;
  r.spe().gpr[1] = splat32(7);
  put_word(r.spe(), 0, enc::rr(i_rchcnt, 1, 6));
  r.m.start(0);
  EXPECT_EQ(r.m.step_insn(0), StepResult::Ok);
  EXPECT_EQ(r.spe().gpr[1], Vec128{});
}

TEST(Mailbox, InboundIsFourDeepAndOverrunLosesTheNewestEntry) {
  Rig r;
  for (std::uint32_t v = 1; v <= 4; ++v) r.ps_w(0x400C, v);
  EXPECT_EQ(r.ps(0x4014) >> 8 & 0xFF, 0u);  // no free slot
  r.ps_w(0x400C, 5);
  r.ps_w(0x400C, 6);
  EXPECT_EQ(r.cnt(29), 4u);
  for (const std::uint32_t v : {1u, 2u, 3u, 6u}) EXPECT_EQ(r.rd(29), v);
  EXPECT_TRUE(r.blocks(29));
  EXPECT_EQ(r.ps(0x4014) >> 8 & 0xFF, 4u);
}

TEST(Mailbox, OutboundStallsUntilThePpeReads) {
  for (const unsigned channel : {28u, 30u}) {
    Rig r;
    EXPECT_EQ(r.wr(channel, 11), ChannelStatus::Ok);
    EXPECT_EQ(r.cnt(channel), 0u);
    EXPECT_EQ(r.wr(channel, 12), ChannelStatus::Blocked);
    EXPECT_EQ(r.ps(0x4014) & 0x00FF00FF, channel == 28 ? 0x1u : 0x00010000u);
    EXPECT_EQ(channel == 28 ? r.ps(0x4004) : r.p2(0x4000), 11u);
    EXPECT_EQ(r.cnt(channel), 1u);
    EXPECT_EQ(r.spe().events.pending, channel == 28 ? 0x80u : 0x40u);  // Le, Me
    EXPECT_EQ(r.wr(channel, 12), ChannelStatus::Ok);
  }
}

TEST(Signals, OverwriteAndOrModes) {
  for (const bool use_or : {false, true}) {
    for (const unsigned n : {0u, 1u}) {
      Rig r;
      r.p2_w(0x4078, use_or ? 1u << n : 0);
      const std::uint32_t reg = n == 0 ? 0x1400C : 0x1C00C;
      r.ps_w(reg, 0x0F);
      r.ps_w(reg, 0xF0);
      EXPECT_EQ(r.cnt(3 + n), 1u);
      EXPECT_EQ(r.ps(reg), use_or ? 0xFFu : 0xF0u);
      EXPECT_EQ(r.cnt(3 + n), 1u);  // an MMIO read does not consume
      EXPECT_EQ(r.rd(3 + n), use_or ? 0xFFu : 0xF0u);
      EXPECT_EQ(r.cnt(3 + n), 0u);
      EXPECT_EQ(r.ps(reg), 0u);
      EXPECT_EQ(r.spe().events.pending, n == 0 ? 0x200u : 0x100u);
    }
  }
}

TEST(Events, MaskAckAndCountFollowTheEventRegisterModel) {
  Rig r;
  r.ps_w(0x400C, 1);  // Mb, while disabled
  EXPECT_EQ(r.spe().events.pending, 0x10u);
  EXPECT_EQ(r.cnt(0), 0u);
  r.wr(1, 0xFFFFFFFF);
  EXPECT_EQ(r.rd(11), 0x1FFBu);  // only the twelve defined bits
  EXPECT_EQ(r.cnt(0), 1u);       // enabling a pending event
  EXPECT_EQ(r.rd(0), 0x10u);
  EXPECT_EQ(r.cnt(0), 0u);
  EXPECT_EQ(r.spe().events.pending, 0x10u);  // reading does not acknowledge
  r.wr(2, 0);
  EXPECT_EQ(r.cnt(0), 1u);  // still pending after an acknowledgment write
  r.wr(2, 0x10);
  EXPECT_EQ(r.spe().events.pending, 0u);
  EXPECT_EQ(r.rd(0), 0u);  // the phantom event of CBEA 9.11.1
}

TEST(Events, InboundMailboxRaisesOnlyWhenItBecomesNonEmpty) {
  Rig r;
  r.ps_w(0x400C, 1);
  r.wr(2, 0x10);
  r.ps_w(0x400C, 2);
  EXPECT_EQ(r.spe().events.pending, 0u);
}

TEST(Events, PrivilegedAttentionAndMultisourceSync) {
  Rig r;
  r.p2_w(0x4040, 2);
  EXPECT_EQ(r.spe().events.pending, 0x800u);
  EXPECT_EQ(r.p2(0x4040), 0u);  // the request bit reads as zero
  EXPECT_EQ(r.wr(9, 0), ChannelStatus::Ok);
  EXPECT_EQ(r.cnt(9), 0u);
  EXPECT_EQ(r.wr(9, 0), ChannelStatus::Blocked);
  r.steps(1);
  EXPECT_EQ(r.cnt(9), 1u);
  EXPECT_EQ(r.spe().events.pending, 0x1800u);
  r.ps_w(0x0, 0);
  EXPECT_EQ(r.ps(0x0), 1u);
  r.steps(1);
  EXPECT_EQ(r.ps(0x0), 0u);
}

TEST(Decrementer, CountsAtItsPeriodAndRaisesTmOnTheSignChange) {
  MachineConfig config;
  config.system.decrementer_period = 4;
  Rig r(1, config);
  r.steps(8);
  EXPECT_EQ(r.rd(8), 0u);  // not started
  r.wr(7, 1);
  r.steps(4);
  EXPECT_EQ(r.rd(8), 0u);
  EXPECT_EQ(r.spe().events.pending, 0u);
  r.steps(4);
  EXPECT_EQ(r.rd(8), 0xFFFFFFFFu);
  EXPECT_EQ(r.spe().events.pending, 0x20u);
}

TEST(Decrementer, LoadingANegativeValueOverPositiveSignalsAtOnce) {
  Rig r;
  r.wr(7, 0x80000000);
  EXPECT_EQ(r.spe().events.pending, 0x20u);
  r.wr(2, 0x20);  // Tm disabled: stops it
  r.wr(7, 0x90000000);
  EXPECT_EQ(r.spe().events.pending, 0u);  // MSB did not change 0 -> 1
}

TEST(Decrementer, AckStopsItOnlyWhenTmIsDisabled) {
  for (const bool enabled : {false, true}) {
    for (const bool pending : {false, true}) {
      MachineConfig config;
      config.system.decrementer_period = 1;
      Rig r(1, config);
      r.wr(1, enabled ? 0x20u : 0u);
      r.wr(7, pending ? 0u : 1000u);
      r.steps(1);
      ASSERT_EQ(r.spe().events.pending, pending ? 0x20u : 0u);
      r.wr(2, 0x20);
      const std::uint32_t at_ack = r.rd(8);
      r.steps(5);
      EXPECT_EQ(r.rd(8), enabled ? at_ack - 5 : at_ack) << enabled << pending;
    }
  }
  // Acknowledging other bits never stops it.
  Rig r;
  r.wr(7, 5);
  r.wr(2, 0x1FDB);
  EXPECT_TRUE(r.spe().decrementer.running);
}

TEST(Machine, MachineStatusAndSrr0Channels) {
  Rig r;
  EXPECT_EQ(r.rd(13), 0u);
  r.ps_w(0x4034, 0x101);  // PC 0x100, interrupts enabled
  EXPECT_EQ(r.rd(13), 1u);
  EXPECT_EQ(r.ps(0x4034), 0x101u);
  r.wr(14, 0x2468);
  EXPECT_EQ(r.rd(15), 0x2468u);
}

TEST(Bisled, BranchesWhileTheEventCountIsNonZero) {
  Rig r;
  r.spe().gpr[2] = splat32(0x400);
  put_word(r.spe(), 0, enc::rr(i_bisled, 1, 2));
  r.m.start(0);
  r.m.step_insn(0);
  EXPECT_EQ(r.spe().pc, 4u);
  r.wr(1, 0x10);
  r.ps_w(0x400C, 1);
  r.spe().pc = 0;
  r.m.step_insn(0);
  EXPECT_EQ(r.spe().pc, 0x400u);
}

TEST(Interrupts, EnabledEventVectorsToZero) {
  Rig r;
  put_word(r.spe(), 0, enc::ri16(i_il, 9, 77));
  put_word(r.spe(), 0x100, enc::ri16(i_il, 8, 1));
  r.ps_w(0x4034, 0x101);
  r.wr(1, 0x10);
  r.ps_w(0x400C, 1);
  r.m.start(0);
  EXPECT_EQ(r.m.step_insn(0), StepResult::Ok);
  EXPECT_EQ(r.spe().srr0, 0x100u);
  EXPECT_EQ(r.spe().gpr[9], splat32(77));
  EXPECT_FALSE(r.spe().interrupts_enabled);
  EXPECT_EQ(r.spe().pc, 4u);
}

TEST(Observability, ChannelAndEventActivityIsTraced) {
  Rig r;
  r.spe().gpr[1] = splat32(0x20);
  put_word(r.spe(), 0, enc::rr(i_wrch, 1, 7));
  put_word(r.spe(), 4, enc::rr(i_wrch, 1, 2));
  r.m.start(0);
  r.m.step_insn(0);
  r.m.step_insn(0);
  EXPECT_EQ(r.count_events(EventKind::ChannelWrite), 2u);
  EXPECT_EQ(r.count_events(EventKind::EventAck), 1u);
  EXPECT_EQ(r.count_events(EventKind::DecState), 2u);  // started, stopped
}
