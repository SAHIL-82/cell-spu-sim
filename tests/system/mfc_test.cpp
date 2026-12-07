// DMA queues, checks, ordering, tag status, lists and atomics. Expected
// behaviour: CBEA v1.02 chapter 7 and 9.3, 9.4.
#include "references/tsv.hpp"
#include "support/system_rig.hpp"

using namespace spu;
using namespace spu::test;

TEST(MfcOpcodes, ExactlyTheReferenceTableIsValid) {
  std::vector<bool> expected(256);
  for (const Row& r : read_tsv("mfc_commands.tsv")) expected[num(r.at("opcode"))] = true;
  for (unsigned op = 0; op < 256; ++op) EXPECT_EQ(mfc_opcode_valid(op), expected[op]) << op;
}

TEST(Dma, UnrollsOnePacketPerStepUpToTheOutstandingLimit) {
  Rig r;
  const auto data = pattern(16384);
  r.poke(0x10000, data);
  r.dma(mfc::kGet, 0x2000, 0x10000, 16384);
  r.steps(1 + 5);  // one check, then one request per step
  EXPECT_EQ(r.spe().mfc.outstanding, 5u);
  r.steps(100);
  EXPECT_EQ(r.spe().mfc.outstanding, 16u);
  EXPECT_FALSE(r.idle());
  r.drain();
  EXPECT_EQ(r.ls(0x2000, 16384), data);
  r.dma(mfc::kPut, 0x2000, 0x20000, 16384);
  r.drain();
  EXPECT_EQ(r.peek(0x20000, 16384), data);
}

TEST(Dma, SmallSizesNeedNaturalAlignmentAndMatchingQuadwordOffsets) {
  for (const std::uint32_t size : {1u, 2u, 4u, 8u}) {
    Rig r;
    r.poke(0x1000 + size, pattern(size));
    r.dma(mfc::kGet, 0x300 + size, 0x1000 + size, size);
    r.drain();
    EXPECT_EQ(r.ls(0x300 + size, size), pattern(size));
    EXPECT_EQ(r.spe().mfc.fault, MfcFault::None);
  }
}

TEST(Dma, AlignmentAndSizeViolationsSuspendTheQueue) {
  struct Case {
    std::uint32_t op, lsa, ea, size;
  };
  for (const Case c : {Case{mfc::kGet, 0, 0x1000, 3}, {mfc::kGet, 0, 0x1000, 24},
                       {mfc::kGet, 0, 0x1000, 16400}, {mfc::kGet, 1, 0x1001, 2},
                       {mfc::kGet, 4, 0x1008, 4}, {mfc::kPut, 8, 0x1000, 16},
                       {mfc::kPut, 0, 0x1008, 16}, {mfc::kSndsig, 0, 0x1000, 8}}) {
    Rig r;
    r.dma(c.op, c.lsa, c.ea, c.size);
    r.dma(mfc::kGet, 0, 0x2000, 16);  // behind it
    r.steps(10);
    EXPECT_EQ(r.spe().mfc.fault, MfcFault::Alignment) << c.size << " " << c.lsa;
    EXPECT_TRUE(r.spe().mfc.queue_suspended);
    EXPECT_FALSE(r.spe().mfc.proxy_suspended);
    EXPECT_EQ(r.spe().mfc.queue.size(), 2u);
    EXPECT_EQ(r.count_events(EventKind::MfcFaulted), 1u);
    r.m.purge_mfc(0);
    r.dma(mfc::kGet, 0, 0x2000, 16);
    r.drain();
  }
}

TEST(Dma, InvalidCommandsAndUnmappedAddressesFault) {
  struct Case {
    std::uint32_t op, tag;
    std::uint64_t ea;
    MfcFault fault;
  };
  for (const Case c : {Case{0x23, 0, 0, MfcFault::InvalidCommand},
                       {0x8020, 0, 0, MfcFault::InvalidCommand},
                       {mfc::kGets, 0, 0, MfcFault::InvalidCommand},  // s on the SPU queue
                       {mfc::kGet, 32, 0, MfcFault::InvalidCommand},
                       {mfc::kGet, 0, 0x4000000, MfcFault::Storage}}) {
    Rig r;
    r.dma(c.op, 0, c.ea, 16, c.tag);
    r.steps(5);
    EXPECT_EQ(r.spe().mfc.fault, c.fault) << c.op;
  }
}

