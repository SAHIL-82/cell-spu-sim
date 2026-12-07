#include <ostream>
#include <string>

#include "spu/isa.hpp"
#include "spu/trace.hpp"

namespace spu {
namespace {

void append_hex(std::string& s, std::uint64_t v, unsigned width) {
  static constexpr char digits[] = "0123456789abcdef";
  for (unsigned i = width; i-- > 0;) s += digits[(v >> (4 * i)) & 15u];
}

}  // namespace

void Rpcs3TraceWriter::set_stream(unsigned spe, std::ostream& out) { out_.at(spe) = &out; }

void Rpcs3TraceWriter::on_event(const CycleEvent& e) {
  if (e.spe >= kMaxSpes || out_[e.spe] == nullptr) return;
  Write& w = write_[e.spe];
  if (e.kind == EventKind::RegWrite) {
    // The register number is in flags; seq identifies the instruction.
    w = {true, e.seq, e.flags, e.args[2], e.args[3]};
    return;
  }
  if (e.kind != EventKind::InsnExecute) return;
  const Opcode op = decode_opcode(e.insn);
  std::string s;
  append_hex(s, e.pc, 5);
  s += ' ';
  append_hex(s, e.insn, 8);
  s += ' ';
  s += op == Opcode::Invalid ? std::string_view("invalid") : insn_info(op).mnemonic;
  if (w.valid && w.seq == e.seq) {
    s += " r";
    s += static_cast<char>('0' + w.reg / 100);
    s += static_cast<char>('0' + w.reg / 10 % 10);
    s += static_cast<char>('0' + w.reg % 10);
    s += '=';
    append_hex(s, w.hi, 16);
    append_hex(s, w.lo, 16);
  }
  w.valid = false;
  s += '\n';
  *out_[e.spe] << s;
}

}  // namespace spu
