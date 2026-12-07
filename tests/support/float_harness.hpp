#pragma once

#include <cstdint>

#include "support/spu_harness.hpp"

namespace spu::test {

struct FpRun {
  Vec128 rt;
  Vec128 fpscr;
  StepResult result;
};

// One instruction with RT/RA/RB/RC preloaded and a given starting FPSCR.
inline FpRun fp_step(std::uint32_t word, const Vec128& a, const Vec128& b = {},
                     const Vec128& c = {}, const Vec128& t = {}, const Vec128& fpscr = {},
                     Profile profile = Profile::CellEdp) {
  // One SPE for all calls: building 256 KB of Local Store per instruction makes
  // the fuzz tests very slow under the sanitizers. Every input is set here.
  static Harness h;
  h.spe.gpr[kA] = a;
  h.spe.gpr[kB] = b;
  h.spe.gpr[kC] = c;
  h.spe.gpr[kT] = t;
  h.spe.fpscr.write(fpscr);
  StepOptions options;
  options.profile = profile;
  const StepResult result = h.step(word, kPc, options);
  return {h.spe.gpr[kT], h.spe.fpscr.value(), result};
}

inline Vec128 splat64(std::uint64_t v) {
  Vec128 r;
  r.set_u64(0, v);
  r.set_u64(1, v);
  return r;
}

inline Vec128 pair64(std::uint64_t a, std::uint64_t b) {
  Vec128 r;
  r.set_u64(0, a);
  r.set_u64(1, b);
  return r;
}

// Fixed-seed xorshift: the fuzz tests are deterministic.
struct Random {
  std::uint64_t seed = 0x9E3779B97F4A7C15;
  std::uint64_t operator()() {
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return seed;
  }
};

}  // namespace spu::test
