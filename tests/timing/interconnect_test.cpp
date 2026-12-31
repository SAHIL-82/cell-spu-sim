// The EIB, the MIC and 1-8 SPEs on one clock (spec: project specification
// "Element Interconnect Bus" and "Local Store"; ref: eib_ring.tsv).
#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <string>

#include "references/tsv.hpp"
#include "support/clock_rig.hpp"

using namespace spu;
using namespace spu::test;
using enum spu::Opcode;

namespace {

// Ring position of every element, from the reference table.
std::map<std::string, unsigned> ring_positions() {
  std::map<std::string, unsigned> out;
  for (const Row& r : read_tsv("eib_ring.tsv"))
    out[r.at("element")] = static_cast<unsigned>(num(r.at("unit_id")));
  return out;
}
unsigned position(unsigned spe) { return ring_positions().at("SPE" + std::to_string(spe)); }
unsigned distance(unsigned a, unsigned b) {
  const unsigned d = (b + 12 - a) % 12;
  return std::min(d, (12 - d) % 12);
}

std::vector<CycleEvent> events(const Rig& r, EventKind kind) {
  std::vector<CycleEvent> out;
  for (const CycleEvent& e : r.log.events)
    if (e.kind == kind) out.push_back(e);
  return out;
}

void drain_all(Rig& r) {
  for (unsigned i = 0; i < r.m.spe_count(); ++i) r.drain(i);
}

// Cycles at which DMA took SPE `spe`'s Local Store.
std::vector<std::uint64_t> dma_port(const Rig& r, unsigned spe) {
  std::vector<std::uint64_t> out;
  for (const CycleEvent& e : r.log.events)
    if (e.kind == EventKind::LsGrant && e.spe == spe &&
        e.args[0] == static_cast<std::uint64_t>(LsClient::Dma))
      out.push_back(e.cycle);
  return out;
}

// The most claims in any window of `width` cycles.
std::size_t busiest(const std::vector<std::uint64_t>& at, std::uint64_t width) {
  std::size_t best = 0;
  for (std::size_t i = 0, j = 0; i < at.size(); ++i) {
    while (at[i] - at[j] >= width) ++j;
    best = std::max(best, i - j + 1);
  }
  return best;
}

// Every ring rule, replayed from the grant events. Returns the most flows seen
// on one ring at once.
unsigned check_rings(const Rig& r) {
  struct Flow {
    std::uint64_t from, to;
    unsigned links;
  };
  std::array<std::vector<Flow>, 4> rings;
  unsigned most = 0;
  for (const CycleEvent& e : events(r, EventKind::EibGrant)) {
    const auto ring = static_cast<unsigned>(e.args[0]);
    const auto src = static_cast<unsigned>(e.args[1] & 0xFF);
    const auto dst = static_cast<unsigned>(e.args[1] >> 8);
    const auto hops = static_cast<unsigned>(e.args[2]);
    EXPECT_EQ(e.cycle % 2, 0u);  // the ring clock is half the core clock
    EXPECT_EQ(hops, distance(src, dst));
    EXPECT_LE(hops, 6u);
    EXPECT_EQ((ring < 2 ? src + hops : src + 12 - hops) % 12, dst);
    unsigned links = 0;
    for (unsigned k = 0; k < hops; ++k)
      links |= 1u << (ring < 2 ? (src + k) % 12 : (src + 11 - k) % 12);
    unsigned active = 1;
    for (const Flow& f : rings[ring]) {
      if (f.from + 6 > e.cycle) ADD_FAILURE() << "two starts within 3 EIB cycles";
      if (f.to <= e.cycle) continue;
      ++active;
      EXPECT_EQ(f.links & links, 0u) << "overlapping flows at cycle " << e.cycle;
    }
    EXPECT_LE(active, 3u);
    most = std::max(most, active);
    rings[ring].push_back({e.cycle, e.cycle + 16 + 2 * hops, links});
  }
  return most;
}

// A put of `commands` x 16 KB from LS 0x10000 to another SPE's LS.
void stream(Rig& r, unsigned from, unsigned to, std::uint32_t op, unsigned commands,
            std::uint32_t lsa, std::uint32_t remote) {
  for (unsigned k = 0; k < commands; ++k)
    r.dma(op, lsa, r.m.ls_alias(to) + remote, 16 * 1024, k, from);
}

}  // namespace

TEST(Eib, ElementPositionsMatchTheReferenceTable) {
  const auto at = ring_positions();
  for (unsigned i = 0; i < 8; ++i)
    EXPECT_EQ(timing::kSpeElement[i], at.at("SPE" + std::to_string(i)));
  EXPECT_EQ(timing::kMicElement, at.at("MIC"));
  EXPECT_EQ(timing::kPpeElement, at.at("PPE"));
}

