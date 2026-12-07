// Stop, no-ops, synchronization, hints, special-purpose and channel
// instructions (spec: SPU ISA v1.2 chapters 8, 10 and 11).
#include "handlers.hpp"

namespace spu::detail {
namespace {

inline constexpr std::uint16_t kStopdSignal = 0x3FFF;  // ref: RPCS3 STOPD

// No architectural effect in functional execution. The hint fields stay
// available in DecodedInsn for the timing layer.
void no_effect(const DecodedInsn&, const Operands&, const ExecContext&, ExecResult&) {}

template <ChannelOp Op>
void channel(const DecodedInsn& d, const Operands& o, const ExecContext&, ExecResult& r) {
  r.channel_op = Op;
  r.channel = d.ra;
  if constexpr (Op == ChannelOp::Write) r.rt = o.rt;
}

}  // namespace

void register_control(HandlerTable& table) {
  using enum Opcode;
  for (const Opcode op : {i_nop, i_lnop, i_sync, i_dsync, i_hbr, i_hbra, i_hbrr, i_mtspr})
    set(table, op, no_effect);
  // No special-purpose register is defined for user code: reads give zero.
  set(table, i_mfspr, [](const DecodedInsn&, const Operands&, const ExecContext&,
                         ExecResult& r) { r.rt = Vec128{}; });

  set(table, i_stop, [](const DecodedInsn& d, const Operands&, const ExecContext&,
                        ExecResult& r) {
    r.stop = StopKind::Stop;
    r.stop_code = static_cast<std::uint16_t>(d.imm);
  });
  set(table, i_stopd, [](const DecodedInsn&, const Operands&, const ExecContext&,
                         ExecResult& r) {
    r.stop = StopKind::Stop;
    r.stop_code = kStopdSignal;
  });

  set(table, i_rdch, channel<ChannelOp::Read>);
  set(table, i_wrch, channel<ChannelOp::Write>);
  set(table, i_rchcnt, channel<ChannelOp::Count>);
}

}  // namespace spu::detail
