// The single-ported Local Store: its pipelines, the three priority levels,
// instruction starvation and hbrp (spec: project specification "256 KB Local
// Store"; ref: Handbook 3.1.1.3 and B.1.4).
#include <gtest/gtest.h>

#include "support/clock_rig.hpp"

using namespace spu;
using namespace spu::test;
using enum spu::Opcode;

namespace {

constexpr auto kDma = static_cast<std::uint64_t>(LsClient::Dma);
constexpr auto kLoad = static_cast<std::uint64_t>(LsClient::Load);
constexpr auto kInline = static_cast<std::uint64_t>(LsClient::InlineFetch);
constexpr std::uint32_t kData = 0x8000;

std::uint32_t load(unsigned rt = 5) { return enc::ri16(i_lqa, rt, kData / 4); }
std::uint32_t hbrp() { return enc::with_flags(enc::lbti(i_hbr, 0, 0), kFlagP); }

// nop;lqa pairs, with an hbrp instead of the load every `every` pairs.
std::vector<std::uint32_t> loads(unsigned pairs, unsigned every = 0) {
  std::vector<std::uint32_t> program;
  for (unsigned i = 0; i < pairs; ++i)
    program.insert(program.end(),
                   {nop(), every != 0 && i % every == every - 1 ? hbrp() : load()});
  program.push_back(stop());
  return program;
}

std::vector<CycleEvent> of(const Clock& c, EventKind kind, std::uint64_t arg0) {
  std::vector<CycleEvent> out;
  for (const CycleEvent& e : c.log.events)
    if (e.kind == kind && e.args[0] == arg0) out.push_back(e);
  return out;
}

}  // namespace

TEST(LocalStorePipe, ReadsTakeSixStagesAndWritesFour) {
  Clock c;
  c.code(0, {nop(), load(), nop(), enc::ri16(i_stqa, 1, kData / 4), stop()});
  c.go();
  const auto stages = [&](LsClient client) {
    std::vector<std::pair<std::uint64_t, std::uint64_t>> out;  // cycle, stage
    for (const CycleEvent& e : of(c, EventKind::LsStage, static_cast<std::uint64_t>(client)))
      out.emplace_back(e.cycle, e.args[1]);
    return out;
  };
  const std::uint64_t l = c.at(4), s = c.at(12);
  EXPECT_EQ(stages(LsClient::Load),
            (std::vector<std::pair<std::uint64_t, std::uint64_t>>{
                {l, 1}, {l + 1, 2}, {l + 2, 3}, {l + 3, 4}, {l + 4, 5}, {l + 5, 6}}));
  EXPECT_EQ(stages(LsClient::Store),
            (std::vector<std::pair<std::uint64_t, std::uint64_t>>{
                {s, 1}, {s + 1, 2}, {s + 2, 3}, {s + 3, 4}}));
}

// spec: a quadword activates 4 of the 128 sub-arrays, a 128-byte access 16.
TEST(LocalStorePipe, TracksActivatedSubArrays) {
  Clock c;
  c.code(0, {nop(), load(), stop()});
  c.go();
  for (const CycleEvent& e : c.log.events) {
    if (e.kind != EventKind::LsGrant) continue;
    EXPECT_EQ(e.args[3] >> 8, e.args[2] == 16 ? 4u : 16u);
  }
  EXPECT_EQ(of(c, EventKind::LsGrant, kLoad).size(), 1u);
}

TEST(LocalStorePipe, StoreThenLoadSeesTheStoredData) {
  Clock c;
  c.spe().gpr[1] = splat32(0xABCD);
  c.code(0, {nop(), enc::ri16(i_stqa, 1, kData / 4), nop(), load(), stop()});
  c.go();
  EXPECT_EQ(c.spe().gpr[5], splat32(0xABCD));
}

TEST(Arbiter, ContinuousLoadsStarveInstructionFetch) {
  Clock c;
  c.code(0, loads(64));
  c.go();
  EXPECT_GT(c.stalls_after_start(StallReason::IlbEmpty), 0u);
  bool denied_by_load = false;
  for (const CycleEvent& e : of(c, EventKind::LsDeny, kInline))
    denied_by_load = denied_by_load || e.args[1] == kLoad;
  EXPECT_TRUE(denied_by_load);
}

TEST(Arbiter, HbrpLeavesRoomForThePrefetch) {
  Clock c;
  c.code(0, loads(64, 8));
  c.go();
  EXPECT_EQ(c.stalls_after_start(StallReason::IlbEmpty), 0u);
}

TEST(Arbiter, DmaBeatsLoadsAndFetches) {
  Clock c;
  c.code(0, loads(1024, 8));
  // Through the SPE's own alias, so the data crosses the LS port both ways.
  c.dma(mfc::kPut, 0x10000, c.m.ls_alias(0) + 0x20000, 16 * 1024);
  c.go();
  std::size_t loads_lost = 0, fetches_lost = 0;
  for (const CycleEvent& e : c.log.events) {
    if (e.kind != EventKind::LsDeny) continue;
    EXPECT_NE(e.args[0], kDma);  // priority 1 never loses
    loads_lost += e.args[0] == kLoad && e.args[1] == kDma;
    fetches_lost += e.args[0] == kInline && e.args[1] == kDma;
  }
  EXPECT_GT(loads_lost, 0u);
  EXPECT_GT(fetches_lost, 0u);
  EXPECT_GT(c.stalls(StallReason::LsBusy), 0u);
  // One grant per cycle, whoever wins.
  std::uint64_t last = ~0ull;
  for (const CycleEvent& e : c.log.events)
    if (e.kind == EventKind::LsGrant) {
      EXPECT_NE(e.cycle, last);
      last = e.cycle;
    }
}

// A DMA command must see the stores, and not overtake the loads, issued before
// the channel write that enqueues it.
TEST(ChannelOrdering, DmaSeesTheStoreJustAheadOfIt) {
  Clock c;
  c.spe().gpr[1] = splat32(0x1234);
  c.spe().gpr[2] = splat32(mfc::kPut);
  c.wr(16, kData);
  c.wr(18, 0x100);
  c.wr(19, 16);
  c.code(0, {nop(), enc::ri16(i_stqa, 1, kData / 4), nop(), enc::rr(i_wrch, 2, 21), stop()});
  c.go();
  c.drain();
  EXPECT_EQ(c.peek(0x100, 4), be32({0x1234}));
}

TEST(ChannelOrdering, DmaDoesNotOvertakeTheLoadJustAheadOfIt) {
  Clock c;
  c.spe().gpr[2] = splat32(mfc::kGet);
  c.poke(0x100, be32({7, 7, 7, 7}));
  c.wr(16, kData);
  c.wr(18, 0x100);
  c.wr(19, 16);
  c.code(0, {nop(), load(), nop(), enc::rr(i_wrch, 2, 21), stop()});
  c.go();
  c.drain();
  EXPECT_EQ(c.spe().gpr[5], Vec128{});
}
