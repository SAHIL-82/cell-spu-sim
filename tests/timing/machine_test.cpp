#include <gtest/gtest.h>

#include <array>
#include <cstdint>

#include <string>
#include <vector>

#include "spu/encoder.hpp"
#include "spu/machine.hpp"
#include "support/elf_writer.hpp"

using spu::CycleEvent;
using spu::CycleEventStream;
using spu::ElfError;
using spu::EventKind;
using spu::EventRecorder;
using spu::Machine;
using spu::Profile;

namespace {

// Writes a log of callbacks, tagged so several observers can share it.
struct Logger : spu::CycleObserver {
  Logger(std::vector<std::string>& l, std::string t) : log(l), tag(std::move(t)) {}
  void on_cycle_begin(std::uint64_t c) override { add("begin", c); }
  void on_event(const CycleEvent& e) override { add("event", e.cycle); }
  void on_cycle_end(std::uint64_t c) override { add("end", c); }
  void add(const char* what, std::uint64_t c) {
    log.push_back(tag + ":" + what + std::to_string(c));
  }
  std::vector<std::string>& log;
  std::string tag;
};

}  // namespace

TEST(Machine, SupportsOneToEightSpes) {
  EXPECT_FALSE(Machine::create({Profile::Cell, 0}).has_value());
  EXPECT_FALSE(Machine::create({Profile::Cell, 9}).has_value());
  for (unsigned n = 1; n <= 8; ++n) {
    auto m = Machine::create({Profile::CellEdp, n});
    ASSERT_TRUE(m.has_value());
    EXPECT_EQ(m->spe_count(), n);
    EXPECT_EQ(m->profile(), Profile::CellEdp);
    EXPECT_THROW(m->spe(n), std::out_of_range);
  }
}

TEST(EventStream, StampsCyclesAndNotifiesInRegistrationOrder) {
  std::vector<std::string> log;
  Logger a(log, "a"), b(log, "b");
  CycleEventStream stream;
  EXPECT_FALSE(stream.enabled());
  ASSERT_TRUE(stream.add_observer(a));
  ASSERT_TRUE(stream.add_observer(b));

  CycleEvent e;
  e.cycle = 999;  // overwritten by the stream
  stream.emit(e);
  stream.begin_cycle(0);
  stream.emit(e);
  stream.end_cycle();
  stream.emit(e);  // between steps: belongs to the next cycle

  EXPECT_EQ(log, (std::vector<std::string>{"a:event0", "b:event0", "a:begin0", "b:begin0",
                                           "a:event0", "b:event0", "a:end0", "b:end0",
                                           "a:event1", "b:event1"}));
}

TEST(EventStream, RefusesMoreObserversThanItCanHold) {
  EventRecorder r;
  CycleEventStream stream;
  for (std::size_t i = 0; i < CycleEventStream::kMaxObservers; ++i)
    EXPECT_TRUE(stream.add_observer(r));
  EXPECT_FALSE(stream.add_observer(r));
}

TEST(Machine, StepAdvancesOnlyTheClock) {
  auto m = Machine::create({}).value();
  std::vector<std::string> log;
  Logger a(log, "a");
  m.add_observer(a);
  const auto before = m.snapshot();
  m.step_cycle();
  m.step_cycle();
  EXPECT_EQ(m.cycle(), 2u);
  EXPECT_EQ(log, (std::vector<std::string>{"a:begin0", "a:end0", "a:begin1", "a:end1"}));
  EXPECT_EQ(m.snapshot().spes, before.spes);
  EXPECT_EQ(m.snapshot().cycle, 2u);
}

TEST(Machine, SnapshotIsAnIndependentCopy) {
  auto m = Machine::create({Profile::Cell, 2}).value();
  const auto snap = m.snapshot();
  m.spe(1).gpr[0].set_u32(0, 5);
  m.spe(1).ls.write_quad(0, spu::Vec128::from_words(1, 1, 1, 1));
  EXPECT_EQ(snap.spes[1].gpr[0].u32(0), 0u);
  EXPECT_EQ(snap.spes[1].ls.read_u32(0), 0u);
  EXPECT_NE(m.snapshot(), snap);
}

TEST(Machine, LoadEmitsEventsForTheChosenSpe) {
  auto m = Machine::create({Profile::Cell, 4}).value();
  EventRecorder rec;
  m.add_observer(rec);
  m.step_cycle();
  const auto image = spu::test::make_elf(0x80, {{0x80, {1, 2, 3, 4}, 16}});
  ASSERT_EQ(m.load_elf(2, image), ElfError::Ok);

  ASSERT_EQ(rec.events.size(), 2u);
  const CycleEvent& seg = rec.events[0];
  EXPECT_EQ(seg.kind, EventKind::SegmentLoad);
  EXPECT_EQ(seg.comp, spu::Component::Loader);
  EXPECT_EQ(seg.spe, 2);
  EXPECT_EQ(seg.cycle, 1u);
  EXPECT_EQ(seg.args, (std::array<std::uint64_t, 4>{0x80, 4, 16, 0}));
  EXPECT_EQ(rec.events[1].kind, EventKind::PcSet);
  EXPECT_EQ(rec.events[1].args, (std::array<std::uint64_t, 4>{0, 0x80, 0, 0}));
  EXPECT_EQ(m.spe(2).pc, 0x80u);
  EXPECT_EQ(m.spe(0).pc, 0u);

  rec.events.clear();
  EXPECT_NE(m.load_elf(2, {}), ElfError::Ok);
  EXPECT_TRUE(rec.events.empty());
}

TEST(Machine, ObservationDoesNotChangeState) {
  const auto image = spu::test::make_elf(0x80, {{0x80, {1, 2, 3, 4}, 16}});
  const auto run = [&](spu::CycleObserver* observer) {
    auto m = Machine::create({Profile::Cell, 8}).value();
    if (observer != nullptr) m.add_observer(*observer);
    for (unsigned i = 0; i < 8; ++i) {
      EXPECT_EQ(m.load_elf(i, image), ElfError::Ok);
      m.step_cycle();
    }
    return m.snapshot();
  };
  EventRecorder rec;
  EXPECT_EQ(run(nullptr), run(&rec));
  EXPECT_FALSE(rec.events.empty());
}

// The five PowerXCell 8i compares (ISA v1.2) run on a celledp machine and are
// invalid instructions on a cell one.
TEST(Machine, StepsWithItsOwnProfile) {
  using enum spu::Opcode;
  for (const spu::Opcode op : {i_dfceq, i_dfcmeq, i_dfcgt, i_dfcmgt, i_dftsv}) {
    for (const Profile profile : {Profile::Cell, Profile::CellEdp}) {
      auto m = Machine::create({profile, 2}).value();
      const std::uint32_t word = spu::enc::rr(op, 3, 1, 2);
      const std::array<std::uint8_t, 4> bytes{
          static_cast<std::uint8_t>(word >> 24), static_cast<std::uint8_t>(word >> 16),
          static_cast<std::uint8_t>(word >> 8), static_cast<std::uint8_t>(word)};
      m.spe(1).ls.write_bytes(0, bytes);
      m.start(1);
      const bool edp = profile == Profile::CellEdp;
      EXPECT_EQ(m.step_insn(1), edp ? spu::StepResult::Ok : spu::StepResult::Stopped);
      EXPECT_EQ(m.spe(1).status, edp ? spu::status::kRunning : spu::status::kInvalidInstruction);
    }
  }
}
