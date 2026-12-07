// A hand-assembled kernel, loaded from an ELF image: sums eight words in a
// loop, reduces the vector in a subroutine, and patches the result into a copy
// of the first quadword.
#include <gtest/gtest.h>

#include "spu/encoder.hpp"
#include "spu/machine.hpp"
#include "support/elf_writer.hpp"

using namespace spu;
using enum spu::Opcode;

namespace {

std::vector<std::uint8_t> big_endian(const std::vector<std::uint32_t>& words) {
  std::vector<std::uint8_t> out;
  for (const std::uint32_t w : words)
    for (int shift = 24; shift >= 0; shift -= 8)
      out.push_back(static_cast<std::uint8_t>(w >> shift));
  return out;
}

std::vector<std::uint8_t> kernel_image() {
  const std::vector<std::uint32_t> text{
      enc::ri18(i_ila, 1, 0x400),        // 100: data pointer
      enc::ri16(i_il, 2, 2),             // 104: quadwords left
      enc::ri16(i_il, 3, 0),             // 108: accumulator
      enc::ri10(i_lqd, 4, 1, 0),         // 10c: loop
      enc::rr(i_a, 3, 3, 4),             // 110
      enc::ri10(i_ai, 1, 1, 16),         // 114
      enc::ri10(i_ai, 2, 2, -1),         // 118
      enc::ri16(i_brnz, 2, -4),          // 11c
      enc::ri16(i_brsl, 0, 7),           // 120: call 13c
      enc::ri16(i_stqa, 5, 0x440 >> 2),  // 124
      enc::ri16(i_lqa, 9, 0x400 >> 2),   // 128
      enc::ri7(i_cwd, 8, 1, 0),          // 12c: insert at word 0
      enc::rrr(i_shufb, 10, 5, 9, 8),    // 130
      enc::ri16(i_stqa, 10, 0x450 >> 2), // 134
      0x2A,                              // 138: stop 42
      enc::ri7(i_rotqbyi, 6, 3, 8),      // 13c: horizontal sum of $3 into $5
      enc::rr(i_a, 6, 3, 6),             // 140
      enc::ri7(i_rotqbyi, 7, 6, 4),      // 144
      enc::rr(i_a, 5, 6, 7),             // 148
      enc::rr(i_bi, 0, 0),               // 14c
  };
  return test::make_elf(0x100, {{0x100, big_endian(text)},
                                {0x400, big_endian({1, 2, 3, 4, 5, 6, 7, 8}), 0, 1, 6}});
}

struct Outcome {
  SPEState state;
  std::vector<CycleEvent> events;
};

Outcome run_kernel(bool observe) {
  auto machine = Machine::create({});
  EventRecorder recorder;
  if (observe) machine->add_observer(recorder);
  EXPECT_EQ(machine->load_elf(0, kernel_image()), ElfError::Ok);
  machine->start(0);
  StepResult result = StepResult::Ok;
  for (int i = 0; i < 100 && result == StepResult::Ok; ++i) result = machine->step_insn(0);
  EXPECT_EQ(result, StepResult::Stopped);
  EXPECT_EQ(machine->cycle(), 0u);  // functional mode does not run the clock
  return {machine->spe(0), recorder.events};
}

}  // namespace

TEST(Kernel, RunsEndToEnd) {
  const Outcome out = run_kernel(true);
  const SPEState& spe = out.state;
  EXPECT_EQ(spe.status, 0x002A0002u);
  EXPECT_EQ(spe.pc, 0x13Cu);
  EXPECT_EQ(spe.instructions, 3u + 2 * 5 + 1 + 5 + 6);
  EXPECT_EQ(spe.gpr[0], Vec128::from_words(0x124, 0, 0, 0));
  EXPECT_EQ(spe.ls.read_quad(0x440), Vec128::from_words(36, 36, 36, 36));
  EXPECT_EQ(spe.ls.read_quad(0x450), Vec128::from_words(36, 2, 3, 4));

  std::vector<std::uint32_t> path;
  for (const CycleEvent& e : out.events)
    if (e.kind == EventKind::InsnExecute) path.push_back(e.pc);
  ASSERT_EQ(path.size(), spe.instructions);
  EXPECT_EQ(path.front(), 0x100u);
  EXPECT_EQ(path[13], 0x120u);  // after two loop iterations
  EXPECT_EQ(path[14], 0x13Cu);  // in the subroutine
  EXPECT_EQ(path.back(), 0x138u);
}

TEST(Kernel, ObservationDoesNotChangeTheResult) {
  EXPECT_EQ(run_kernel(true).state, run_kernel(false).state);
}
