#pragma once

// Shared by the pipeline's two halves: front_end.cpp (fetch, ILB, hints and the
// Local Store port) and issue.cpp (execution pipes and issue).
#include "spu/channels.hpp"
#include "spu/pipeline.hpp"

namespace spu::detail {

struct Engine {
  PipelineState& p;
  SPEState& spe;
  const PipelineContext& ctx;
  ChannelUnit channels;
  StepOptions options;

  Engine(PipelineState& pipeline, SPEState& state, const PipelineContext& context)
      : p(pipeline),
        spe(state),
        ctx(context),
        channels(context.events, context.spe_id),
        options{context.events, context.spe_id, &channels, context.profile} {}

  void emit(Component comp, EventKind kind, std::array<std::uint64_t, 4> args,
            const InsnId& id = {}, std::uint16_t flags = 0) const {
    if (ctx.events == nullptr || !ctx.events->enabled()) return;
    CycleEvent e;
    e.comp = comp;
    e.kind = kind;
    e.args = args;
    e.pc = id.pc;
    e.insn = id.raw;
    e.seq = id.seq;
    e.flags = flags;
    e.spe = ctx.spe_id;
    ctx.events->emit(e);
  }

  std::uint32_t wrap(std::uint32_t address) const { return address & spe.ls.lslr(); }

  // front_end.cpp
  bool port_request(LsClient client, std::uint32_t address, std::uint32_t bytes, bool write,
                    std::uint64_t tag);
  void advance_ls();
  void advance_fetches();
  void reset_stream();
  void flush_to(std::uint32_t target, FlushReason reason);
  void want_prefetch();
  bool fetch_word(std::uint32_t pc, std::uint32_t& word);
  void arm_hint(std::uint32_t trigger, std::uint32_t target, std::uint64_t group,
                const InsnId& id);
  void drop_hint();
  void switch_to_target();
  bool grant_fetch(LsClient kind);
  void arbitrate_fetches();

  // issue.cpp
  void advance_pipes();
  void issue();
};

}  // namespace spu::detail
