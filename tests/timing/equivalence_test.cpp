// step_insn and step_cycle must reach the same architectural state through the
// same register and memory writes.
#include <gtest/gtest.h>

#include <random>

#include "support/clock_rig.hpp"

using namespace spu;
using namespace spu::test;
using enum spu::Opcode;

namespace {

constexpr std::uint32_t kData = 0x8000;

struct Program {
  std::vector<std::uint32_t> words;
  std::uint32_t seed = 1;
};

void setup(Clock& c, const Program& program) {
  c.code(0, program.words);
  std::mt19937 rng(program.seed);
  for (Vec128& g : c.spe().gpr)
    for (unsigned w = 0; w < 4; ++w) g.set_u32(w, static_cast<std::uint32_t>(rng()));
  for (std::uint32_t a = 0; a < 256; a += 16) {
    const auto v = static_cast<std::uint32_t>(rng());
    c.spe().ls.write_quad(kData + a, Vec128::from_words(v, ~v, v * 3, v * 7));
  }
}

// The architectural events of one kind, without their cycle numbers.
std::vector<CycleEvent> trace(const Clock& c, EventKind kind) {
  std::vector<CycleEvent> out;
  for (CycleEvent e : c.log.events)
    if (e.kind == kind) {
      e.cycle = 0;
      out.push_back(e);
    }
  return out;
}

void compare(const Program& program, Profile profile) {
  Clock functional(profile), clocked(profile);
  setup(functional, program);
  setup(clocked, program);
  functional.m.start(0);
  StepResult result = StepResult::Ok;
  for (unsigned i = 0; i < 100000 && result == StepResult::Ok; ++i)
    result = functional.m.step_insn(0);
  ASSERT_EQ(result, StepResult::Stopped);
  clocked.go(200000);
  // The decrementer counts clock cycles, which functional execution has none of.
  clocked.spe().decrementer.value = functional.spe().decrementer.value;
  EXPECT_EQ(clocked.spe(), functional.spe()) << "seed " << program.seed;
  for (const EventKind kind : {EventKind::RegWrite, EventKind::MemWrite, EventKind::MemRead,
                               EventKind::FpscrChange, EventKind::InsnExecute,
                               EventKind::ChannelWrite})
    EXPECT_EQ(trace(clocked, kind), trace(functional, kind))
        << "seed " << program.seed << " kind " << static_cast<int>(kind);
}

// Straight-line code over a few registers, so that hazards are everywhere.
Program random_program(std::uint32_t seed, Profile profile) {
  std::mt19937 rng(seed);
  const auto pick = [&](unsigned n) { return static_cast<unsigned>(rng() % n); };
  std::vector<spu::Opcode> pool;
  for (std::size_t i = 0; i < kOpcodeCount; ++i) {
    const auto op = static_cast<spu::Opcode>(i);
    const InsnInfo& info = insn_info(op);
    if (info.unit == Unit::BR || op == i_stop || op == i_stopd || op == i_rdch ||
        op == i_wrch || op == i_rchcnt || op == i_hbr || op == i_hbra || op == i_hbrr)
      continue;
    // Register- and PC-relative addresses could overwrite the code.
    if (info.unit == Unit::LS && op != i_lqa && op != i_stqa) continue;
    if (profile == Profile::Cell && info.cell_latency == kLatencyUnsupported) continue;
    pool.push_back(op);
  }
  Program program;
  program.seed = seed;
  for (int i = 0; i < 600; ++i) {
    // Loads and stores are rare in the pool; add some.
    const spu::Opcode op = pick(8) == 0 ? (pick(2) != 0 ? i_lqa : i_stqa)
                                        : pool[pick(static_cast<unsigned>(pool.size()))];
    const unsigned rt = pick(8), ra = pick(8), rb = pick(8), rc = pick(8);
    std::uint32_t word = 0;
    switch (insn_info(op).format) {
      case Format::RRR: word = enc::rrr(op, rt, ra, rb, rc); break;
      case Format::RR: word = enc::rr(op, rt, ra, rb); break;
      case Format::RI7: word = enc::ri7(op, rt, ra, static_cast<int>(pick(128))); break;
      case Format::RI8: word = enc::ri8(op, rt, ra, static_cast<int>(pick(256))); break;
      case Format::RI10: word = enc::ri10(op, rt, ra, static_cast<int>(pick(1024))); break;
      case Format::RI16:
        word = enc::ri16(op, rt, op == i_lqa || op == i_stqa
                                     ? static_cast<int>(kData / 4 + 4 * pick(16))
                                     : static_cast<int>(pick(65536)));
        break;
      case Format::RI18: word = enc::ri18(op, rt, static_cast<int>(pick(1u << 18))); break;
      case Format::LBT:
      case Format::LBTI: continue;
    }
    program.words.push_back(word);
  }
  program.words.push_back(stop());
  return program;
}

// A hinted loop with a call, a return, loads, stores, SP and DP floating point,
// FPSCR access and channels.
Program kernel() {
  constexpr int kLoop = 0x10, kBranch = 0x50, kCall = 0x14, kFunction = 0x84, kHint = 0x0C;
  std::vector<std::uint32_t> w{
      enc::ri16(i_il, 3, 12),  // 0x00 iterations
      enc::ri16(i_il, 4, 0),
      nop(),
      enc::lbt(i_hbrr, (kBranch - kHint) / 4, (kLoop - kHint) / 4),
      enc::ri16(i_lqa, 5, kData / 4),  // 0x10
      enc::ri16(i_brsl, 1, (kFunction - kCall) / 4),
      enc::rr(i_fm, 7, 5, 5),
      enc::ri16(i_stqa, 7, kData / 4 + 4),
      enc::rr(i_dfa, 8, 5, 7),  // 0x20
      lnop(),
      enc::rr(i_fscrrd, 9),
      enc::ri16(i_stqa, 9, kData / 4 + 8),
      enc::rr(i_a, 4, 4, 5),   // 0x30
      enc::rr(i_wrch, 4, 7),   // write the decrementer
      nop(),
      enc::rr(i_rchcnt, 10, 8),
      enc::ri10(i_ai, 3, 3, -1),  // 0x40
      lnop(),
      enc::rr(i_rdch, 11, 6),  // reserved channel
      lnop(),
      enc::ri16(i_brnz, 3, (kLoop - kBranch) / 4),
      stop()};
  while (w.size() < kFunction / 4) w.push_back(lnop());
  w.push_back(enc::rr(i_xor, 5, 5, 3));
  w.push_back(enc::rr(i_bi, 0, 1));
  return {w, 7};
}

}  // namespace

