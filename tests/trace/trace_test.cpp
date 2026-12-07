// The exporters and the report on a program small enough to work out by hand,
// and spu_cli driven through run_app.
#include <gtest/gtest.h>

#include <bit>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

#include "app.hpp"
#include "debugger.hpp"
#include "e2e/kernels.hpp"
#include "spu/spu.hpp"

using namespace spu;
using namespace spu::test;
using enum spu::Opcode;

namespace {

// il $3,5 ; lnop ; ai $4,$3,1 ; stop
std::vector<std::uint8_t> tiny() {
  Assembler a;
  a.il(3, 5);
  a.emit(enc::rr(i_lnop));
  a.emit(enc::ri10(i_ai, 4, 3, 1));
  a.stop();
  return a.elf();
}

std::vector<std::string> lines(const std::string& text) {
  std::vector<std::string> out;
  std::istringstream in(text);
  for (std::string line; std::getline(in, line);) out.push_back(line);
  return out;
}

void clock_to_stop(Machine& m) {
  for (unsigned k = 0; k < 1000; ++k) {
    m.step_cycle();
    if ((m.spe(0).status & status::kRunning) == 0 && m.pipeline(0).inflight.empty()) return;
  }
  FAIL() << "did not stop";
}

std::filesystem::path scratch(const char* name) {
  return std::filesystem::path(::testing::TempDir()) / name;
}

std::string slurp(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream out;
  out << in.rdbuf();
  return out.str();
}

struct Cli {
  int code = 0;
  std::string out, err;
};

Cli run_cli(const std::vector<std::string>& args, const std::string& input = {}) {
  std::istringstream in(input);
  std::ostringstream out, err;
  const int code = cli::run_app(args, in, out, err);
  return {code, out.str(), err.str()};
}

std::string elf_file(const char* name, const std::vector<std::uint8_t>& image) {
  const auto path = scratch(name);
  std::ofstream(path, std::ios::binary)
      .write(reinterpret_cast<const char*>(image.data()),
             static_cast<std::streamsize>(image.size()));
  return path.string();
}

bool contains(const std::string& text, const std::string& part) {
  return text.find(part) != std::string::npos;
}

}  // namespace

TEST(Rpcs3Trace, OneLinePerInstructionWithTheNewRegisterValue) {
  Machine m = Machine::create({}).value();
  std::ostringstream out;
  Rpcs3TraceWriter writer;
  writer.set_stream(0, out);
  m.add_observer(writer);
  ASSERT_EQ(m.load_elf(0, tiny()), ElfError::Ok);
  m.start(0);
  clock_to_stop(m);
  // Words assembled by hand from the instruction formats.
  EXPECT_EQ(lines(out.str()),
            (std::vector<std::string>{
                "00000 40800283 il r003=00000005000000050000000500000005",
                "00004 00200000 lnop",
                "00008 1c004184 ai r004=00000006000000060000000600000006",
                "0000c 00000000 stop"}));
}

TEST(JsonlTrace, HeaderThenOneObjectPerEvent) {
  Machine m = Machine::create({}).value();
  std::ostringstream out;
  JsonlTraceWriter writer(out, Profile::Cell, 1);
  EventRecorder log;
  m.add_observer(writer);
  m.add_observer(log);
  ASSERT_EQ(m.load_elf(0, tiny()), ElfError::Ok);
  m.start(0);
  clock_to_stop(m);
  const auto text = lines(out.str());
  ASSERT_EQ(text.size(), log.events.size() + 1);
  EXPECT_EQ(text[0], R"({"schema":"spu-trace","version":1,"profile":"cell","spes":1})");
  for (const std::string& line : text) {
    EXPECT_EQ(line.front(), '{');
    EXPECT_EQ(line.back(), '}');
    EXPECT_FALSE(contains(line, "unknown")) << line;
  }
  CycleEvent deny;
  deny.spe = 0;
  deny.comp = Component::Ls;
  deny.kind = EventKind::LsDeny;
  deny.pc = 0x120;
  deny.seq = 311;
  deny.args = {static_cast<std::uint64_t>(LsClient::Load),
               static_cast<std::uint64_t>(LsClient::Dma), 0x400, 0};
  std::ostringstream one;
  JsonlTraceWriter again(one, Profile::CellEdp, 2);
  again.on_event(deny);
  EXPECT_EQ(lines(one.str()).at(1),
            R"({"c":0,"spe":0,"comp":"ls","kind":"ls_deny","seq":311,"pc":"0x120",)"
            R"("insn":"0x0","flags":0,"loser":"load","winner":"dma","address":"0x400"})");
}

// A repeated key would silently replace the first in most JSON readers.
TEST(JsonlTrace, NoKindRepeatsAKey) {
  for (unsigned k = 0; k <= static_cast<unsigned>(EventKind::SnoopInvalidate); ++k) {
    std::ostringstream out;
    JsonlTraceWriter writer(out, Profile::Cell, 1);
    CycleEvent e;
    e.kind = static_cast<EventKind>(k);
    writer.on_event(e);
    const std::string line = lines(out.str()).at(1);
    std::set<std::string> keys;
    // A key is a quoted string followed by a colon.
    for (std::size_t end = line.find("\":"); end != std::string::npos;
         end = line.find("\":", end + 1)) {
      const std::size_t start = line.rfind('"', end - 1);
      EXPECT_TRUE(keys.insert(line.substr(start + 1, end - start - 1)).second) << line;
    }
  }
}

