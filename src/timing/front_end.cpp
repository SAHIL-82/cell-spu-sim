// Instruction fetch, the instruction line buffer, the branch hint and the
// single-ported Local Store (spec: project spec "Local Store" and "ILB and
// HBR"; ref: Handbook 3.1.1.3, B.1.4 and 24.3.3).
//
// assumed: a fetch returns the 128 bytes from the target aligned down to 64
// bytes (the Handbook's "at least 17 instructions from the target").
#include "engine.hpp"

namespace spu::detail {
namespace {

constexpr std::uint32_t kHalfLine = 64;

bool is_read(const LsAccess& a) { return !a.write; }
unsigned stages(const LsAccess& a) {
  return is_read(a) ? timing::kLsReadStages : timing::kLsWriteStages;
}

}  // namespace

// One new access per cycle. Callers ask in priority order: DMA, then SPU loads,
// stores and hints, then instruction fetch (spec).
bool Engine::port_request(LsClient client, std::uint32_t address, std::uint32_t bytes,
                          bool write, std::uint64_t tag) {
  if (p.port != LsClient::None) {
    emit(Component::Ls, EventKind::LsDeny,
         {static_cast<std::uint64_t>(client), static_cast<std::uint64_t>(p.port), address, 0});
    return false;
  }
  p.port = client;
  const SubArrayRange sub = bytes <= 16 ? ls_quad_subarrays(address) : ls_line_subarrays(address);
  p.ls.push({client, write, 1, address, bytes, sub, tag});
  emit(Component::Ls, EventKind::LsGrant,
       {static_cast<std::uint64_t>(client), address, bytes,
        std::uint64_t{sub.first} | (std::uint64_t{sub.count} << 8)});
  emit(Component::Ls, EventKind::LsStage,
       {static_cast<std::uint64_t>(client), 1, address, write ? 1u : 0u});
  return true;
}

void Engine::advance_ls() {
  for (std::size_t i = 0; i < p.ls.size();) {
    LsAccess& a = p.ls.at(i);
    if (a.stage >= stages(a)) {
      p.ls.erase(i);
      continue;
    }
    ++a.stage;
    emit(Component::Ls, EventKind::LsStage,
         {static_cast<std::uint64_t>(a.client), a.stage, a.address, a.write ? 1u : 0u});
    if (a.stage == timing::kLsArrayStage) {
      if (a.client == LsClient::Load || a.client == LsClient::Store) {
        for (std::size_t k = 0; k < p.inflight.size(); ++k) {
          InflightInsn& in = p.inflight.at(k);
          if (in.id.seq == a.tag) access_memory(spe, in.result, in.id, options);
        }
      } else if (a.client != LsClient::Dma) {
        for (std::size_t k = 0; k < p.fetches.size(); ++k) {
          FetchOp& f = p.fetches.at(k);
          if (f.id != a.tag) continue;
          for (unsigned w = 0; w < f.words.size(); ++w)
            f.words[w] = spe.ls.read_u32(wrap(f.address + 4 * w));
        }
      }
    }
    ++i;
  }
}

void Engine::advance_fetches() {
  for (std::size_t i = 0; i < p.fetches.size();) {
    FetchOp& f = p.fetches.at(i);
    if (f.stage == 0 || ++f.stage <= timing::kFetchStages) {
      ++i;
      continue;
    }
    emit(Component::Fetch, EventKind::FetchBeat,
         {static_cast<std::uint64_t>(f.kind), f.address, 0, 0});
    if (f.kind == LsClient::Hint) {
      p.ilb.target = {LineState::Valid, f.address, f.words};
      emit(Component::Hbr, EventKind::HintState,
           {static_cast<std::uint64_t>(HintPhase::Ready), p.hint.trigger, p.hint.target, 0});
    } else {
      p.ilb.prefetch[f.slot] = {LineState::Valid, f.address, f.words};
    }
    p.fetches.erase(i);
  }
}

void Engine::want_prefetch() {
  for (std::uint8_t slot = 0; slot < p.ilb.prefetch.size(); ++slot) {
    FetchLine& line = p.ilb.prefetch[slot];
    if (line.state != LineState::Empty) continue;
    const std::uint32_t address = p.ilb.next_prefetch;
    line.state = LineState::Requested;
    line.base = address;
    p.fetches.push({p.next_fetch_id++, LsClient::InlineFetch, address, 0, slot, {}});
    p.ilb.next_prefetch = wrap(address + 2 * kHalfLine);
    emit(Component::Ilb, EventKind::FetchRequest,
         {static_cast<std::uint64_t>(LsClient::InlineFetch), address, 0, 0});
  }
}

// Empties the issue and prefetch buffers and abandons their fetches. The branch
// target buffer and its fetch stay.
void Engine::reset_stream() {
  for (std::size_t i = 0; i < p.fetches.size();) {
    if (p.fetches.at(i).kind == LsClient::Hint)
      ++i;
    else
      p.fetches.erase(i);
  }
  const FetchLine smbtb = p.ilb.target;
  p.ilb = {};
  p.ilb.target = smbtb;
}

// Discards the inline stream and restarts it at `target`. The branch target
// buffer survives (Handbook 24.3.3.4).
void Engine::flush_to(std::uint32_t target, FlushReason reason) {
  target = wrap(target);  // the limit register may have changed since it was formed
  emit(Component::Branch, EventKind::Flush,
       {static_cast<std::uint64_t>(reason), target, 0, 0});
  reset_stream();
  p.issue_pc = target;
  const std::uint32_t base = wrap(target & ~(kHalfLine - 1));
  p.ilb.prefetch[0] = {LineState::Requested, base, {}};
  p.ilb.next_prefetch = wrap(base + 2 * kHalfLine);
  p.fetches.push({p.next_fetch_id++, LsClient::FlushFetch, base, 0, 0, {}});
  emit(Component::Ilb, EventKind::FetchRequest,
       {static_cast<std::uint64_t>(LsClient::FlushFetch), base, 0, 0});
  want_prefetch();
  p.group_open = false;
  p.flushed_group = p.groups + 1;
  p.arrival_valid = false;
}

// The instruction at pc, if the buffers hold it. Moving a half line into the
// issue buffer takes no cycle (assumed).
bool Engine::fetch_word(std::uint32_t pc, std::uint32_t& word) {
  const std::uint32_t base = pc & ~(kHalfLine - 1);
  Ilb& ilb = p.ilb;
  if (!ilb.issue_valid || ilb.issue_base != base) {
    bool coming = false;
    for (FetchLine& line : ilb.prefetch) {
      if (line.state == LineState::Empty) continue;
      const bool upper = base == wrap(line.base + kHalfLine);
      if (base != line.base && !upper) continue;
      coming = true;
      if (line.state != LineState::Valid) break;
      ilb.issue_valid = true;
      ilb.issue_base = base;
      for (unsigned w = 0; w < ilb.issue.size(); ++w)
        ilb.issue[w] = line.words[w + (upper ? 16 : 0)];
      if (upper) {
        line = {};
        want_prefetch();
      }
      break;
    }
    if (!ilb.issue_valid || ilb.issue_base != base) {
      // Only reachable if the stream does not lead here (a wrapped or changed
      // limit register): restart it.
      if (!coming) flush_to(pc, FlushReason::Start);
      return false;
    }
  }
  word = ilb.issue[(pc - base) / 4];
  return true;
}

void Engine::drop_hint() {
  if (p.hint.armed)
    emit(Component::Hbr, EventKind::HintState,
         {static_cast<std::uint64_t>(HintPhase::Cancelled), p.hint.trigger, p.hint.target, 0});
  p.hint = {};
  p.ilb.target = {};
  for (std::size_t i = 0; i < p.fetches.size();) {
    if (p.fetches.at(i).kind == LsClient::Hint)
      p.fetches.erase(i);
    else
      ++i;
  }
}

// Only one hint is active: a new one replaces it.
void Engine::arm_hint(std::uint32_t trigger, std::uint32_t target, std::uint64_t group,
                      const InsnId& id) {
  drop_hint();
  p.hint = {true, trigger, target, ctx.cycle, group};
  const std::uint32_t base = wrap(target & ~(kHalfLine - 1));
  p.ilb.target = {LineState::Requested, base, {}};
  p.fetches.push({p.next_fetch_id++, LsClient::Hint, base, 0, 0, {}});
  emit(Component::Hbr, EventKind::HintState,
       {static_cast<std::uint64_t>(HintPhase::Armed), trigger, target, 0}, id);
}

// A correctly hinted taken branch: the target buffer becomes the inline stream.
// It keeps its contents, so a hoisted hint serves every loop iteration.
void Engine::switch_to_target() {
  reset_stream();
  p.ilb.prefetch[0] = p.ilb.target;
  p.ilb.next_prefetch = wrap(p.ilb.target.base + 2 * kHalfLine);
  want_prefetch();
}

// Gives the port to the oldest waiting fetch of one kind.
bool Engine::grant_fetch(LsClient kind) {
  for (std::size_t i = 0; i < p.fetches.size(); ++i) {
    FetchOp& f = p.fetches.at(i);
    if (f.kind != kind || f.stage != 0) continue;
    if (!port_request(kind, f.address, kLsLineBytes, false, f.id)) return false;
    f.stage = 1;
    return true;
  }
  return false;
}

void Engine::arbitrate_fetches() {
  grant_fetch(LsClient::Hint);
  grant_fetch(LsClient::FlushFetch);
  if (grant_fetch(LsClient::InlineFetch)) p.prefetch_boost = false;
}

}  // namespace spu::detail
