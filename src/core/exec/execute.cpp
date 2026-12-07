#include "handlers.hpp"

namespace spu {
namespace {

detail::HandlerTable build_handlers() {
  detail::HandlerTable table{};
  detail::register_integer(table);
  detail::register_permute(table);
  detail::register_loadstore(table);
  detail::register_branch(table);
  detail::register_control(table);
  detail::register_float(table);
  return table;
}

}  // namespace

ExecResult execute(const DecodedInsn& insn, const Operands& operands, const ExecContext& context) {
  static const detail::HandlerTable handlers = build_handlers();

  ExecResult result;
  result.next_pc = (context.pc + 4) & context.lslr & ~3u;
  // Instructions a profile does not support (ref: opcodes.tsv "N/S") are invalid.
  if (insn.op == Opcode::Invalid ||
      (context.profile == Profile::Cell &&
       insn_info(insn.op).cell_latency == kLatencyUnsupported)) {
    result.next_pc = context.pc;  // assumed: PC stays on the faulting word
    result.stop = StopKind::InvalidInstruction;
    return result;
  }
  result.write_rt = insn_info(insn.op).writes_rt;
  const detail::Handler handler = handlers[static_cast<std::size_t>(insn.op)];
  if (handler == nullptr) {
    result.unimplemented = true;
    return result;
  }
  handler(insn, operands, context, result);
  return result;
}

}  // namespace spu
