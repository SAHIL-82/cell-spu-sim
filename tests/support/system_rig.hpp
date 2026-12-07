#pragma once

// A Machine with shorthands for the SPU's channel side and the PPE's MMIO side.
#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "spu/channels.hpp"
#include "spu/encoder.hpp"
#include "spu/machine.hpp"
#include "support/spu_harness.hpp"

namespace spu::test {

// MFC command opcodes (ref: mfc_commands.tsv).
namespace mfc {
inline constexpr std::uint32_t kPut = 0x20, kPutb = 0x21, kPutf = 0x22, kPutl = 0x24,
                               kPuts = 0x28, kGet = 0x40, kGetb = 0x41, kGetf = 0x42,
                               kGetl = 0x44, kGets = 0x48, kGetfs = 0x4A, kSndsig = 0xA0,
                               kPutlluc = 0xB0, kPutllc = 0xB4, kPutqlluc = 0xB8,
                               kBarrier = 0xC0, kEieio = 0xC8, kSync = 0xCC, kGetllar = 0xD0;
}

struct Rig {
  Machine m;
  EventRecorder log;

  explicit Rig(unsigned spes = 1, MachineConfig config = {})
      : m(make(spes, config)) {
    m.add_observer(log);
  }
  static Machine make(unsigned spes, MachineConfig config) {
    config.spe_count = spes;
    return Machine::create(config).value();
  }

  SPEState& spe(unsigned i = 0) { return m.spe(i); }

  // --- SPU side --------------------------------------------------------------
  ChannelStatus wr(unsigned channel, std::uint32_t value, unsigned i = 0) {
    ChannelUnit u(nullptr, static_cast<std::uint8_t>(i));
    return u.write(spe(i), channel, value);
  }
  // The value read; fails the test if the read does not complete.
  std::uint32_t rd(unsigned channel, unsigned i = 0) {
    ChannelUnit u;
    std::uint32_t v = 0xDEADBEEF;
    EXPECT_EQ(u.read(spe(i), channel, v), ChannelStatus::Ok) << "channel " << channel;
    return v;
  }
  bool blocks(unsigned channel, unsigned i = 0) {
    SPEState copy = spe(i);
    ChannelUnit u;
    std::uint32_t v = 0;
    return u.read(copy, channel, v) == ChannelStatus::Blocked;
  }
  std::uint32_t cnt(unsigned channel, unsigned i = 0) {
    return ChannelUnit().count(spe(i), channel);
  }
  void dma(std::uint32_t op, std::uint32_t lsa, std::uint64_t ea, std::uint32_t size,
           std::uint32_t tag = 0, unsigned i = 0) {
    wr(16, lsa, i);
    wr(17, static_cast<std::uint32_t>(ea >> 32), i);
    wr(18, static_cast<std::uint32_t>(ea), i);
    wr(19, size, i);
    wr(20, tag, i);
    ASSERT_EQ(wr(21, op, i), ChannelStatus::Ok);
  }

  // --- PPE side ----------------------------------------------------------------
  std::uint32_t ps(std::uint32_t offset, unsigned i = 0) {
    return m.mmio_read(i, MmioArea::Problem, offset);
  }
  void ps_w(std::uint32_t offset, std::uint32_t v, unsigned i = 0) {
    m.mmio_write(i, MmioArea::Problem, offset, v);
  }
  std::uint32_t p2(std::uint32_t offset, unsigned i = 0) {
    return m.mmio_read(i, MmioArea::Privilege2, offset);
  }
  void p2_w(std::uint32_t offset, std::uint32_t v, unsigned i = 0) {
    m.mmio_write(i, MmioArea::Privilege2, offset, v);
  }
  // Returns MFC_CMDStatus.
  std::uint32_t proxy(std::uint32_t op, std::uint32_t lsa, std::uint64_t ea, std::uint32_t size,
                      std::uint32_t tag = 0, unsigned i = 0) {
    ps_w(0x3004, lsa, i);
    ps_w(0x3008, static_cast<std::uint32_t>(ea >> 32), i);
    ps_w(0x300C, static_cast<std::uint32_t>(ea), i);
    ps_w(0x3010, (size << 16) | tag, i);
    ps_w(0x3014, op, i);
    return ps(0x3014, i);
  }

  // --- storage and clock -------------------------------------------------------
  void poke(std::uint64_t ea, const std::vector<std::uint8_t>& bytes) {
    ASSERT_TRUE(m.write_storage(ea, bytes));
  }
  std::vector<std::uint8_t> peek(std::uint64_t ea, std::size_t n) {
    std::vector<std::uint8_t> out(n);
    EXPECT_TRUE(m.read_storage(ea, out));
    return out;
  }
  std::vector<std::uint8_t> ls(std::uint32_t a, std::size_t n, unsigned i = 0) {
    std::vector<std::uint8_t> out(n);
    spe(i).ls.read_bytes(a, out);
    return out;
  }
  void ls_w(std::uint32_t a, const std::vector<std::uint8_t>& b, unsigned i = 0) {
    spe(i).ls.write_bytes(a, b);
  }
  void steps(unsigned n) {
    for (unsigned k = 0; k < n; ++k) m.step_cycle();
  }
  bool idle(unsigned i = 0) {
    const MfcState& q = spe(i).mfc;
    return q.queue.empty() && q.proxy_queue.empty() && q.atomic.empty();
  }
  void drain(unsigned i = 0) {
    for (unsigned k = 0; k < 100000 && !idle(i); ++k) m.step_cycle();
    ASSERT_TRUE(idle(i));
  }
  // Command ids in the order their commands completed.
  std::vector<std::uint64_t> completions() const {
    std::vector<std::uint64_t> out;
    for (const CycleEvent& e : log.events)
      if (e.kind == EventKind::DmaState &&
          e.args[0] == static_cast<std::uint64_t>(DmaPhase::Complete))
        out.push_back(e.seq);
    return out;
  }
  std::size_t count_events(EventKind kind) const {
    std::size_t n = 0;
    for (const CycleEvent& e : log.events) n += e.kind == kind;
    return n;
  }
};

inline std::vector<std::uint8_t> pattern(std::size_t n, unsigned seed = 1) {
  std::vector<std::uint8_t> v(n);
  for (std::size_t i = 0; i < n; ++i) v[i] = static_cast<std::uint8_t>(i * 7 + seed);
  return v;
}

inline std::vector<std::uint8_t> be32(std::initializer_list<std::uint32_t> words) {
  std::vector<std::uint8_t> v;
  for (const std::uint32_t w : words)
    for (int s = 24; s >= 0; s -= 8) v.push_back(static_cast<std::uint8_t>(w >> s));
  return v;
}

}  // namespace spu::test
