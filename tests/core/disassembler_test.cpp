#include <gtest/gtest.h>

#include "references/tsv.hpp"
#include "spu/encoder.hpp"

using namespace spu;
using spu::test::num;
using spu::test::read_tsv;
using enum spu::Opcode;

namespace {
std::string dis(std::uint32_t word, std::uint32_t pc = 0,
                AliasStyle style = AliasStyle::Preferred) {
  return disassemble(word, pc, kDefaultLslr, style);
}
std::string first_token(const std::string& s) { return s.substr(0, s.find(' ')); }
}  // namespace

TEST(Disassembler, EveryInstructionPrintsItsTableMnemonic) {
  for (const auto& r : read_tsv("opcodes.tsv")) {
    const std::uint32_t word = (num(r.at("opcode11")) << 21) | (1u << 14) | (2u << 7) | 3u;
    const std::string text = dis(word, 0, AliasStyle::Canonical);
    // hbr, sync and the indirect branches may gain a suffix from the bits set here.
    EXPECT_TRUE(first_token(text).starts_with(r.at("mnemonic"))) << text;
  }
}

TEST(Disassembler, RegisterForms) {
  EXPECT_EQ(dis(0x18014203), "a $3,$4,$5");
  EXPECT_EQ(dis(0x8020C104), "selb $1,$2,$3,$4");
  EXPECT_EQ(dis(0xB020C104), "shufb $1,$2,$3,$4");
  EXPECT_EQ(dis(enc::rr(i_clz, 1, 2)), "clz $1,$2");
  EXPECT_EQ(dis(enc::rr(i_stqx, 1, 2, 3)), "stqx $1,$2,$3");
  EXPECT_EQ(dis(enc::rr(i_heq, 0, 2, 3)), "heq $2,$3");
  EXPECT_EQ(dis(enc::rr(i_stopd, 1, 2, 3)), "stopd $1,$2,$3");
  EXPECT_EQ(dis(enc::rr(i_fscrwr, 0, 5)), "fscrwr $5");
  EXPECT_EQ(dis(enc::rr(i_fscrrd, 5)), "fscrrd $5");
  EXPECT_EQ(dis(enc::rr(i_rdch, 3, 29)), "rdch $3,$ch29");
  EXPECT_EQ(dis(enc::rr(i_wrch, 3, 28)), "wrch $ch28,$3");
  EXPECT_EQ(dis(enc::rr(i_rchcnt, 3, 0)), "rchcnt $3,$ch0");
  EXPECT_EQ(dis(enc::rr(i_mfspr, 3, 2)), "mfspr $3,$sp2");
  EXPECT_EQ(dis(enc::rr(i_mtspr, 3, 2)), "mtspr $sp2,$3");
  EXPECT_EQ(dis(0x40200000), "nop");
  EXPECT_EQ(dis(0x00200000), "lnop");
  EXPECT_EQ(dis(0x00002000), "stop 8192");
}

TEST(Disassembler, ImmediatesAreSignedUnsignedOrScaled) {
  EXPECT_EQ(dis(enc::ri10(i_ai, 1, 2, -512)), "ai $1,$2,-512");
  EXPECT_EQ(dis(enc::ri10(i_lqd, 2, 1, 1)), "lqd $2,16($1)");
  EXPECT_EQ(dis(enc::ri10(i_stqd, 2, 1, -512)), "stqd $2,-8192($1)");
  EXPECT_EQ(dis(enc::ri7(i_cwd, 3, 1, -4)), "cwd $3,-4($1)");
  EXPECT_EQ(dis(enc::ri7(i_rotmi, 3, 4, -5)), "rotmi $3,$4,-5");
  EXPECT_EQ(dis(enc::ri16(i_il, 3, -1)), "il $3,-1");
  EXPECT_EQ(dis(enc::ri16(i_ilh, 3, -1)), "ilh $3,65535");
  EXPECT_EQ(dis(enc::ri16(i_ilhu, 3, 0x8000)), "ilhu $3,32768");
  EXPECT_EQ(dis(enc::ri16(i_iohl, 3, 0xFFFF)), "iohl $3,65535");
  EXPECT_EQ(dis(enc::ri16(i_fsmbi, 3, 0x8001)), "fsmbi $3,32769");
  EXPECT_EQ(dis(enc::ri18(i_ila, 3, 0x3FFFF)), "ila $3,262143");
  EXPECT_EQ(dis(enc::ri8(i_cflts, 1, 2, 173)), "cflts $1,$2,0");
  EXPECT_EQ(dis(enc::ri8(i_cuflt, 1, 2, 150)), "cuflt $1,$2,5");
  EXPECT_EQ(dis(enc::ri7(i_dftsv, 1, 2, 0x7F)), "dftsv $1,$2,127");
}

