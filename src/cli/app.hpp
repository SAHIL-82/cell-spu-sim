#pragma once

#include <iosfwd>
#include <span>
#include <string>

namespace spu::cli {

// spu_cli's whole behaviour, so that tests can drive it. Returns the exit code:
// 0 finished, 1 bad usage or unreadable file, 2 stopped by --max-cycles.
int run_app(std::span<const std::string> args, std::istream& in, std::ostream& out,
            std::ostream& err);

}  // namespace spu::cli
