// Whole kernels, loaded from ELF images and run on step_cycle(). Expected values
// are worked out here from the programs and the documented timing rules.
#include <gtest/gtest.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <iostream>

#include "e2e/kernels.hpp"
#include "spu/spu.hpp"

using namespace spu;
using namespace spu::test;

namespace {

struct Bench {
  Machine m;
  EventRecorder log;
  TimingCollector timing;

  Bench(unsigned spes, Profile profile)
      : m(Machine::create({profile, spes, {}, {}}).value()) {
    m.add_observer(log);
    m.add_observer(timing);
  }
  void load(const std::vector<std::uint8_t>& image) {
    for (unsigned i = 0; i < m.spe_count(); ++i) {
      ASSERT_EQ(m.load_elf(i, image), ElfError::Ok);
      m.start(i);
    }
  }
  bool busy() const {
    for (unsigned i = 0; i < m.spe_count(); ++i)
      if ((m.spe(i).status & status::kRunning) != 0 || !m.pipeline(i).inflight.empty())
        return true;
    return !m.interconnect().packets.empty();
  }
  void go(unsigned limit = 500000) {
    for (unsigned k = 0; k < limit && busy(); ++k) m.step_cycle();
    ASSERT_FALSE(busy());
    for (unsigned i = 0; i < m.spe_count(); ++i)
      ASSERT_NE(m.spe(i).status & status::kStoppedByStop, 0u) << i;
  }
  std::vector<std::uint64_t> issues(std::uint32_t pc) const {
    std::vector<std::uint64_t> out;
    for (const CycleEvent& e : log.events)
      if (e.kind == EventKind::Issue && e.pc == pc) out.push_back(e.cycle);
    return out;
  }
  void print(const char* title) const {
    std::cout << "--- " << title << " ---\n"
              << format_timing_report(timing, m.spe_count(), m.profile());
  }
};

// Every active cycle is accounted for exactly once.
void check_accounting(const SpeTiming& t) {
  std::uint64_t sum = t.single_cycles + t.dual_cycles;
  for (const std::uint64_t n : t.lost) sum += n;
  EXPECT_EQ(sum, t.cycles);
  std::uint64_t single = 0;
  for (const std::uint64_t n : t.single) single += n;
  EXPECT_EQ(single, t.single_cycles);
}

std::uint32_t float_bits(std::uint32_t integer) {
  return std::bit_cast<std::uint32_t>(static_cast<float>(integer));
}

}  // namespace

TEST(Microbench, DoubleBufferedDotProductOverlapsDmaWithCompute) {
  const DotKernel k = dot_kernel();
  Bench r(1, Profile::Cell);
  // Small integers: every product and partial sum is exact in single precision.
  constexpr std::uint32_t kCount = kChunks * kChunkBytes / 4;
  std::vector<std::uint32_t> a, b, c;
  std::array<std::uint32_t, 4> lanes{};
  for (std::uint32_t i = 0; i < kCount; ++i) {
    const std::uint32_t x = i % 7 + 1, y = i % 5 + 1;
    a.push_back(float_bits(x));
    b.push_back(float_bits(y));
    c.push_back(float_bits(x * y));
    lanes[i % 4] += x * y;
  }
  ASSERT_TRUE(r.m.write_storage(kEaA, be_bytes(a)));
  ASSERT_TRUE(r.m.write_storage(kEaB, be_bytes(b)));
  r.load(k.image);
  r.go();

  const std::uint32_t dot = lanes[0] + lanes[1] + lanes[2] + lanes[3];
  EXPECT_EQ(r.m.spe(0).ls.read_u32(kDotLsa), float_bits(dot));
  std::vector<std::uint8_t> out(kCount * 4);
  ASSERT_TRUE(r.m.read_storage(kEaC, out));
  EXPECT_EQ(out, be_bytes(c));

  const SpeTiming& t = r.timing.spe(0);
  check_accounting(t);
  EXPECT_GT(t.dual_cycles, 0u);
  // Overlap: each get of chunks 1..7 is in flight while the chunk before it is
  // computed, so fma instructions issue between its enqueue and completion.
  std::vector<std::pair<std::uint64_t, std::size_t>> gets;  // command id, fma seen
  std::size_t computed = 0;
  std::vector<std::size_t> open;
  for (const CycleEvent& e : r.log.events) {
    if (e.kind == EventKind::DmaState && (e.args[1] & 0xFFFF) == 0x40) {
      if (e.args[0] == static_cast<std::uint64_t>(DmaPhase::Enqueue)) {
        open.push_back(gets.size());
        gets.push_back({e.seq, 0});
      }
      if (e.args[0] == static_cast<std::uint64_t>(DmaPhase::Complete))
        std::erase_if(open, [&](std::size_t i) { return gets[i].first == e.seq; });
    }
    if (e.kind == EventKind::Issue && std::ranges::count(k.fma_pcs, e.pc) != 0) {
      ++computed;
      for (const std::size_t i : open) ++gets[i].second;
    }
  }
  EXPECT_EQ(computed, kChunks * kChunkBytes / 16);
  ASSERT_EQ(gets.size(), 2 * kChunks);
  for (std::size_t i = 2; i < gets.size(); ++i) EXPECT_GT(gets[i].second, 0u) << i;
  r.print("double-buffered DMA dot product");
}

