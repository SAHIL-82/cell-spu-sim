#pragma once

// Shared by eib.cpp and mic.cpp.
#include "spu/interconnect.hpp"

namespace spu::detail {

struct Bus {
  InterconnectState& state;
  System& system;
  const InterconnectContext& context;
  std::array<MfcLsAccess, kMaxSpes>& ls;

  void emit(const Packet& p, EventKind kind, std::array<std::uint64_t, 4> args,
            Component comp = Component::Eib) const {
    if (system.events == nullptr || !system.events->enabled()) return;
    CycleEvent e;
    e.comp = comp;
    e.kind = kind;
    e.args = args;
    e.seq = p.id;
    e.spe = p.request.spe;
    system.events->emit(e);
  }

  // eib.cpp
  bool ls_free(unsigned spe) const { return state.ls_dma_free[spe] <= context.cycle; }
  void claim_ls(unsigned spe, std::uint32_t lsa, std::uint32_t bytes, bool write);
  void complete(Packet& p);  // apply the data and notify the requester

  // mic.cpp
  void enter_mic(Packet& p);
  void advance_dram(Packet& p);
  void mic_arbitrate();
};

}  // namespace spu::detail
