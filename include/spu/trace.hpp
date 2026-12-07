#pragma once

#include <array>
#include <cstdint>
#include <iosfwd>
#include <string_view>

#include "spu/observer.hpp"
#include "spu/system.hpp"
#include "spu/types.hpp"

// Trace exporters (spu_trace). Both are observers: they only read events, so
// attaching one never changes results or cycle counts.
namespace spu {

std::string_view to_string(Component component);
std::string_view to_string(EventKind kind);
std::string_view to_string(StallReason reason);
std::string_view to_string(LsClient client);
std::string_view to_string(HintPhase phase);
std::string_view to_string(FlushReason reason);
std::string_view to_string(EibBlock block);
std::string_view to_string(DmaPhase phase);
std::string_view to_string(BusOp op);
std::string_view to_string(WarningCode code);

inline constexpr unsigned kJsonlSchemaVersion = 1;

// One JSON object per line. The first line is a header; every other line is one
// CycleEvent (schema: ARCHITECTURE.md 6).
class JsonlTraceWriter final : public CycleObserver {
 public:
  // Writes the header. The stream must outlive the writer.
  JsonlTraceWriter(std::ostream& out, Profile profile, unsigned spe_count);
  void on_event(const CycleEvent& event) override;

 private:
  std::ostream& out_;
};

// One line per completed instruction, in program order, for diffing against a
// trace made the same way from RPCS3's static interpreter:
//
//   PPPPP WWWWWWWW mnemonic [rNNN=<32 hex digits>]
//
// PC, instruction word, mnemonic and, if the instruction wrote RT, its new
// value (most significant byte first). This is our format: RPCS3 has to be
// patched or scripted to produce the same lines. Each SPE has its own stream,
// so that its trace does not depend on how the SPEs interleave.
class Rpcs3TraceWriter final : public CycleObserver {
 public:
  // SPEs without a stream are not traced. The stream must outlive the writer.
  void set_stream(unsigned spe, std::ostream& out);
  void on_event(const CycleEvent& event) override;

 private:
  struct Write {
    bool valid = false;
    std::uint64_t seq = 0;
    unsigned reg = 0;
    std::uint64_t hi = 0, lo = 0;
  };
  std::array<std::ostream*, kMaxSpes> out_{};
  std::array<Write, kMaxSpes> write_{};
};

}  // namespace spu