// spec: about 80 cycles, plus one ring (EIB) cycle per additional hop.
TEST(Eib, UncontendedLatencyIsEightyCyclesPlusTwoPerExtraHop) {
  for (unsigned to = 1; to < 8; ++to) {
    Rig r(8);
    r.dma(mfc::kPut, 0, r.m.ls_alias(to), 128);
    r.drain();
    const auto command = events(r, EventKind::EibCommand);
    const auto done = events(r, EventKind::EibDelivered);
    ASSERT_EQ(command.size(), 1u);
    ASSERT_EQ(done.size(), 1u);
    const unsigned hops = distance(position(0), position(to));
    EXPECT_EQ(done[0].cycle - command[0].cycle, 80u + 2 * (hops - 1)) << to;
    EXPECT_EQ(events(r, EventKind::EibHop).size(), hops);
  }
}

TEST(Eib, EveryPairTakesTheShortWayRound) {
  Rig r(8);
  for (unsigned a = 0; a < 8; ++a) r.ls_w(0x1000, pattern(128, a), a);
  for (unsigned a = 0; a < 8; ++a)
    for (unsigned b = 0; b < 8; ++b)
      if (a != b) r.dma(mfc::kPut, 0x1000, r.m.ls_alias(b) + 0x2000 + 128 * a, 128, 0, a);
  drain_all(r);
  EXPECT_EQ(events(r, EventKind::EibGrant).size(), 56u);
  check_rings(r);
  for (unsigned a = 0; a < 8; ++a)
    for (unsigned b = 0; b < 8; ++b)
      if (a != b) {
        EXPECT_EQ(r.ls(0x2000 + 128 * a, 128, b), pattern(128, a));
      }
}

TEST(Eib, ThreeFlowsShareARingAndTheCommandBusCapsTheAggregate) {
  Rig r(8);
  // Every SPE streams to a ring neighbour: 8 flows of at most one hop each way.
  const std::array<unsigned, 8> next{2, 3, 4, 5, 6, 7, 0, 1};
  for (unsigned i = 0; i < 8; ++i) stream(r, i, next[i], mfc::kPut, 4, 0x10000, 0x20000);
  drain_all(r);
  EXPECT_EQ(check_rings(r), 3u);
  // spec: 204.8 GB/s is one 128-byte command per ring cycle.
  std::uint64_t last = ~0ull;
  for (const CycleEvent& e : events(r, EventKind::EibCommand)) {
    EXPECT_NE(e.cycle / 2, last);
    last = e.cycle / 2;
  }
  const auto done = events(r, EventKind::EibDelivered);
  ASSERT_EQ(done.size(), 8u * 512);
  EXPECT_GE(done.back().cycle - done.front().cycle, 2 * (done.size() - 64));
}

TEST(Eib, MemoryControllerDataWinsArbitrationOverAnOlderSpePacket) {
  std::array<SPEState, 3> spes{};
  std::vector<std::uint8_t> ram(4096);
  EventRecorder log;
  CycleEventStream stream_;
  stream_.add_observer(log);
  System system{spes, ram, &stream_, {}, nullptr};
  InterconnectState state;
  // Both bound for SPE0: from SPE2 (older) and from memory.
  for (const std::uint64_t ea : {system.ls_alias(2), std::uint64_t{0}}) {
    BusRequest q;
    q.op = BusOp::Get;
    q.spe = 0;
    q.ea = ea;
    q.bytes = 128;
    spes[0].mfc.outstanding++;
    interconnect_send(state, system, q, {});
  }
  for (Packet& p : state.packets) p.stage = PacketStage::RingWait;
  state.packets[1].since = 1;
  std::array<MfcLsAccess, kMaxSpes> ls{};
  interconnect_cycle(state, system, {2, {}}, ls);
  EXPECT_EQ(state.packets[0].stage, PacketStage::RingWait);
  EXPECT_EQ(state.packets[1].stage, PacketStage::Ring);
  bool throttled = false;
  for (const CycleEvent& e : log.events)
    throttled = throttled || (e.kind == EventKind::EibDeny &&
                              e.args[0] == static_cast<std::uint64_t>(EibBlock::OffRamp));
  EXPECT_TRUE(throttled);
}

