// Branches and conditional halts (spec: SPU ISA v1.2 chapters 7 and 12).
#include "handlers.hpp"

namespace spu::detail {
namespace {

enum class Target { Relative, Absolute, Indirect, Srr0 };
enum class When { Always, WordZero, WordNonZero, HalfZero, HalfNonZero, External };

template <Target T, When W, bool Link>
void branch(const DecodedInsn& d, const Operands& o, const ExecContext& c, ExecResult& r) {
  const auto offset = static_cast<std::uint32_t>(d.imm) << 2;
  std::uint32_t target = 0;
  if constexpr (T == Target::Relative) target = c.pc + offset;
  if constexpr (T == Target::Absolute) target = offset;
  if constexpr (T == Target::Indirect) target = o.ra.preferred_u32();
  if constexpr (T == Target::Srr0) target = c.srr0;

  bool taken = true;
  if constexpr (W == When::WordZero) taken = o.rt.preferred_u32() == 0;
  if constexpr (W == When::WordNonZero) taken = o.rt.preferred_u32() != 0;
  if constexpr (W == When::HalfZero) taken = o.rt.preferred_u16() == 0;
  if constexpr (W == When::HalfNonZero) taken = o.rt.preferred_u16() != 0;
  if constexpr (W == When::External) taken = c.external_condition;

  // The link register is written whether or not the branch is taken (bisled).
  if constexpr (Link) r.rt = scalar((c.pc + 4) & c.lslr);

  r.is_branch = true;
  r.branch_taken = taken;
  if (!taken) return;
  r.next_pc = target & c.lslr & ~3u;
  // The interrupt feature bits act only on a taken branch.
  const bool disable = (d.flags & kFlagD) != 0;
  const bool enable = (d.flags & kFlagE) != 0;
  if (disable && enable)
    r.interrupts = InterruptChange::Undefined;
  else if (enable)
    r.interrupts = InterruptChange::Enable;
  else if (disable)
    r.interrupts = InterruptChange::Disable;
}

enum class Relation { Equal, Greater, LogicalGreater };

template <Relation R, bool Immediate>
void halt_if(const DecodedInsn& d, const Operands& o, const ExecContext&, ExecResult& r) {
  const std::uint32_t a = o.ra.preferred_u32();
  const std::uint32_t b = Immediate ? static_cast<std::uint32_t>(d.imm) : o.rb.preferred_u32();
  bool halt = false;
  if constexpr (R == Relation::Equal) halt = a == b;
  if constexpr (R == Relation::Greater) halt = s32_of(a) > s32_of(b);
  if constexpr (R == Relation::LogicalGreater) halt = a > b;
  if (halt) r.stop = StopKind::Halt;
}

}  // namespace

void register_branch(HandlerTable& table) {
  using enum Opcode;
  using T = Target;
  using W = When;
  set(table, i_br, branch<T::Relative, W::Always, false>);
  set(table, i_bra, branch<T::Absolute, W::Always, false>);
  set(table, i_brsl, branch<T::Relative, W::Always, true>);
  set(table, i_brasl, branch<T::Absolute, W::Always, true>);
  set(table, i_brz, branch<T::Relative, W::WordZero, false>);
  set(table, i_brnz, branch<T::Relative, W::WordNonZero, false>);
  set(table, i_brhz, branch<T::Relative, W::HalfZero, false>);
  set(table, i_brhnz, branch<T::Relative, W::HalfNonZero, false>);
  set(table, i_bi, branch<T::Indirect, W::Always, false>);
  set(table, i_bisl, branch<T::Indirect, W::Always, true>);
  set(table, i_bisled, branch<T::Indirect, W::External, true>);
  set(table, i_biz, branch<T::Indirect, W::WordZero, false>);
  set(table, i_binz, branch<T::Indirect, W::WordNonZero, false>);
  set(table, i_bihz, branch<T::Indirect, W::HalfZero, false>);
  set(table, i_bihnz, branch<T::Indirect, W::HalfNonZero, false>);
  set(table, i_iret, branch<T::Srr0, W::Always, false>);

  set(table, i_heq, halt_if<Relation::Equal, false>);
  set(table, i_heqi, halt_if<Relation::Equal, true>);
  set(table, i_hgt, halt_if<Relation::Greater, false>);
  set(table, i_hgti, halt_if<Relation::Greater, true>);
  set(table, i_hlgt, halt_if<Relation::LogicalGreater, false>);
  set(table, i_hlgti, halt_if<Relation::LogicalGreater, true>);
}

}  // namespace spu::detail