TEST(Dma, ZeroSizeCompletes) {
  Rig r;
  r.dma(mfc::kGet, 0, 0, 0);
  r.drain();
  EXPECT_EQ(r.spe().mfc.fault, MfcFault::None);
}

TEST(Dma, CommandChannelBlocksAtSixteenAndQvFiresWhenASlotFrees) {
  Rig r;
  for (unsigned i = 0; i < 16; ++i) r.dma(mfc::kGet, 0, 0, 16);
  EXPECT_EQ(r.cnt(21), 0u);
  EXPECT_EQ(r.wr(21, mfc::kGet), ChannelStatus::Blocked);
  EXPECT_EQ(r.spe().events.pending & 0x8, 0u);
  r.steps(1000);
  EXPECT_NE(r.spe().events.pending & 0x8, 0u);
  r.drain();
  EXPECT_EQ(r.cnt(21), 16u);
}

TEST(Dma, ReachesAnotherSpesLocalStoreAndSignals) {
  Rig r(3);
  r.ls_w(0x100, pattern(64), 0);
  r.dma(mfc::kPut, 0x100, r.m.ls_alias(2) + 0x4000, 64, 0, 0);
  r.drain(0);
  EXPECT_EQ(r.ls(0x4000, 64, 2), pattern(64));
  r.ls_w(0x20C, be32({0xCAFE}), 0);
  r.dma(mfc::kSndsig, 0x20C, r.m.ls_alias(1) + 0x40000 + 0x1400C, 4, 0, 0);
  r.drain(0);
  EXPECT_EQ(r.rd(3, 1), 0xCAFEu);
  EXPECT_NE(r.spe(1).events.pending & 0x200, 0u);
}

namespace {

// A long command, then `second` and a short plain one, all in tag 5.
std::vector<std::uint64_t> order_of(std::uint32_t second, std::uint32_t second_tag = 5) {
  Rig r;
  r.dma(mfc::kGet, 0, 0x1000, 1024, 5);  // id 1
  if (second == mfc::kBarrier)
    r.dma(second, 0, 0, 0, second_tag);  // id 2
  else
    r.dma(second, 0x800, 0x2000, 16, second_tag);
  r.dma(mfc::kGet, 0x900, 0x3000, 16, 5);  // id 3
  r.drain();
  return r.completions();
}

}  // namespace

TEST(Ordering, FenceHoldsOnlyItself) {
  EXPECT_EQ(order_of(mfc::kGet), (std::vector<std::uint64_t>{2, 3, 1}));
  EXPECT_EQ(order_of(mfc::kGetf), (std::vector<std::uint64_t>{3, 1, 2}));
}

TEST(Ordering, TagBarrierAlsoHoldsLaterCommands) {
  const auto order = order_of(mfc::kGetb);
  ASSERT_EQ(order.size(), 3u);
  EXPECT_EQ(order.front(), 1u);
  for (const std::uint32_t op : {mfc::kSync, mfc::kEieio}) {
    Rig r;
    r.dma(mfc::kGet, 0, 0x1000, 1024, 5);
    r.dma(op, 0, 0, 0, 5);
    r.dma(mfc::kGet, 0x900, 0x3000, 16, 5);
    r.drain();
    EXPECT_EQ(r.completions(), (std::vector<std::uint64_t>{1, 2, 3}));
  }
}

TEST(Ordering, ModifiersDoNotCrossTagsButTheBarrierCommandDoes) {
  EXPECT_EQ(order_of(mfc::kGetb, 6), (std::vector<std::uint64_t>{2, 3, 1}));
  EXPECT_EQ(order_of(mfc::kBarrier, 6), (std::vector<std::uint64_t>{1, 2, 3}));
}

