// The JSONL exporter. Each kind's args are written under the names documented
// in observer.hpp. 64-bit data and addresses are hex strings, because JSON
// readers commonly hold numbers as doubles.
#include <array>
#include <ostream>
#include <string>

#include "spu/system.hpp"
#include "spu/trace.hpp"

namespace spu {
namespace {

enum class As : std::uint8_t {
  Skip, Dec, Hex, Stall, Client, Hint, Flush, Block, Phase, Bus, Warning
};

struct Field {
  const char* name = nullptr;
  As as = As::Skip;
};
using Fields = std::array<Field, 4>;

std::string_view bus_name(std::uint64_t op) {
  static constexpr std::array<std::string_view, 8> names{
      "none", "put", "get", "getllar", "putllc", "putlluc", "ppe_read", "ppe_write"};
  return op < names.size() ? names[static_cast<std::size_t>(op)] : "unknown";
}

Fields fields(EventKind kind) {
  using E = EventKind;
  const auto d = [](const char* n) { return Field{n, As::Dec}; };
  const auto x = [](const char* n) { return Field{n, As::Hex}; };
  switch (kind) {
    case E::FetchRequest:
    case E::FetchBeat: return {Field{"client", As::Client}, x("address")};
    case E::HintState: return {Field{"phase", As::Hint}, x("trigger"), x("target")};
    case E::Issue: return {d("pipe"), d("slot")};
    case E::Stall: return {Field{"reason", As::Stall}, d("pipe"), d("detail")};
    case E::RegRead: return {d("reg"), d("port")};
    case E::Bypass: return {d("reg"), d("port"), d("producer_seq"), d("producer_stage")};
    case E::StageEnter: return {d("pipe"), d("stage"), d("latency")};
    case E::RegWrite:
    case E::FpscrChange: return {x("old_hi"), x("old_lo"), x("new_hi"), x("new_lo")};
    case E::Flush: return {Field{"reason", As::Flush}, x("target")};
    case E::LsGrant: return {Field{"client", As::Client}, x("address"), d("bytes"), x("subarrays")};
    case E::LsDeny: return {Field{"loser", As::Client}, Field{"winner", As::Client}, x("address")};
    case E::LsStage: return {Field{"client", As::Client}, d("stage"), x("address"), d("write")};
    case E::ChannelRead:
    case E::ChannelWrite: return {d("channel"), x("value")};
    case E::ChannelBlock: return {d("channel")};
    case E::EventRaise:
    case E::EventAck: return {x("bits"), x("pending"), d("count")};
    case E::DecTick:
    case E::DecState: return {x("value"), d("running")};
    case E::DmaState:
      return {Field{"phase", As::Phase}, x("opcode_tag"), x("ea"), x("lsa_size")};
    case E::EibGrant: return {d("ring"), x("src_dst"), d("hops"), d("bytes")};
    case E::EibHop: return {d("ring"), d("element"), d("done"), d("hops")};
    case E::ReservationSet:
    case E::ReservationLost: return {x("line_ea")};
    case E::StatusChange: return {x("old"), x("new")};
    case E::Warning: return {Field{"code", As::Warning}, x("a"), x("b"), x("c")};
    case E::SegmentLoad: return {x("address"), d("file_bytes"), d("mem_bytes"), d("index")};
    case E::PcSet: return {x("old"), x("new")};
    case E::InsnExecute: return {d("opcode"), x("next_pc"), x("status")};
    case E::MemRead:
    case E::MemWrite: return {x("address"), x("data_hi"), x("data_lo")};
    case E::InterruptEnable: return {d("old"), d("new")};
    case E::MfcFaulted: return {d("fault"), x("opcode")};
    case E::TagStatus: return {x("status"), x("mask")};
    case E::MmioRead:
    case E::MmioWrite: return {d("area"), x("offset"), x("value")};
    case E::IsoTransition: return {d("old"), d("new"), x("status")};
    case E::IsoBlocked: return {x("address"), d("bytes"), d("write")};
    case E::Interrupt: return {x("srr0")};
    case E::EibCommand: return {Field{"op", As::Bus}, x("ea"), d("bytes")};
    case E::EibDeny: return {Field{"why", As::Block}, d("source"), d("destination")};
    case E::EibDelivered: return {Field{"op", As::Bus}, x("ea"), x("lsa"), d("bytes")};
    case E::MicQueued:
    case E::MicGrant: return {x("ea"), d("bytes"), d("depth"), d("write")};
    case E::MicWait: return {d("depth"), d("next_free")};
    case E::MicDone: return {x("ea"), d("bytes"), d("write")};
    case E::SnoopInvalidate: return {x("line_ea"), d("writer"), x("write_ea"), d("bytes")};
  }
  return {};
}

void append_hex(std::string& s, std::uint64_t v) {
  static constexpr char digits[] = "0123456789abcdef";
  char buffer[16];
  unsigned n = 0;
  do {
    buffer[n++] = digits[v & 15u];
    v >>= 4;
  } while (v != 0);
  s += "\"0x";
  while (n != 0) s += buffer[--n];
  s += '"';
}

void append_name(std::string& s, std::string_view name) {
  s += '"';
  s += name;
  s += '"';
}

}  // namespace

JsonlTraceWriter::JsonlTraceWriter(std::ostream& out, Profile profile, unsigned spe_count)
    : out_(out) {
  out_ << "{\"schema\":\"spu-trace\",\"version\":" << kJsonlSchemaVersion << ",\"profile\":\""
       << (profile == Profile::Cell ? "cell" : "celledp") << "\",\"spes\":" << spe_count
       << "}\n";
}

void JsonlTraceWriter::on_event(const CycleEvent& e) {
  std::string s = "{\"c\":" + std::to_string(e.cycle) + ",\"spe\":";
  s += e.spe == kMachineWide ? std::string("null") : std::to_string(e.spe);
  s += ",\"comp\":";
  append_name(s, to_string(e.comp));
  s += ",\"kind\":";
  append_name(s, to_string(e.kind));
  s += ",\"seq\":" + std::to_string(e.seq);
  s += ",\"pc\":";
  append_hex(s, e.pc);
  s += ",\"insn\":";
  append_hex(s, e.insn);
  s += ",\"flags\":" + std::to_string(e.flags);
  const Fields f = fields(e.kind);
  for (std::size_t i = 0; i < f.size(); ++i) {
    if (f[i].as == As::Skip) continue;
    s += ",\"";
    s += f[i].name;
    s += "\":";
    const std::uint64_t v = e.args[i];
    switch (f[i].as) {
      case As::Skip: break;
      case As::Dec: s += std::to_string(v); break;
      case As::Hex: append_hex(s, v); break;
      case As::Stall: append_name(s, to_string(static_cast<StallReason>(v))); break;
      case As::Client: append_name(s, to_string(static_cast<LsClient>(v))); break;
      case As::Hint: append_name(s, to_string(static_cast<HintPhase>(v))); break;
      case As::Flush: append_name(s, to_string(static_cast<FlushReason>(v))); break;
      case As::Block: append_name(s, to_string(static_cast<EibBlock>(v))); break;
      case As::Phase: append_name(s, to_string(static_cast<DmaPhase>(v))); break;
      case As::Bus: append_name(s, bus_name(v)); break;
      case As::Warning: append_name(s, to_string(static_cast<WarningCode>(v))); break;
    }
  }
  s += "}\n";
  out_ << s;
}

}  // namespace spu