// il and lnop dual issue; ai waits for il (2 cycles); stop.
TEST(TimingReport, CountsIssueAndStallCycles) {
  Machine m = Machine::create({}).value();
  TimingCollector timing;
  m.add_observer(timing);
  ASSERT_EQ(m.load_elf(0, tiny()), ElfError::Ok);
  m.start(0);
  clock_to_stop(m);
  const SpeTiming& t = timing.spe(0);
  EXPECT_EQ(t.retired, 4u);
  EXPECT_EQ(t.dual_cycles, 2u);  // il+lnop, then ai+stop
  EXPECT_EQ(t.single_cycles, 0u);
  EXPECT_EQ(t.at(LostCycle::RawHazard), 1u);  // ai one cycle after il
  EXPECT_EQ(t.at(LostCycle::Startup), 15u);   // the first 15-cycle fetch
  std::uint64_t sum = t.single_cycles + t.dual_cycles;
  for (const std::uint64_t n : t.lost) sum += n;
  EXPECT_EQ(sum, t.cycles);
  const std::string report = format_timing_report(timing, 1, Profile::Cell);
  EXPECT_TRUE(contains(report, "retired instructions  4"));
  EXPECT_TRUE(contains(report, "dual-issue rate       100.0%"));
  for (const char* cause : {"RAW hazard", "pipe/alignment conflict", "FPD issue freeze",
                            "branch mispredict", "HBR stall", "LS DMA contention",
                            "channel block", "5-cycle channel retry", "ILB starvation"})
    EXPECT_TRUE(contains(report, cause)) << cause;
}

// ref: a second access to a channel within 5 cycles is retried: 20 cycles from
// the first access to the reissue (ARCHITECTURE.md, Phase 5 rules).
TEST(TimingReport, ChargesTheChannelRetryItsFlushAndRefill) {
  Assembler a;
  a.wrch(22, 3);
  a.wrch(22, 3);
  a.stop();
  Machine m = Machine::create({}).value();
  TimingCollector timing;
  m.add_observer(timing);
  ASSERT_EQ(m.load_elf(0, a.elf()), ElfError::Ok);
  m.start(0);
  clock_to_stop(m);
  EXPECT_EQ(timing.spe(0).at(LostCycle::ChannelRetry), 19u);
  EXPECT_EQ(timing.spe(0).at(LostCycle::BranchMispredict), 0u);
}

TEST(Debugger, StepsInspectsAndBreaks) {
  const LoopKernel k = loop_kernel(true);
  Machine m = Machine::create({}).value();
  std::ostringstream out;
  cli::Debugger d(m, out, 100000);
  ASSERT_EQ(m.load_elf(0, k.image), ElfError::Ok);
  m.start(0);
  const auto output = [&](const std::string& command) {
    out.str("");
    EXPECT_TRUE(d.command(command));
    return out.str();
  };
  EXPECT_TRUE(contains(output("sc"), "cycle 1 completed"));
  EXPECT_TRUE(contains(output("inspect-ls"), "memdec"));
  EXPECT_TRUE(contains(output("inspect-pipe"), "stall ilb_empty"));
  output("break " + std::to_string(k.branch));
  EXPECT_TRUE(contains(output("run"), "breakpoint"));
  EXPECT_FALSE(m.pipeline(0).inflight.empty());
  EXPECT_TRUE(contains(output("inspect-pipe 0"), "brnz"));
  EXPECT_TRUE(contains(output("inspect-ls 0"), "HBR: ready"));
  EXPECT_TRUE(contains(output("inspect-mfc"), "SPU queue 0/16"));
  EXPECT_TRUE(contains(output("inspect-eib"), "CCW1: idle"));
  EXPECT_TRUE(contains(output("inspect-regs 0 r3..r4"), "r4  "));
  EXPECT_TRUE(contains(output("disasm 0 0 1"), "il"));
  EXPECT_TRUE(contains(output("si 3"), "retired "));
  EXPECT_TRUE(contains(output("inspect-pipe 7"), "no SPE 7"));
  EXPECT_TRUE(contains(output("sc x"), "bad number"));
  EXPECT_TRUE(contains(output("frob"), "unknown command"));
  output("delete " + std::to_string(k.branch));
  EXPECT_TRUE(contains(output("run"), "machine is idle"));
  EXPECT_FALSE(d.command("quit"));
}

