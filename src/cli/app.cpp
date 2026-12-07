#include "app.hpp"

#include <fstream>
#include <istream>
#include <iterator>
#include <optional>
#include <ostream>
#include <utility>
#include <vector>

#include "debugger.hpp"
#include "number.hpp"

namespace spu::cli {
namespace {

constexpr const char* kUsage =
    "usage: spu_cli --elf=<path> [options]\n"
    "  --elf=<path>          load an SPU ELF into every SPE and start it\n"
    "  --elf=<n>:<path>      load into SPE n only (overrides the plain form)\n"
    "  --load-mem=<hex_ea>:<file>  copy a file into main storage first; repeatable\n"
    "  --profile=cell|celledp   (default cell)\n"
    "  --spes=1..8           (default 1)\n"
    "  --dram-latency=<cycles>  500..1000 (default 500)\n"
    "  --max-cycles=<N>      (default 100000000)\n"
    "  --interactive         read debugger commands from standard input\n"
    "  --trace-jsonl=<path>  every cycle event, one JSON object per line\n"
    "  --trace-rpcs3=<path>  one line per instruction; <path>.speN with several SPEs\n"
    "  --timing-report       print an spu_timing-style summary at the end\n";

struct Options {
  MachineConfig config;
  std::uint64_t max_cycles = 100'000'000;
  bool interactive = false;
  bool timing_report = false;
  std::string elf_all;
  std::array<std::string, kMaxSpes> elf;
  std::string jsonl, rpcs3;
  std::vector<std::pair<std::uint64_t, std::string>> memory;  // {EA, file}
};

std::optional<std::vector<std::uint8_t>> read_file(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  if (!file) return std::nullopt;
  std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(file),
                                  std::istreambuf_iterator<char>()};
  if (file.bad()) return std::nullopt;
  return bytes;
}

// Empty with a message on the first bad argument.
std::optional<Options> parse(std::span<const std::string> args, std::ostream& err) {
  Options o;
  for (const std::string& a : args) {
    const std::size_t eq = a.find('=');
    const std::string key = a.substr(0, eq);
    const std::string value = eq == std::string::npos ? "" : a.substr(eq + 1);
    const auto bad = [&] {
      err << "bad argument: " << a << "\n" << kUsage;
      return std::nullopt;
    };
    if (a == "--interactive") {
      o.interactive = true;
    } else if (a == "--timing-report") {
      o.timing_report = true;
    } else if (value.empty()) {
      return bad();
    } else if (key == "--profile") {
      if (value != "cell" && value != "celledp") return bad();
      o.config.profile = value == "cell" ? Profile::Cell : Profile::CellEdp;
    } else if (key == "--spes") {
      const auto n = number(value);
      if (!n || *n < 1 || *n > kMaxSpes) return bad();
      o.config.spe_count = static_cast<unsigned>(*n);
    } else if (key == "--dram-latency") {
      const auto n = number(value);
      if (!n || *n < timing::kDramLatencyMin || *n > timing::kDramLatencyMax) return bad();
      o.config.interconnect.dram_latency = static_cast<unsigned>(*n);
    } else if (key == "--max-cycles") {
      const auto n = number(value);
      if (!n) return bad();
      o.max_cycles = *n;
    } else if (key == "--elf") {
      if (value.size() > 2 && value[1] == ':' && value[0] >= '0' && value[0] <= '7')
        o.elf[static_cast<unsigned>(value[0] - '0')] = value.substr(2);
      else
        o.elf_all = value;
    } else if (key == "--load-mem") {
      // The address is hexadecimal, with or without 0x.
      const std::size_t colon = value.find(':');
      if (colon == std::string::npos || colon + 1 == value.size()) return bad();
      std::string_view digits = std::string_view(value).substr(0, colon);
      if (digits.starts_with("0x") || digits.starts_with("0X")) digits.remove_prefix(2);
      const auto ea = number("0x" + std::string(digits));
      if (!ea) return bad();
      o.memory.emplace_back(*ea, value.substr(colon + 1));
    } else if (key == "--trace-jsonl") {
      o.jsonl = value;
    } else if (key == "--trace-rpcs3") {
      o.rpcs3 = value;
    } else {
      return bad();
    }
  }
  for (unsigned i = o.config.spe_count; i < kMaxSpes; ++i)
    if (!o.elf[i].empty()) {
      err << "--elf names SPE " << i << " but --spes=" << o.config.spe_count << "\n";
      return std::nullopt;
    }
  return o;
}

}  // namespace