TEST(TagStatus, ImmediateAnyAndAll) {
  Rig r;
  EXPECT_TRUE(r.blocks(24));  // no update requested: a deadlock on hardware
  r.dma(mfc::kGet, 0, 0, 16, 1);
  r.dma(mfc::kGet, 0x400, 0x400, 1024, 2);
  r.wr(22, 0x6);
  EXPECT_EQ(r.rd(12), 0x6u);
  r.wr(23, 0);
  EXPECT_EQ(r.rd(24), 0u);
  EXPECT_NE(r.spe().events.pending & 1, 0u);  // Tg
  r.wr(23, 1);                                // any
  EXPECT_EQ(r.cnt(24), 0u);
  // The 16-byte get is back after one memory access; the 1 KB one is not.
  r.steps(640);
  EXPECT_EQ(r.rd(24), 0x2u);
  r.wr(23, 2);  // all
  EXPECT_EQ(r.cnt(24), 0u);
  r.drain();
  EXPECT_EQ(r.rd(24), 0x6u);
  r.wr(23, 2);  // already satisfied
  EXPECT_EQ(r.rd(24), 0x6u);
  EXPECT_TRUE(r.blocks(24));
}

TEST(List, WalksElementsFromLocalStore) {
  Rig r;
  const auto data = pattern(0x400);
  r.poke(0x1000, data);
  // 32 bytes, a 4-byte element, an empty one, then 16 bytes.
  r.ls_w(0x80, be32({32, 0x1000, 4, 0x1104, 0, 0x1200, 16, 0x1300}));
  r.dma(mfc::kGetl, 0x4000, 0x80, 32);
  r.drain();
  EXPECT_EQ(r.spe().mfc.fault, MfcFault::None);
  EXPECT_EQ(r.ls(0x4000, 32), std::vector<std::uint8_t>(data.begin(), data.begin() + 32));
  // The short element lands at the effective address's offset in the next
  // quadword; the following one starts on the quadword after that.
  EXPECT_EQ(r.ls(0x4024, 4),
            std::vector<std::uint8_t>(data.begin() + 0x104, data.begin() + 0x108));
  EXPECT_EQ(r.ls(0x4030, 16),
            std::vector<std::uint8_t>(data.begin() + 0x300, data.begin() + 0x310));
}

TEST(List, SharesEahAndPutsToAnotherSpe) {
  Rig r(2);
  const std::uint64_t target = r.m.ls_alias(1);
  r.ls_w(0x1000, pattern(32));
  r.ls_w(0x80, be32({16, static_cast<std::uint32_t>(target) + 0x200, 16,
                     static_cast<std::uint32_t>(target) + 0x100}));
  r.dma(mfc::kPutl, 0x1000, (target >> 32 << 32) | 0x80, 16);
  r.drain();
  const auto d = pattern(32);
  EXPECT_EQ(r.ls(0x200, 16, 1), std::vector<std::uint8_t>(d.begin(), d.begin() + 16));
  EXPECT_EQ(r.ls(0x100, 16, 1), std::vector<std::uint8_t>(d.begin() + 16, d.end()));
}

TEST(List, StallAndNotifyPausesUntilAcknowledged) {
  Rig r;
  r.poke(0x1000, pattern(48));
  r.ls_w(0x80, be32({0x80000010, 0x1000, 16, 0x1010, 0x80000010, 0x1020}));
  r.dma(mfc::kGetl, 0x4000, 0x80, 24, 9);
  r.dma(mfc::kGetf, 0x5000, 0x1000, 16, 9);
  r.steps(3000);
  EXPECT_EQ(r.spe().mfc.queue.size(), 2u);
  EXPECT_EQ(r.ls(0x4010, 16), std::vector<std::uint8_t>(16));
  EXPECT_NE(r.spe().events.pending & 0x2, 0u);  // Sn
  EXPECT_EQ(r.rd(25), 1u << 9);
  EXPECT_TRUE(r.blocks(25));
  r.wr(26, 8);  // not stalled: no effect
  r.steps(1000);
  EXPECT_EQ(r.spe().mfc.queue.size(), 2u);
  // Software may rewrite elements after the stall before resuming.
  r.ls_w(0x8C, be32({0x1020}));
  r.wr(26, 9);
  r.drain();
  const auto d = pattern(48);
  EXPECT_EQ(r.ls(0x4010, 16), std::vector<std::uint8_t>(d.begin() + 32, d.end()));
  // The flag on the last element is ignored.
  EXPECT_TRUE(r.blocks(25));
}

