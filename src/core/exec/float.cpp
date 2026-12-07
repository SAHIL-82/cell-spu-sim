// Phase 3 boundary: floating point, estimates, conversions and the FPSCR. Until
// then these report "unimplemented" and change nothing.
#include "handlers.hpp"

namespace spu::detail {

void register_float(HandlerTable& table) {
  using enum Opcode;
  const Handler stub = [](const DecodedInsn&, const Operands&, const ExecContext&,
                          ExecResult& r) { r.unimplemented = true; };
  for (const Opcode op :
       {i_fa,    i_fs,     i_fm,    i_fma,    i_fms,   i_fnms,   i_fi,     i_frest,  i_frsqest,
        i_fceq,  i_fcmeq,  i_fcgt,  i_fcmgt,  i_dfa,   i_dfs,    i_dfm,    i_dfma,   i_dfms,
        i_dfnms, i_dfnma,  i_dfceq, i_dfcmeq, i_dfcgt, i_dfcmgt, i_dftsv,  i_fesd,   i_frds,
        i_cflts, i_cfltu,  i_csflt, i_cuflt,  i_fscrrd, i_fscrwr})
    set(table, op, stub);
}

}  // namespace spu::detail
