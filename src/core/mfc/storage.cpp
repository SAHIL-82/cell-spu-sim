// The main storage domain: RAM and the aliased SPE areas. Effective addresses
// are flat; there is no MMU (ARCHITECTURE.md 9).
#include <algorithm>
#include <array>

#include "../unit.hpp"
#include "spu/system.hpp"

namespace spu {
namespace {

using Region = StorageRegion;
using Target = StorageTarget;

// Bytes at the start of [lsa, lsa + size) that lie in an isolated area closed
// to this requester.
std::size_t closed_bytes(const System& system, unsigned requester, const Target& t,
                         std::size_t size) {
  if (requester == t.spe || system.spes[t.spe].isolation == IsolationPhase::Normal) return 0;
  const std::uint64_t open = system.config.isolation_open_base;
  if (t.offset >= open) return 0;
  return static_cast<std::size_t>(std::min<std::uint64_t>(size, open - t.offset));
}

void break_reservations(System& system, unsigned requester, std::uint64_t ea, std::size_t size) {
  if (size == 0) return;
  const std::uint64_t first = ea & ~std::uint64_t{kLsLineBytes - 1};
  for (unsigned i = 0; i < system.spes.size(); ++i) {
    Reservation& r = system.spes[i].reservation;
    if (!r.valid || r.ea < first || r.ea >= ea + size) continue;
    const std::uint64_t line = r.ea;
    r = {};
    const detail::Tracer trace{system.events, static_cast<std::uint8_t>(i)};
    trace(Component::Mfc, EventKind::ReservationLost, {line, 0, 0, 0});
    // A loss caused by the owner's own MFC raises no event.
    if (i != requester) {
      trace(Component::Eib, EventKind::SnoopInvalidate, {line, requester, ea, size});
      detail::raise_events(system.spes[i], event::kLr, trace);
    }
  }
}

}  // namespace

StorageTarget storage_locate(const System& system, std::uint64_t ea, std::size_t size) {
  if (ea < system.ram.size() && size <= system.ram.size() - ea) return {Region::Ram, 0, ea};
  if (ea < system.config.spe_base) return {};
  const std::uint64_t rel = ea - system.config.spe_base;
  const auto spe = rel / kSpeStride;
  if (spe >= system.spes.size()) return {};
  const std::uint64_t in = rel % kSpeStride;
  const auto n = static_cast<unsigned>(spe);
  if (in < kProblemStateOffset) {
    if (size > kProblemStateOffset - in) return {};
    return {Region::Ls, n, in};
  }
  // Registers take naturally aligned words. The privilege 2 area is not
  // reachable through DMA.
  if (in < kPrivilege2Offset && size == 4 && in % 4 == 0)
    return {Region::Problem, n, in - kProblemStateOffset};
  return {};
}

bool storage_read(System& system, unsigned requester, std::uint64_t ea,
                  std::span<std::uint8_t> out) {
  const Target t = storage_locate(system, ea, out.size());
  switch (t.region) {
    case Region::None: return out.empty();
    case Region::Ram:
      std::copy_n(system.ram.begin() + static_cast<std::ptrdiff_t>(t.offset), out.size(),
                  out.begin());
      return true;
    case Region::Ls: {
      const std::size_t closed = closed_bytes(system, requester, t, out.size());
      std::fill_n(out.begin(), closed, std::uint8_t{0});
      if (closed != 0)
        detail::Tracer{system.events, static_cast<std::uint8_t>(t.spe)}(
            Component::Iso, EventKind::IsoBlocked, {ea, closed, 0, 0});
      system.spes[t.spe].ls.read_bytes(static_cast<std::uint32_t>(t.offset + closed),
                                       out.subspan(closed));
      return true;
    }
    case Region::Problem: {
      const std::uint32_t v = mmio_read(system, t.spe, MmioArea::Problem,
                                        static_cast<std::uint32_t>(t.offset));
      for (unsigned k = 0; k < 4; ++k) out[k] = static_cast<std::uint8_t>(v >> (24 - 8 * k));
      return true;
    }
  }
  return false;
}

bool storage_write(System& system, unsigned requester, std::uint64_t ea,
                   std::span<const std::uint8_t> in) {
  const Target t = storage_locate(system, ea, in.size());
  switch (t.region) {
    case Region::None: return in.empty();
    case Region::Ram:
      std::copy(in.begin(), in.end(),
                system.ram.begin() + static_cast<std::ptrdiff_t>(t.offset));
      break;
    case Region::Ls: {
      const std::size_t closed = closed_bytes(system, requester, t, in.size());
      if (closed != 0)
        detail::Tracer{system.events, static_cast<std::uint8_t>(t.spe)}(
            Component::Iso, EventKind::IsoBlocked, {ea, closed, 1, 0});
      system.spes[t.spe].ls.write_bytes(static_cast<std::uint32_t>(t.offset + closed),
                                        in.subspan(closed));
      break;
    }
    case Region::Problem: {
      std::uint32_t v = 0;
      for (unsigned k = 0; k < 4; ++k) v = (v << 8) | in[k];
      mmio_write(system, t.spe, MmioArea::Problem, static_cast<std::uint32_t>(t.offset), v);
      return true;
    }
  }
  break_reservations(system, requester, ea, in.size());
  return true;
}

}  // namespace spu