TEST(List, LimitsAreChecked) {
  struct Case {
    std::uint32_t la, size, head, leal;
  };
  for (const Case c : {Case{0x84, 8, 16, 0}, {0x80, 12, 16, 0}, {0x80, 16392, 16, 0},
                       {0x80, 8, 24, 0}, {0x80, 8, 0x00010000, 0}, {0x80, 8, 16, 8}}) {
    Rig r;
    r.ls_w(c.la, be32({c.head, c.leal}));
    r.dma(mfc::kGetl, 0, c.la, c.size);
    r.steps(5);
    EXPECT_EQ(r.spe().mfc.fault, MfcFault::Alignment) << c.la << " " << c.size << " " << c.head;
  }
  // 2,048 elements is the largest list.
  Rig r;
  for (std::uint32_t i = 0; i < 2048; ++i) r.ls_w(0x8000 + 8 * i, be32({16, 16 * i}));
  r.poke(0, pattern(32768));
  r.dma(mfc::kGetl, 0x10000, 0x8000, 16384);
  r.drain();
  EXPECT_EQ(r.ls(0x10000, 32768), pattern(32768));
}

TEST(Proxy, SequenceStatusAndTagQueries) {
  Rig r;
  EXPECT_EQ(r.ps(0x3104), 0x80000008u);
  r.poke(0x1000, pattern(256));
  r.ps_w(0x321C, 1u << 4);
  EXPECT_EQ(r.proxy(mfc::kGet, 0x200, 0x1000, 256, 4), 0u);
  EXPECT_EQ(r.ps(0x3104), 7u);
  r.ps_w(0x3204, 2);
  EXPECT_EQ(r.ps(0x322C), 0u);
  EXPECT_EQ(r.ps(0x3204), 2u);
  r.drain();
  EXPECT_EQ(r.ps(0x3204), 0u);
  EXPECT_EQ(r.ps(0x322C), 1u << 4);
  EXPECT_EQ(r.ls(0x200, 256), pattern(256));
  EXPECT_EQ(r.ps(0x3014), 1u);  // nothing staged
  r.ps_w(0x3004, 0);
  r.ps_w(0x3010, 16u << 16);  // EA skipped
  r.ps_w(0x3014, mfc::kGet);
  EXPECT_EQ(r.ps(0x3014), 1u);
  for (unsigned i = 0; i < 8; ++i) EXPECT_EQ(r.proxy(mfc::kGet, 0, 0, 16), 0u);
  EXPECT_EQ(r.proxy(mfc::kGet, 0, 0, 16), 2u);
  EXPECT_EQ(r.ps(0x3104), 0u);
}

TEST(Proxy, RejectsListsAndAtomicsAndSuspendsBothQueues) {
  for (const std::uint32_t op : {mfc::kGetl, mfc::kGetllar, mfc::kPutqlluc}) {
    Rig r;
    r.proxy(op, 0, 0, 16);
    r.steps(3);
    EXPECT_EQ(r.spe().mfc.fault, MfcFault::InvalidCommand) << op;
    EXPECT_TRUE(r.spe().mfc.queue_suspended);
    EXPECT_TRUE(r.spe().mfc.proxy_suspended);
  }
}

TEST(Proxy, StartModifierRunsTheSpuAfterTheData) {
  Rig r;
  r.proxy(mfc::kGet, 0x100, 0x1000, 16, 3);
  r.proxy(mfc::kGetfs, 0x200, 0x2000, 16, 3);
  r.steps(3);
  EXPECT_EQ(r.ps(0x4024), 0u);
  r.drain();
  EXPECT_EQ(r.ps(0x4024), 1u);
}

TEST(Atomic, LockLineSequence) {
  Rig r;
  r.poke(0x1000, pattern(128));
  EXPECT_TRUE(r.blocks(27));
  r.dma(mfc::kGetllar, 0x200, 0x1000, 128);
  EXPECT_EQ(r.cnt(21), 15u);  // uses a queue slot
  r.drain();
  EXPECT_EQ(r.rd(27), 4u);  // G
  EXPECT_EQ(r.ls(0x200, 128), pattern(128));
  r.ls_w(0x200, pattern(128, 9));
  r.dma(mfc::kPutllc, 0x200, 0x1000, 128);
  r.drain();
  EXPECT_EQ(r.rd(27), 0u);
  EXPECT_EQ(r.peek(0x1000, 128), pattern(128, 9));
  r.dma(mfc::kPutllc, 0x200, 0x1000, 128);  // reservation consumed
  r.drain();
  EXPECT_EQ(r.rd(27), 1u);
  r.dma(mfc::kPutlluc, 0x200, 0x1080, 128);
  r.drain();
  EXPECT_EQ(r.rd(27), 2u);  // U
  EXPECT_EQ(r.peek(0x1080, 128), pattern(128, 9));
  EXPECT_EQ(r.spe().events.pending & 0x400, 0u);  // no local action raises Lr
}