// spec: unidirectional DMA streaming takes at most 1 LS cycle in 16,
// bidirectional at most 1 in 8, and instruction fetch keeps going.
TEST(LsPort, StreamingDmaTakesOneCycleInSixteenOrEight) {
  for (const bool both : {false, true}) {
    Rig r(2);
    stream(r, 0, 1, mfc::kPut, 4, 0x10000, 0x20000);
    if (both) stream(r, 0, 1, mfc::kGet, 4, 0x30000, 0x30000);
    // SPE 0 runs straight-line code while its DMA streams.
    for (std::uint32_t a = 0; a < 0x8000; a += 8) {
      put_word(r.spe(), a, nop());
      put_word(r.spe(), a + 4, lnop());
    }
    r.m.start(0);
    r.steps(12000);
    ASSERT_TRUE(r.idle());
    for (const unsigned spe : {0u, 1u}) {
      const auto at = dma_port(r, spe);
      ASSERT_EQ(at.size(), both ? 1024u : 512u);
      EXPECT_EQ(busiest(at, 8), 1u) << spe;
      EXPECT_EQ(busiest(at, 16), both ? 2u : 1u) << spe;
      // And the stream really runs at that rate.
      const std::uint64_t per = both ? 8 : 16;
      EXPECT_LT(at.back() - at.front(), per * at.size() + 400) << spe;
    }
    std::size_t fetches = 0, starved = 0;
    bool started = false;
    for (const CycleEvent& e : r.log.events) {
      if (e.spe != 0) continue;
      started = started || e.kind == EventKind::Issue;
      fetches += e.kind == EventKind::LsGrant &&
                 e.args[0] == static_cast<std::uint64_t>(LsClient::InlineFetch);
      starved += started && e.kind == EventKind::Stall &&
                 e.args[0] == static_cast<std::uint64_t>(StallReason::IlbEmpty);
    }
    EXPECT_GT(fetches, 50u);
    EXPECT_EQ(starved, 0u);
  }
}

// spec: 25.6 GB/s for all of memory traffic: 128 bytes per 16 cycles.
TEST(Mic, EightSpesAndThePpeShareTheBandwidthCeiling) {
  Rig r(8);
  for (unsigned i = 0; i < 8; ++i)
    r.dma(i % 2 != 0 ? mfc::kPut : mfc::kGet, 0, 0x4000 * i, 16 * 1024, 0, i);
  r.steps(100);
  ASSERT_TRUE(r.m.ppe_put(0x40000, pattern(128, 3)));
  drain_all(r);
  r.steps(2000);
  EXPECT_EQ(r.m.interconnect().ppe_outstanding, 0u);
  EXPECT_EQ(r.peek(0x40000, 128), pattern(128, 3));
  const auto grants = events(r, EventKind::MicGrant);
  ASSERT_EQ(grants.size(), 1025u);
  for (std::size_t i = 1; i < grants.size(); ++i)
    EXPECT_GE(grants[i].cycle - grants[i - 1].cycle, 16u);
  // Saturated: the ceiling is reached, not just respected.
  EXPECT_LT(grants.back().cycle - grants.front().cycle, 1024u * 16 + 1000);
  EXPECT_FALSE(events(r, EventKind::MicWait).empty());
}

TEST(Mic, LatencyIsConfigurableWithinTheSpecRange) {
  for (const unsigned latency : {499u, 1001u}) {
    MachineConfig c;
    c.interconnect.dram_latency = latency;
    EXPECT_FALSE(Machine::create(c).has_value());
  }
  std::array<std::uint64_t, 2> took{};
  for (unsigned k = 0; k < 2; ++k) {
    MachineConfig c;
    c.interconnect.dram_latency = k == 0 ? 500 : 1000;
    Rig r(1, c);
    r.dma(mfc::kGet, 0, 0x1000, 128);
    r.drain();
    took[k] = events(r, EventKind::EibDelivered).at(0).cycle -
              events(r, EventKind::EibCommand).at(0).cycle;
    const auto start = events(r, EventKind::MicGrant).at(0).cycle;
    EXPECT_EQ(events(r, EventKind::MicDone).at(0).cycle - start, k == 0 ? 500u : 1000u);
  }
  EXPECT_EQ(took[1] - took[0], 500u);
}

TEST(MultiSpe, GetsFromAnotherLocalStoreAndPpeWritesCrossTheBus) {
  Rig r(8);
  r.ls_w(0x100, pattern(256, 5), 7);
  r.dma(mfc::kGet, 0x200, r.m.ls_alias(7) + 0x100, 256, 0, 0);
  ASSERT_TRUE(r.m.ppe_put(r.m.ls_alias(3) + 0x80, pattern(16, 6)));
  EXPECT_FALSE(r.m.ppe_put(0x7C, pattern(16)));  // crosses a line
  drain_all(r);
  r.steps(200);
  EXPECT_EQ(r.ls(0x200, 256, 0), pattern(256, 5));
  EXPECT_EQ(r.ls(0x80, 16, 3), pattern(16, 6));
  EXPECT_EQ(dma_port(r, 3).size(), 1u);
}

TEST(MultiSpe, PurgeDropsThePacketsInFlight) {
  Rig r;
  r.poke(0x1000, pattern(1024));
  r.dma(mfc::kGet, 0, 0x1000, 1024);
  r.steps(100);
  r.m.purge_mfc(0);
  r.steps(2000);
  EXPECT_TRUE(r.m.interconnect().packets.empty());
  EXPECT_EQ(r.spe().mfc.outstanding, 0u);
  EXPECT_EQ(r.ls(0, 1024), std::vector<std::uint8_t>(1024));
}