int run_app(std::span<const std::string> args, std::istream& in, std::ostream& out,
            std::ostream& err) {
  for (const std::string& a : args)
    if (a == "--help" || a == "-h") {
      out << kUsage;
      return 0;
    }
  const auto o = parse(args, err);
  if (!o) return 1;
  auto machine = Machine::create(o->config);
  if (!machine) {
    err << "invalid machine configuration\n";
    return 1;
  }
  const unsigned spes = machine->spe_count();

  // Observers are attached before loading, so that the loader is traced.
  std::ofstream jsonl_file;
  std::optional<JsonlTraceWriter> jsonl;
  if (!o->jsonl.empty()) {
    jsonl_file.open(o->jsonl, std::ios::binary);
    if (!jsonl_file) {
      err << "cannot write " << o->jsonl << "\n";
      return 1;
    }
    jsonl.emplace(jsonl_file, o->config.profile, spes);
    machine->add_observer(*jsonl);
  }
  std::array<std::ofstream, kMaxSpes> rpcs3_files;
  Rpcs3TraceWriter rpcs3;
  if (!o->rpcs3.empty()) {
    for (unsigned i = 0; i < spes; ++i) {
      const std::string path = spes == 1 ? o->rpcs3 : o->rpcs3 + ".spe" + std::to_string(i);
      rpcs3_files[i].open(path, std::ios::binary);
      if (!rpcs3_files[i]) {
        err << "cannot write " << path << "\n";
        return 1;
      }
      rpcs3.set_stream(i, rpcs3_files[i]);
    }
    machine->add_observer(rpcs3);
  }
  TimingCollector timing;
  if (o->timing_report) machine->add_observer(timing);
  Debugger debugger(*machine, out, o->max_cycles);

  // In command-line order, so a later file wins where two overlap.
  for (const auto& [ea, path] : o->memory) {
    const auto bytes = read_file(path);
    if (!bytes) {
      err << "cannot read " << path << "\n";
      return 1;
    }
    if (!machine->write_storage(ea, *bytes)) {
      err << path << ": " << bytes->size() << " bytes at 0x" << std::hex << ea << std::dec
          << " do not fit in storage\n";
      return 1;
    }
  }

  bool loaded = false;
  for (unsigned i = 0; i < spes; ++i) {
    const std::string& path = o->elf[i].empty() ? o->elf_all : o->elf[i];
    if (path.empty()) continue;
    const auto image = read_file(path);
    if (!image) {
      err << "cannot read " << path << "\n";
      return 1;
    }
    const ElfError error = machine->load_elf(i, *image);
    if (error != ElfError::Ok) {
      err << path << ": " << to_string(error) << "\n";
      return 1;
    }
    machine->start(i);
    loaded = true;
  }
  if (!loaded) {
    err << "no program: give --elf\n" << kUsage;
    return 1;
  }

  int code = 0;
  if (o->interactive) {
    out << "cycle debugger; 'help' lists commands\n";
    debugger.repl(in, true);
  } else {
    if (debugger.run(~std::uint64_t{0}) == Debugger::Halt::MaxCycles) {
      out << "stopped by --max-cycles\n";
      code = 2;
    }
    out << "ran " << machine->cycle() << " cycles\n";
    for (unsigned i = 0; i < spes; ++i)
      out << "SPE " << i << ": pc 0x" << std::hex << machine->spe(i).pc << " status 0x"
          << machine->spe(i).status << std::dec << "\n";
  }
  if (o->timing_report) out << format_timing_report(timing, spes, o->config.profile);
  // A trace cut short by a full disk must not look complete.
  bool written = !jsonl_file.is_open() || jsonl_file.flush().good();
  for (std::ofstream& file : rpcs3_files)
    written = written && (!file.is_open() || file.flush().good());
  if (!written) {
    err << "error writing a trace file\n";
    return 1;
  }
  return code;
}

}  // namespace spu::cli