TEST(Disassembler, AddressesResolveAgainstPcAndWrap) {
  EXPECT_EQ(dis(0x327FFF80, 0x100), "br 0x000fc");
  EXPECT_EQ(dis(enc::ri16(i_br, 0, -1), 0), "br 0x3fffc");
  EXPECT_EQ(dis(enc::ri16(i_brsl, 0, 4), 0x100), "brsl $0,0x00110");
  EXPECT_EQ(dis(enc::ri16(i_brz, 3, 4), 0x100), "brz $3,0x00110");
  EXPECT_EQ(dis(enc::ri16(i_bra, 0, 0x100), 0x5000), "bra 0x00400");
  EXPECT_EQ(dis(enc::ri16(i_lqa, 3, -4), 0), "lqa $3,0x3fff0");
  EXPECT_EQ(dis(enc::ri16(i_stqr, 3, 8), 0x40), "stqr $3,0x00060");
  EXPECT_EQ(dis(enc::lbt(i_hbrr, 4, 16), 0x100), "hbrr 0x00110,0x00140");
  EXPECT_EQ(dis(enc::lbt(i_hbra, -1, 16), 0x100), "hbra 0x000fc,0x00040");
  EXPECT_EQ(dis(enc::lbti(i_hbr, 2, 7), 0x100), "hbr 0x00108,$7");
}

TEST(Disassembler, ModifierForms) {
  const auto flagged = [](std::uint32_t w, std::uint8_t f) { return enc::with_flags(w, f); };
  EXPECT_EQ(dis(enc::rr(i_bi, 0, 5)), "bi $5");
  EXPECT_EQ(dis(flagged(enc::rr(i_bi, 0, 5), kFlagD)), "bid $5");
  EXPECT_EQ(dis(flagged(enc::rr(i_bi, 0, 5), kFlagE)), "bie $5");
  EXPECT_EQ(dis(flagged(enc::rr(i_biz, 1, 5), kFlagD)), "bizd $1,$5");
  EXPECT_EQ(dis(flagged(enc::rr(i_binz, 1, 5), kFlagE)), "binze $1,$5");
  EXPECT_EQ(dis(flagged(enc::rr(i_bihnz, 1, 5), kFlagD)), "bihnzd $1,$5");
  EXPECT_EQ(dis(flagged(enc::rr(i_bisled, 1, 5), kFlagE)), "bislede $1,$5");
  EXPECT_EQ(dis(flagged(enc::rr(i_iret), kFlagE)), "irete");
  EXPECT_EQ(dis(flagged(enc::rr(i_sync), kFlagC)), "syncc");
  EXPECT_EQ(dis(enc::rr(i_sync)), "sync");
  EXPECT_EQ(dis(flagged(enc::lbti(i_hbr, 0, 0), kFlagP)), "hbrp");
  EXPECT_EQ(dis(flagged(enc::rr(i_bi, 0, 5), kFlagD | kFlagE)), "bide $5");
}

TEST(Disassembler, Aliases) {
  EXPECT_EQ(dis(enc::ri10(i_ori, 3, 4, 0)), "lr $3,$4");
  EXPECT_EQ(dis(enc::ri10(i_ori, 3, 4, 1)), "ori $3,$4,1");
  EXPECT_EQ(dis(enc::ri10(i_ori, 3, 4, 0), 0, AliasStyle::Canonical), "ori $3,$4,0");
  const auto all = [](std::uint32_t w) { return dis(w, 0, AliasStyle::All); };
  EXPECT_EQ(all(enc::rr(i_biz, 1, 2)), "bif $1,$2");
  EXPECT_EQ(all(enc::rr(i_binz, 1, 2)), "bit $1,$2");
  EXPECT_EQ(all(enc::rr(i_bihz, 1, 2)), "bihf $1,$2");
  EXPECT_EQ(all(enc::rr(i_bihnz, 1, 2)), "biht $1,$2");
  EXPECT_EQ(all(enc::with_flags(enc::rr(i_biz, 1, 2), kFlagD)), "bifd $1,$2");
  EXPECT_EQ(first_token(all(enc::rr(i_mtspr, 1, 2))), "syscall");
}

TEST(Disassembler, InvalidWord) {
  EXPECT_EQ(decode_opcode(0x00800000), Opcode::Invalid);  // slot 0x004 is unassigned
  EXPECT_EQ(dis(0x00800000), ".long 0x00800000");
}
