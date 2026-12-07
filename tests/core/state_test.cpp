#include <gtest/gtest.h>

#include <vector>

#include "references/tsv.hpp"
#include "spu/state.hpp"

using spu::SPEState;
using spu::Vec128;
using spu::test::num;
using spu::test::read_tsv;
using spu::test::Row;

TEST(State, ResetsToZeroWithDefaultLimit) {
  const SPEState s;
  for (const Vec128& r : s.gpr) ASSERT_EQ(r, Vec128{});
  EXPECT_EQ(s.pc, 0u);
  EXPECT_EQ(s.status, 0u);
  EXPECT_EQ(s.ls.lslr(), 0x3FFFFu);
  EXPECT_TRUE(s.channels.in_mbox.empty());
  EXPECT_TRUE(s.mfc.queue.empty());
  EXPECT_FALSE(s.reservation.valid);
  EXPECT_EQ(s.isolation, spu::IsolationPhase::Normal);
}

TEST(State, EightInstancesAreIndependent) {
  std::vector<SPEState> spes(8);
  spes[3].gpr[127].set_u32(0, 1);
  spes[3].ls.write_quad(0, Vec128::from_words(1, 2, 3, 4));
  spes[3].channels.in_mbox.push(7);
  for (unsigned i = 0; i < 8; ++i) EXPECT_EQ(spes[i] == SPEState{}, i != 3) << i;
}

TEST(State, QueueDepthsMatchTheChannelTable) {
  const auto rows = read_tsv("channels.tsv");
  const SPEState s;
  EXPECT_EQ(s.mfc.queue.capacity(), num(rows.at(21).at("max_entries")));
  EXPECT_EQ(s.channels.in_mbox.capacity(), num(rows.at(29).at("max_entries")));
  EXPECT_EQ(s.channels.out_mbox.capacity(), num(rows.at(28).at("max_entries")));
  EXPECT_EQ(s.mfc.proxy_queue.capacity(), 8u);
}

TEST(State, StatusBitsMatchTheReferenceTable) {
  namespace st = spu::status;
  const std::map<std::string, std::uint32_t> ours{
      {"running", st::kRunning},
      {"stopped_by_stop", st::kStoppedByStop},
      {"stopped_by_halt", st::kStoppedByHalt},
      {"waiting_for_channel", st::kWaitingForChannel},
      {"single_step", st::kSingleStep},
      {"invalid_instruction", st::kInvalidInstruction},
      {"invalid_channel", st::kInvalidChannel},
      {"isolated", st::kIsolated},
      {"isolated_load_status", st::kIsolatedLoadStatus},
      {"isolated_exit_status", st::kIsolatedExitStatus}};
  const auto rows = read_tsv("spu_status.tsv");
  EXPECT_EQ(rows.size(), ours.size());
  for (const Row& r : rows) EXPECT_EQ(ours.at(r.at("name")), num(r.at("mask")));
}

TEST(State, FpscrKeepsExactlyTheBitsInTheReferenceTable) {
  Vec128 expected;
  for (const Row& r : read_tsv("fpscr.tsv")) {
    if (r.at("field") == "unused") continue;
    for (unsigned i = num(r.at("first_bit")); i <= num(r.at("last_bit")); ++i)
      expected.set_bit(i, true);
  }
  spu::Fpscr fpscr;
  fpscr.write(Vec128::from_words(~0u, ~0u, ~0u, ~0u));
  EXPECT_EQ(fpscr.value(), expected);
}

TEST(FixedQueue, BoundedFifoWithOrderedErase) {
  spu::FixedQueue<int, 3> q;
  EXPECT_TRUE(q.push(1));
  EXPECT_TRUE(q.push(2));
  EXPECT_TRUE(q.push(3));
  EXPECT_FALSE(q.push(4));
  q.erase(1);
  ASSERT_EQ(q.size(), 2u);
  EXPECT_EQ(q.at(0), 1);
  EXPECT_EQ(q.at(1), 3);
}

TEST(FixedQueue, EqualityIgnoresHistory) {
  spu::FixedQueue<int, 2> used;
  used.push(5);
  used.erase(0);
  EXPECT_EQ(used, (spu::FixedQueue<int, 2>{}));
}