TEST(Equivalence, KernelOnBothProfiles) {
  for (const Profile profile : {Profile::Cell, Profile::CellEdp}) {
    SCOPED_TRACE(static_cast<int>(profile));
    compare(kernel(), profile);
  }
}

TEST(Equivalence, RandomStraightLinePrograms) {
  for (std::uint32_t seed = 1; seed <= 40; ++seed) {
    const Profile profile = seed % 2 != 0 ? Profile::Cell : Profile::CellEdp;
    compare(random_program(seed, profile), profile);
    if (HasFailure()) break;
  }
}

TEST(Equivalence, ObservationDoesNotChangeTheCycleCount) {
  const Program program = random_program(3, Profile::Cell);
  Clock observed;
  setup(observed, program);
  observed.go(200000);
  auto quiet = Machine::create({}).value();
  Clock source;
  setup(source, program);
  quiet.spe(0) = source.spe();
  quiet.start(0);
  for (std::uint64_t i = 0; i < observed.m.cycle(); ++i) quiet.step_cycle();
  EXPECT_EQ(quiet.snapshot(), observed.m.snapshot());
}

TEST(Equivalence, AHostStopAndRestartLosesNothing) {
  const Program program = random_program(5, Profile::Cell);
  Clock straight, paused;
  setup(straight, program);
  setup(paused, program);
  straight.go(200000);
  paused.m.start(0);
  paused.steps(60);
  paused.ps_w(0x401C, 0);  // stop request
  paused.resume();
  EXPECT_LT(paused.spe().instructions, straight.spe().instructions);
  EXPECT_EQ(paused.m.step_insn(0), StepResult::NotRunning);
  paused.ps_w(0x401C, 1);
  paused.resume(200000);
  paused.spe().control = straight.spe().control;  // the host's run requests
  EXPECT_EQ(paused.spe(), straight.spe());
}