TEST(Debugger, SteppingStopsAndSaysWhy) {
  Machine m = Machine::create({Profile::Cell, 2, {}, {}}).value();
  std::ostringstream out;
  cli::Debugger d(m, out, 2000);
  ASSERT_EQ(m.load_elf(0, loop_kernel(false).image), ElfError::Ok);  // 2123 cycles
  ASSERT_EQ(m.load_elf(1, tiny()), ElfError::Ok);
  m.start(0);
  m.start(1);
  d.command("si 100 1");
  EXPECT_TRUE(contains(out.str(), "SPE 1 is not running"));
  EXPECT_LT(m.cycle(), 100u);  // SPE 0 is not run on to its end
  out.str("");
  d.command("delete");
  EXPECT_TRUE(contains(out.str(), "usage: delete <pc>"));
  for (const char* command : {"sc 5000", "sc", "si", "run"}) {
    out.str("");
    d.command(command);
    EXPECT_TRUE(contains(out.str(), "reached --max-cycles")) << command;
    EXPECT_EQ(m.cycle(), 2000u);
  }
}

TEST(Debugger, ViewsInFlightDma) {
  Machine m = Machine::create({}).value();
  std::ostringstream out;
  cli::Debugger d(m, out, 100000);
  ASSERT_EQ(m.load_elf(0, dot_kernel().image), ElfError::Ok);
  m.start(0);
  d.command("sc 200");
  out.str("");
  d.command("inspect-mfc");
  d.command("inspect-eib");
  EXPECT_TRUE(contains(out.str(), "op 0x40"));
  EXPECT_TRUE(contains(out.str(), " get SPE0 "));
}

TEST(Cli, LoadMemPreloadsMainStorageForTheDotKernel) {
  const std::string elf = elf_file("dot.elf", dot_kernel().image);
  const std::string a = elf_file("dot_a.bin", dot_vector(dot_a));
  const std::string b = elf_file("dot_b.bin", dot_vector(dot_b));
  std::uint32_t dot = 0;
  for (std::uint32_t i = 0; i < kChunks * kChunkBytes / 4; ++i) dot += dot_a(i) * dot_b(i);
  std::ostringstream lane;
  lane << std::hex << std::bit_cast<std::uint32_t>(static_cast<float>(dot));
  // With and without 0x.
  const Cli session = run_cli({"--elf=" + elf, "--load-mem=0x10000:" + a,
                               "--load-mem=20000:" + b, "--interactive"},
                              "run\ninspect-regs r10\nquit\n");
  ASSERT_EQ(session.code, 0) << session.err;
  const std::string word = lane.str();
  EXPECT_TRUE(contains(session.out, "r10  " + word + " " + word + " " + word + " " + word))
      << session.out;

  const std::string empty = elf_file("empty.bin", {});
  for (const std::string& bad :
       {std::string("--load-mem=10000"), std::string("--load-mem=10000:"),
        std::string("--load-mem=zz:") + a, std::string("--load-mem=:") + a,
        std::string("--load-mem=0:/nonexistent"), std::string("--load-mem=fff00:") + a})
    EXPECT_EQ(run_cli({"--elf=" + elf, bad}).code, 1) << bad;
  EXPECT_EQ(run_cli({"--elf=" + elf, "--load-mem=0:" + empty}).code, 0);
}

// Observation never changes behaviour: all exporters on, or none.
TEST(Cli, TracingDoesNotChangeTheCycleCount) {
  const std::string elf = elf_file("counter.elf", counter_kernel());
  const auto jsonl = scratch("t.jsonl"), rpcs3 = scratch("t.rpcs3");
  const Cli quiet = run_cli({"--elf=" + elf, "--spes=2"});
  const Cli traced = run_cli({"--elf=" + elf, "--spes=2", "--trace-jsonl=" + jsonl.string(),
                          "--trace-rpcs3=" + rpcs3.string(), "--timing-report"});
  ASSERT_EQ(quiet.code, 0) << quiet.err;
  ASSERT_EQ(traced.code, 0) << traced.err;
  EXPECT_EQ(traced.out.substr(0, quiet.out.size()), quiet.out);
  EXPECT_TRUE(contains(traced.out, "SPE 1\n  total cycles"));
  EXPECT_TRUE(contains(slurp(jsonl), "\"kind\":\"snoop_invalidate\""));
  EXPECT_TRUE(contains(slurp(rpcs3.string() + ".spe1"), " wrch\n"));
}

TEST(Cli, FlagsInteractiveModeAndErrors) {
  const std::string elf = elf_file("tiny.elf", tiny());
  const Cli session = run_cli({"--elf=0:" + elf, "--profile=celledp", "--dram-latency=700",
                           "--interactive"},
                          "run\ninspect-regs r4\nquit\n");
  EXPECT_EQ(session.code, 0) << session.err;
  EXPECT_TRUE(contains(session.out, "r4  00000006"));
  EXPECT_EQ(run_cli({"--elf=" + elf, "--max-cycles=3"}).code, 2);
  EXPECT_EQ(run_cli({"--elf=" + elf, "--max-cycles=0x3"}).code, 2);
  for (const std::vector<std::string>& bad :
       {std::vector<std::string>{}, {"--elf=/nonexistent"}, {"--elf=" + elf, "--spes=9"},
        {"--elf=" + elf, "--dram-latency=499"}, {"--elf=" + elf, "--profile=ps3"},
        {"--elf=1:" + elf}, {"--elf=" + elf, "--max-cycles=12x"}, {"--bogus"}})
    EXPECT_EQ(run_cli(bad).code, 1);
}
