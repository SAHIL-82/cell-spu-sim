// One SPU cycle: the Local Store pipeline, fetch fills, the execution pipes,
// issue, and the fetch side of the Local Store port, in that order.
#include "engine.hpp"

namespace spu {

void pipeline_cycle(PipelineState& p, SPEState& spe, const MfcLsAccess& dma,
                    const PipelineContext& context) {
  detail::Engine e(p, spe, context);

  p.port = LsClient::None;
  e.advance_ls();
  e.advance_fetches();
  // The MFC has already moved its data; here it takes the port, ahead of all.
  if (dma.bytes != 0) e.port_request(LsClient::Dma, dma.lsa, dma.bytes, dma.write, 0);
  e.advance_pipes();

  // Read after commit: a stop that retires now ends issue in this cycle.
  const bool running = (spe.status & status::kRunning) != 0 &&
                       spe.isolation != IsolationPhase::Loading &&
                       spe.isolation != IsolationPhase::Exiting;
  if (!running) {
    // Instructions already issued drain; the front end starts over next time.
    if (p.inflight.empty() && p.front_valid) {
      p.front_valid = false;
      p.halting = false;
      p.prefetch_boost = false;
      p.flush = {};
      p.fetches = {};
      p.ilb = {};
      p.hint = {};
    }
    return;
  }
  if (!p.front_valid) {
    p.front_valid = true;
    p.channel_issued = {};
    e.flush_to(spe.pc & spe.ls.lslr() & ~3u, FlushReason::Start);
  }
  // hbrp: the inline fetch gets this cycle ahead of loads and stores.
  if (p.prefetch_boost && p.port == LsClient::None &&
      e.grant_fetch(LsClient::InlineFetch))
    p.prefetch_boost = false;
  e.issue();
  e.arbitrate_fetches();
}

}  // namespace spu