TEST(MultiSpe, MultisourceSyncWaitsForTransfersAlreadyComingIn) {
  Rig r(2);
  r.dma(mfc::kPut, 0, r.m.ls_alias(0), 128, 0, 1);
  r.steps(4);
  r.wr(9, 0, 0);
  r.steps(4);
  EXPECT_EQ(r.cnt(9, 0), 0u);
  r.drain(1);
  r.steps(1);
  EXPECT_EQ(r.cnt(9, 0), 1u);
}

namespace {

constexpr std::uint32_t kBuffer = 0x1000, kLock = 0x2000, kRounds = 4;

// Each SPE adds 1 to a shared counter kRounds times with getllar/putllc.
void load_counter_program(Machine& m) {
  const std::vector<std::uint32_t> program{
      enc::rr(i_wrch, 3, 16),  enc::rr(i_wrch, 4, 18),
      enc::rr(i_wrch, 5, 21),  enc::rr(i_rdch, 7, 27),
      enc::ri16(i_lqa, 8, kBuffer / 4), enc::ri10(i_ai, 8, 8, 1),
      enc::ri16(i_stqa, 8, kBuffer / 4), enc::rr(i_wrch, 3, 16),
      enc::rr(i_wrch, 4, 18),  enc::rr(i_wrch, 6, 21),
      enc::rr(i_rdch, 7, 27),  enc::ri16(i_brnz, 7, -11),
      enc::ri10(i_ai, 9, 9, -1), enc::ri16(i_brnz, 9, -13),
      stop()};
  for (unsigned i = 0; i < m.spe_count(); ++i) {
    SPEState& spe = m.spe(i);
    for (std::size_t w = 0; w < program.size(); ++w)
      put_word(spe, static_cast<std::uint32_t>(4 * w), program[w]);
    spe.gpr[3] = splat32(kBuffer);
    spe.gpr[4] = splat32(kLock);
    spe.gpr[5] = splat32(mfc::kGetllar);
    spe.gpr[6] = splat32(mfc::kPutllc);
    spe.gpr[9] = splat32(kRounds);
    m.start(i);
  }
}

std::uint64_t run_all(Machine& m) {
  const auto running = [&] {
    for (unsigned i = 0; i < m.spe_count(); ++i)
      if ((m.spe(i).status & status::kRunning) != 0 || !m.pipeline(i).inflight.empty())
        return true;
    return false;
  };
  for (unsigned k = 0; k < 400000 && running(); ++k) m.step_cycle();
  EXPECT_FALSE(running());
  return m.cycle();
}

}  // namespace

TEST(MultiSpe, ContendedAtomicCounterIsExactForOneToEightSpes) {
  for (unsigned n = 1; n <= 8; ++n) {
    Rig r(n);
    load_counter_program(r.m);
    run_all(r.m);
    EXPECT_EQ(r.peek(kLock, 4), be32({n * kRounds})) << n;
    const auto snoops = events(r, EventKind::SnoopInvalidate);
    EXPECT_EQ(snoops.empty(), n == 1) << n;
    for (const CycleEvent& e : snoops) {
      EXPECT_EQ(e.args[0], kLock);
      EXPECT_NE(e.args[1], e.spe);  // another SPE's write
      EXPECT_NE(r.spe(e.spe).events.pending & 0x400, 0u);  // Lr
    }
  }
}

TEST(MultiSpe, RepeatRunsGiveIdenticalTracesAndObservationChangesNothing) {
  const auto workload = [](Machine& m) {
    load_counter_program(m);
    // Background DMA on top of the atomics.
    for (unsigned i = 0; i < m.spe_count(); ++i) {
      ChannelUnit u;
      SPEState& spe = m.spe(i);
      const std::array<std::uint32_t, 5> values{
          0x10000, 0, static_cast<std::uint32_t>(m.ls_alias((i + 3) % 8) + 0x20000), 4096, 1};
      for (unsigned c = 0; c < 5; ++c) u.write(spe, 16 + c, values[c]);
      spe.mfc.staged.eah = static_cast<std::uint32_t>(m.ls_alias(0) >> 32);
      u.write(spe, 21, mfc::kPut);
    }
    return run_all(m);
  };
  Rig a(8), b(8);
  Machine quiet = Rig::make(8, {});
  const std::uint64_t cycles = workload(a.m);
  EXPECT_EQ(workload(b.m), cycles);
  EXPECT_EQ(workload(quiet), cycles);
  EXPECT_EQ(a.log.events, b.log.events);
  EXPECT_EQ(a.m.snapshot(), b.m.snapshot());
  EXPECT_EQ(a.m.snapshot(), quiet.snapshot());
}
