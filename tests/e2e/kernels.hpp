#pragma once

// The microbenchmark kernels, as SPU ELF images. Shared by the tests and by
// spu_kernels, which writes them to files for use with spu_cli.
#include <bit>
#include <cstdint>
#include <vector>

#include "support/assembler.hpp"

namespace spu::test {

// --- 1. Double-buffered DMA tile: c[i] = a[i] * b[i], dot += a[i] * b[i] -----
inline constexpr std::uint32_t kChunkBytes = 4096, kChunks = 8;
inline constexpr std::uint32_t kEaA = 0x10000, kEaB = 0x20000, kEaC = 0x30000;
inline constexpr std::uint32_t kDotLsa = 0x3000;
// Buffer k: A at 0x4000, B at 0x5000, C at 0x6000, each plus k * 0x4000.
struct DotKernel {
  std::vector<std::uint8_t> image;
  std::vector<std::uint32_t> fma_pcs;  // the fma of each chunk's compute loop
};

// The test inputs: small integers, so that every product and partial sum is
// exact in single precision.
inline std::uint32_t dot_a(std::uint32_t i) { return i % 7 + 1; }
inline std::uint32_t dot_b(std::uint32_t i) { return i % 5 + 1; }
inline std::vector<std::uint8_t> dot_vector(std::uint32_t (*value)(std::uint32_t)) {
  std::vector<std::uint32_t> words;
  for (std::uint32_t i = 0; i < kChunks * kChunkBytes / 4; ++i)
    words.push_back(std::bit_cast<std::uint32_t>(static_cast<float>(value(i))));
  return be_bytes(words);
}

inline DotKernel dot_kernel() {
  using enum Opcode;
  DotKernel k;
  Assembler a;
  constexpr unsigned kAcc = 10, kA = 11, kB = 12, kC = 13, kOff = 20, kCount = 21, kPa = 22,
                     kPb = 23, kPc = 24, kT = 30;
  const auto dma = [&](std::uint32_t lsa, std::uint32_t ea, unsigned tag, unsigned op) {
    a.ila(kT + 0, lsa);
    a.ila(kT + 1, ea);
    a.il(kT + 2, static_cast<std::int32_t>(kChunkBytes));
    a.il(kT + 3, static_cast<std::int32_t>(tag));
    a.il(kT + 4, static_cast<std::int32_t>(op));
    a.wrch(16, kT + 0);
    a.wrch(18, kT + 1);
    a.wrch(19, kT + 2);
    a.wrch(20, kT + 3);
    a.wrch(21, kT + 4);
  };
  const auto get = [&](unsigned chunk) {
    const unsigned buffer = chunk & 1u;
    dma(0x4000 + buffer * 0x4000, kEaA + chunk * kChunkBytes, buffer, 0x40);
    dma(0x5000 + buffer * 0x4000, kEaB + chunk * kChunkBytes, buffer, 0x40);
  };
  const auto wait = [&](std::uint32_t mask) {
    a.ila(kT + 5, mask);
    a.il(kT + 6, 2);  // all
    a.wrch(22, kT + 5);
    a.wrch(23, kT + 6);
    a.rdch(kT + 7, 24);
  };
  a.il(kAcc, 0);
  get(0);
  for (unsigned chunk = 0; chunk < kChunks; ++chunk) {
    const unsigned buffer = chunk & 1u;
    // This chunk's data, and the put that last used this buffer's C.
    wait((1u << buffer) | (1u << (2 + buffer)));
    if (chunk + 1 < kChunks) get(chunk + 1);  // overlaps the compute below
    a.il(kOff, 0);
    a.il(kCount, static_cast<std::int32_t>(kChunkBytes / 16));
    a.ila(kPa, 0x4000 + buffer * 0x4000);
    a.ila(kPb, 0x5000 + buffer * 0x4000);
    a.ila(kPc, 0x6000 + buffer * 0x4000);
    const std::uint32_t hint_at = a.emit(enc::rr(i_lnop));
    a.align8();
    const std::uint32_t loop = a.here();
    a.emit(enc::ri10(i_ai, kCount, kCount, -1));
    a.emit(enc::rr(i_lqx, kA, kPa, kOff));
    a.emit(enc::rr(i_nop));
    a.emit(enc::rr(i_lqx, kB, kPb, kOff));
    a.emit(enc::rr(i_fm, kC, kA, kB));
    a.emit(enc::rr(i_lnop));
    k.fma_pcs.push_back(a.emit(enc::rrr(i_fma, kAcc, kA, kB, kAcc)));
    a.emit(enc::rr(i_lnop));
    a.emit(enc::rr(i_nop));
    a.emit(enc::rr(i_stqx, kC, kPc, kOff));
    a.emit(enc::ri10(i_ai, kOff, kOff, 16));
    const std::uint32_t branch = a.brnz(kCount, loop);
    a.hbrr(hint_at, branch, loop);
    dma(0x6000 + buffer * 0x4000, kEaC + chunk * kChunkBytes, 2 + buffer, 0x20);
  }
  wait(0xF);
  // Sum the four lanes of the accumulator into every lane.
  a.emit(enc::ri7(i_rotqbyi, kA, kAcc, 8));
  a.emit(enc::rr(i_fa, kAcc, kAcc, kA));
  a.emit(enc::ri7(i_rotqbyi, kA, kAcc, 4));
  a.emit(enc::rr(i_fa, kAcc, kAcc, kA));
  a.emit(enc::ri16(i_stqa, kAcc, kDotLsa / 4));
  a.stop();
  k.image = a.elf();
  return k;
}

// --- 2. The same counted loop with and without a hoisted hbrr ---------------
inline constexpr unsigned kHintIterations = 100;
struct LoopKernel {
  std::vector<std::uint8_t> image;
  std::uint32_t loop = 0, branch = 0;
};

inline LoopKernel loop_kernel(bool hinted) {
  using enum Opcode;
  LoopKernel k;
  Assembler a;
  a.il(3, static_cast<std::int32_t>(kHintIterations));
  // The hint's offsets are known once the loop is placed: 16 pairs of padding,
  // well past the 11 cycles + 4 pairs the hint needs.
  const std::uint32_t hint_at = a.emit(enc::rr(i_lnop));
  for (unsigned n = 0; n < 16; ++n) {
    a.emit(enc::rr(i_nop));
    a.emit(enc::rr(i_lnop));
  }
  a.align8();
  k.loop = a.here();
  a.emit(enc::ri10(i_ai, 3, 3, -1));
  a.emit(enc::rr(i_lnop));
  a.emit(enc::ri10(i_ai, 4, 4, 1));
  a.emit(enc::rr(i_lnop));
  a.emit(enc::rr(i_nop));
  k.branch = a.brnz(3, k.loop);
  a.stop();
  if (hinted) a.hbrr(hint_at, k.branch, k.loop);
  k.image = a.elf();
  return k;
}

// --- 3. Twelve independent double-precision accumulators --------------------
inline constexpr unsigned kDpAccumulators = 12, kDpRounds = 8, kDpIterations = 50;
inline constexpr std::uint32_t kDpData = 0x4000, kDpResult = 0x5000;
struct DpKernel {
  std::vector<std::uint8_t> image;
  std::uint32_t first_dfma = 0;
};

// acc[k] starts as {k, -k} and gains a * b {kDpRounds * kDpIterations} times,
// with a = {0.1, 1.5} and b = {3.0, 2.0}.
inline DpKernel dp_kernel() {
  using enum Opcode;
  DpKernel k;
  Assembler a;
  constexpr unsigned kA = 3, kB = 4, kCount = 5, kAcc = 10;
  a.emit(enc::ri16(i_lqa, kA, kDpData / 4));
  a.emit(enc::ri16(i_lqa, kB, (kDpData + 16) / 4));
  for (unsigned n = 0; n < kDpAccumulators; ++n)
    a.emit(enc::ri16(i_lqa, kAcc + n, static_cast<std::int32_t>((kDpData + 32 + 16 * n) / 4)));
  a.il(kCount, static_cast<std::int32_t>(kDpIterations));
  const std::uint32_t hint_at = a.emit(enc::rr(i_lnop));
  for (unsigned n = 0; n < 16; ++n) {
    a.emit(enc::rr(i_nop));
    a.emit(enc::rr(i_lnop));
  }
  a.align8();
  const std::uint32_t loop = a.here();
  k.first_dfma = loop + 8;
  a.emit(enc::ri10(i_ai, kCount, kCount, -1));
  a.emit(enc::rr(i_lnop));
  for (unsigned r = 0; r < kDpRounds; ++r)
    for (unsigned n = 0; n < kDpAccumulators; ++n)
      a.emit(enc::rr(i_dfma, kAcc + n, kA, kB));
  const std::uint32_t branch = a.brnz(kCount, loop);
  for (unsigned n = 0; n < kDpAccumulators; ++n)
    a.emit(enc::ri16(i_stqa, kAcc + n, static_cast<std::int32_t>((kDpResult + 16 * n) / 4)));
  a.stop();
  a.hbrr(hint_at, branch, loop);

  // IEEE binary64 images of the operands and starting values.
  std::vector<std::uint32_t> data{0x3FB99999, 0x9999999A, 0x3FF80000, 0x00000000,   // 0.1, 1.5
                                  0x40080000, 0x00000000, 0x40000000, 0x00000000};  // 3, 2
  constexpr std::array<std::uint32_t, kDpAccumulators> integers{
      0x00000000, 0x3FF00000, 0x40000000, 0x40080000, 0x40100000, 0x40140000,
      0x40180000, 0x401C0000, 0x40200000, 0x40220000, 0x40240000, 0x40260000};  // 0..11
  for (unsigned n = 0; n < kDpAccumulators; ++n)
    data.insert(data.end(), {integers[n], 0, integers[n] | 0x80000000u, 0});
  k.image = a.elf({{kDpData, be_bytes(data), 0, 1, 6}});
  return k;
}

// --- 4. getllar/putllc increment of a shared counter ------------------------
inline constexpr std::uint32_t kLockEa = 0x2000, kLockBuffer = 0x1000, kLockRounds = 25;

inline std::vector<std::uint8_t> counter_kernel() {
  using enum Opcode;
  Assembler a;
  a.ila(3, kLockBuffer);
  a.ila(4, kLockEa);
  a.il(5, 0xD0);  // getllar
  a.il(6, 0xB4);  // putllc
  a.il(9, static_cast<std::int32_t>(kLockRounds));
  const std::uint32_t retry = a.here();
  a.wrch(16, 3);
  a.wrch(18, 4);
  a.wrch(21, 5);
  a.rdch(7, 27);
  a.emit(enc::ri16(i_lqa, 8, kLockBuffer / 4));
  a.emit(enc::ri10(i_ai, 8, 8, 1));
  a.emit(enc::ri16(i_stqa, 8, kLockBuffer / 4));
  a.wrch(16, 3);
  a.wrch(18, 4);
  a.wrch(21, 6);
  a.rdch(7, 27);
  a.brnz(7, retry);  // lost the reservation
  a.emit(enc::ri10(i_ai, 9, 9, -1));
  a.brnz(9, retry);
  a.stop();
  return a.elf();
}

}  // namespace spu::test
