// Quadword loads and stores (spec: SPU ISA v1.2 chapter 3). Only the address is
// formed here; the Local Store access is a separate step.
#include "handlers.hpp"

namespace spu::detail {
namespace {

enum class Form { D, X, A, R };

template <Form F, MemOp Op>
void access(const DecodedInsn& d, const Operands& o, const ExecContext& c, ExecResult& r) {
  const auto imm = static_cast<std::uint32_t>(d.imm);
  std::uint32_t ea = 0;
  if constexpr (F == Form::D) ea = o.ra.preferred_u32() + (imm << 4);
  if constexpr (F == Form::X) ea = o.ra.preferred_u32() + o.rb.preferred_u32();
  if constexpr (F == Form::A) ea = imm << 2;
  if constexpr (F == Form::R) ea = c.pc + (imm << 2);
  r.mem = Op;
  r.address = ea & c.lslr & ~0xFu;
  if constexpr (Op == MemOp::Store) r.rt = o.rt;
}

}  // namespace

void register_loadstore(HandlerTable& table) {
  using enum Opcode;
  set(table, i_lqd, access<Form::D, MemOp::Load>);
  set(table, i_lqx, access<Form::X, MemOp::Load>);
  set(table, i_lqa, access<Form::A, MemOp::Load>);
  set(table, i_lqr, access<Form::R, MemOp::Load>);
  set(table, i_stqd, access<Form::D, MemOp::Store>);
  set(table, i_stqx, access<Form::X, MemOp::Store>);
  set(table, i_stqa, access<Form::A, MemOp::Store>);
  set(table, i_stqr, access<Form::R, MemOp::Store>);
}

}  // namespace spu::detail