TEST(Equivalence, SingleStepStopsAfterEachInstruction) {
  Clock c;
  c.code(0, {enc::ri16(i_il, 5, 1), enc::ri7(i_rotqbyi, 6, 5, 0), stop()});
  c.spe().control.priv_cntl = 1;
  c.go();
  EXPECT_EQ(c.spe().instructions, 1u);
  EXPECT_EQ(c.spe().pc, 4u);
  c.go();
  EXPECT_EQ(c.spe().instructions, 2u);
}

// SPU_RunCntl = 0 takes effect once the pipes have drained; until then the SPU
// reads as running and SPU_NPC cannot be written.
TEST(HostControl, StopCompletesAfterTheDrainAndNpcThenSticks) {
  Clock c;
  c.code(0, std::vector<std::uint32_t>(64, enc::ri10(i_ai, 5, 5, 1)));
  c.code(0x400, {enc::ri16(i_il, 9, 3), stop()});
  c.m.start(0);
  c.steps(25);
  ASSERT_FALSE(c.m.pipeline(0).inflight.empty());
  c.ps_w(0x401C, 0);
  EXPECT_EQ(c.ps(0x4024) & 1u, 1u);
  c.resume();
  EXPECT_EQ(c.spe().pc, 4 * c.spe().instructions);
  c.ps_w(0x4034, 0x400);
  c.ps_w(0x401C, 1);
  c.resume();
  EXPECT_EQ(c.spe().gpr[9], splat32(3));
}

TEST(HostControl, NewNpcIsUsedAfterStoppingABlockedSpu) {
  Clock c;
  c.code(0, {nop(), enc::rr(i_rdch, 5, 29)});
  c.code(0x400, {enc::ri16(i_il, 9, 3), stop()});
  c.m.start(0);
  c.steps(40);
  c.ps_w(0x401C, 0);
  c.steps(1);  // the stop completes on the clock
  EXPECT_EQ(c.ps(0x4024) & 1u, 0u);
  c.ps_w(0x4034, 0x400);
  c.ps_w(0x401C, 1);
  c.resume();
  EXPECT_EQ(c.spe().gpr[9], splat32(3));
}

TEST(HostControl, ClearingSingleStepInFlightDoesNotHang) {
  Clock c;
  c.code(0, {enc::ri16(i_il, 5, 1), lnop(), enc::ri16(i_il, 6, 2), stop()});
  c.spe().control.priv_cntl = 1;
  c.m.start(0);
  c.steps(17);
  ASSERT_FALSE(c.m.pipeline(0).inflight.empty());
  c.spe().control.priv_cntl = 0;
  c.resume(200);
  EXPECT_EQ(c.spe().gpr[6], splat32(2));
}

TEST(HostControl, LoweringTheLimitRegisterWhileRunningDoesNotLivelock) {
  Clock c;
  c.code(0, {nop(), enc::ri16(i_bra, 0, 0x30000 / 4)});
  c.code(0x10000, {enc::ri16(i_il, 9, 3), stop()});
  c.m.start(0);
  c.steps(17);  // the branch has issued; its flush has not resolved
  ASSERT_TRUE(c.m.pipeline(0).flush.active);
  c.spe().ls.set_lslr(0x1FFFF);
  c.resume(200);
  EXPECT_EQ(c.spe().gpr[9], splat32(3));
}