TEST(Atomic, LocalActionsDropTheReservationWithoutLr) {
  Rig r;
  r.dma(mfc::kGetllar, 0, 0x1000, 128);
  r.drain();
  r.rd(27);
  r.dma(mfc::kGetllar, 0, 0x2000, 128);
  r.drain();
  EXPECT_EQ(r.spe().reservation.ea, 0x2000u);
  r.dma(mfc::kPut, 0, 0x2010, 16);
  r.drain();
  EXPECT_FALSE(r.spe().reservation.valid);
  EXPECT_EQ(r.spe().events.pending & 0x400, 0u);
}

TEST(Atomic, ContendingSpesOnlyOneStoreSucceeds) {
  Rig r(4);
  for (unsigned i = 0; i < 4; ++i) r.dma(mfc::kGetllar, 0, 0x1000, 128, 0, i);
  for (unsigned i = 0; i < 4; ++i) r.drain(i);
  for (unsigned i = 0; i < 4; ++i) {
    EXPECT_EQ(r.rd(27, i), 4u);
    r.ls_w(0, std::vector<std::uint8_t>(128, static_cast<std::uint8_t>(i + 1)), i);
    r.dma(mfc::kPutllc, 0, 0x1000, 128, 0, i);
  }
  for (unsigned i = 0; i < 4; ++i) r.drain(i);
  for (unsigned i = 0; i < 4; ++i) {
    EXPECT_EQ(r.rd(27, i), i == 0 ? 0u : 1u) << i;
    EXPECT_EQ(r.spe(i).events.pending & 0x400, i == 0 ? 0u : 0x400u) << i;
  }
  EXPECT_EQ(r.peek(0x1000, 128), std::vector<std::uint8_t>(128, 1));
}

TEST(Atomic, AnyOutsideWriteToTheLineRaisesLr) {
  for (const unsigned source : {0u, 1u, 2u}) {
    Rig r(2);
    r.dma(mfc::kGetllar, 0, 0x1000, 128, 0, 0);
    r.drain(0);
    r.wr(1, 0x400, 0);
    if (source == 0) r.poke(0x107F, {1});                         // the PPE
    if (source == 1) r.dma(mfc::kPut, 0, 0x1040, 16, 0, 1);       // a DMA put
    if (source == 2) r.dma(mfc::kPutqlluc, 0, 0x1000, 128, 0, 1);  // queued unlock
    r.drain(1);
    EXPECT_FALSE(r.spe(0).reservation.valid) << source;
    EXPECT_EQ(r.rd(0, 0), 0x400u);
  }
  Rig r;
  r.dma(mfc::kGetllar, 0, 0x1000, 128);
  r.drain();
  r.poke(0x1080, {1});  // the next line
  EXPECT_TRUE(r.spe().reservation.valid);
}

TEST(Atomic, QueuedUnlockHasAnImpliedFenceAndNoAtomicStatus) {
  Rig r;
  r.dma(mfc::kGet, 0, 0x4000, 1024, 3);
  r.dma(mfc::kPutqlluc, 0, 0x1000, 128, 3);
  r.drain();
  EXPECT_EQ(r.completions(), (std::vector<std::uint64_t>{1, 2}));
  EXPECT_EQ(r.cnt(27), 0u);
}

TEST(Atomic, ASecondImmediateCommandWhileOneIsPendingIsAnError) {
  Rig r;
  r.dma(mfc::kGetllar, 0, 0x1000, 128);
  r.dma(mfc::kGetllar, 0, 0x2000, 128);
  EXPECT_EQ(r.spe().mfc.fault, MfcFault::AtomicPending);
}
