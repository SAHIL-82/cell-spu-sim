#pragma once

// The whole public API, for downstream tools. Link the CMake target spu::spu.
//
//   spu::Machine           1-8 SPEs on one clock (machine.hpp)
//   spu::load_elf          SPU ELF32 loader (elf_loader.hpp, Machine::load_elf)
//   spu::CycleObserver     the event stream (observer.hpp)
//   spu::TimingCollector   spu_timing-style report (report.hpp)
//   spu::JsonlTraceWriter, spu::Rpcs3TraceWriter (trace.hpp)
//   spu::decode, disassemble, insn_info, spu::enc  the instruction table
#include "spu/channels.hpp"
#include "spu/elf_loader.hpp"
#include "spu/encoder.hpp"
#include "spu/exec.hpp"
#include "spu/isa.hpp"
#include "spu/machine.hpp"
#include "spu/observer.hpp"
#include "spu/report.hpp"
#include "spu/trace.hpp"
#include "spu/version.hpp"