// spec: a taken branch costs 0 extra cycles when hinted in time, 18 when not.
TEST(Microbench, HoistedHintRemovesTheEighteenCyclePenalty) {
  const LoopKernel plain = loop_kernel(false), hinted = loop_kernel(true);
  ASSERT_EQ(plain.loop, hinted.loop);
  ASSERT_EQ(plain.branch, hinted.branch);
  Bench a(1, Profile::Cell), b(1, Profile::Cell);
  a.load(plain.image);
  b.load(hinted.image);
  a.go();
  b.go();
  constexpr std::uint64_t kTaken = kHintIterations - 1;
  for (const Bench* r : {&a, &b}) {
    EXPECT_EQ(r->m.spe(0).gpr[4].preferred_u32(), kHintIterations);
    const auto branch = r->issues(plain.branch), top = r->issues(plain.loop);
    ASSERT_EQ(branch.size(), kHintIterations);
    ASSERT_EQ(top.size(), kHintIterations);
    // One cycle is the branch itself; the rest is its penalty.
    for (std::size_t i = 0; i < kTaken; ++i)
      EXPECT_EQ(top[i + 1] - branch[i], r == &a ? 19u : 1u) << i;
    check_accounting(r->timing.spe(0));
  }
  // The hint predicts taken, so the hinted loop pays once, on the way out.
  EXPECT_EQ(a.timing.spe(0).at(LostCycle::BranchMispredict), 18 * kTaken);
  EXPECT_EQ(b.timing.spe(0).at(LostCycle::BranchMispredict), 18u);
  EXPECT_EQ(a.timing.spe(0).at(LostCycle::HintStall), 0u);
  EXPECT_EQ(b.timing.spe(0).at(LostCycle::HintStall), 0u);
  EXPECT_EQ(a.timing.spe(0).retired, b.timing.spe(0).retired);
  EXPECT_EQ(a.m.cycle() - b.m.cycle(), 18 * (kTaken - 1));
  a.print("loop without a hint");
  b.print("loop with a hoisted hbrr");
}

// ref: Cell double precision issues one instruction per 7 cycles, PowerXCell 8i
// one per cycle. The results are the same.
TEST(Microbench, DoublePrecisionIsBitExactOnBothProfilesAndSevenTimesFaster) {
  const DpKernel k = dp_kernel();
  std::array<std::vector<std::uint8_t>, 2> results;
  std::array<std::uint64_t, 2> span{};
  for (unsigned p = 0; p < 2; ++p) {
    Bench r(1, p == 0 ? Profile::Cell : Profile::CellEdp);
    r.load(k.image);
    r.go();
    results[p].resize(16 * kDpAccumulators);
    r.m.spe(0).ls.read_bytes(kDpResult, results[p]);
    const auto first = r.issues(k.first_dfma), second = r.issues(k.first_dfma + 4);
    ASSERT_EQ(first.size(), kDpIterations);
    for (std::size_t i = 0; i < first.size(); ++i)
      EXPECT_EQ(second[i] - first[i], p == 0 ? 7u : 1u) << i;
    span[p] = first.back() - first.front();
    check_accounting(r.timing.spe(0));
    r.print(p == 0 ? "dfma loop, cell" : "dfma loop, celledp");
  }
  EXPECT_EQ(results[0], results[1]);
  // Host binary64 in round-to-nearest is the oracle for these finite values.
  std::vector<std::uint32_t> expected;
  for (unsigned n = 0; n < kDpAccumulators; ++n) {
    double lane0 = n, lane1 = -static_cast<double>(n);
    for (unsigned i = 0; i < kDpRounds * kDpIterations; ++i) {
      lane0 = std::fma(0.1, 3.0, lane0);
      lane1 = std::fma(1.5, 2.0, lane1);
    }
    for (const double v : {lane0, lane1}) {
      const auto bits = std::bit_cast<std::uint64_t>(v);
      expected.push_back(static_cast<std::uint32_t>(bits >> 32));
      expected.push_back(static_cast<std::uint32_t>(bits));
    }
  }
  EXPECT_EQ(results[0], be_bytes(expected));
  // 96 dfma per iteration: about 672 cycles against about 97.
  EXPECT_GT(span[0], span[1] * 13 / 2);
  EXPECT_LE(span[0], span[1] * 7);
}

TEST(Microbench, FourSpesContendOnALockLineAndReplayIdentically) {
  const auto image = counter_kernel();
  Bench a(4, Profile::Cell), b(4, Profile::Cell);
  for (Bench* r : {&a, &b}) {
    r->load(image);
    r->go();
  }
  std::vector<std::uint8_t> counter(4);
  ASSERT_TRUE(a.m.read_storage(kLockEa, counter));
  EXPECT_EQ(counter, be_bytes({4 * kLockRounds}));
  std::size_t snoops = 0;
  for (const CycleEvent& e : a.log.events) {
    if (e.kind != EventKind::SnoopInvalidate) continue;
    ++snoops;
    EXPECT_EQ(e.args[0], kLockEa);
    EXPECT_NE(e.args[1], e.spe);
  }
  EXPECT_GT(snoops, 0u);
  unsigned lost = 0;
  for (unsigned i = 0; i < 4; ++i) {
    lost += (a.m.spe(i).events.pending & event::kLr) != 0;
    check_accounting(a.timing.spe(i));
    EXPECT_EQ(a.timing.spe(i), b.timing.spe(i));
  }
  EXPECT_GT(lost, 0u);
  EXPECT_EQ(a.m.cycle(), b.m.cycle());
  EXPECT_EQ(a.log.events, b.log.events);
  EXPECT_EQ(a.m.snapshot(), b.m.snapshot());
  a.print("4 SPEs, getllar/putllc counter");
}
