// Writes the microbenchmark kernels as ELF files, and the dot product's input
// vectors (big-endian floats): spu_kernels <directory>.
#include <cstdio>
#include <fstream>
#include <string>

#include "e2e/kernels.hpp"

int main(int argc, char** argv) {
  if (argc != 2) {
    std::fputs("usage: spu_kernels <existing directory>\n", stderr);
    return 1;
  }
  using namespace spu::test;
  const auto write = [&](const char* name, const std::vector<std::uint8_t>& image) {
    std::ofstream file(std::string(argv[1]) + "/" + name, std::ios::binary);
    file.write(reinterpret_cast<const char*>(image.data()),
               static_cast<std::streamsize>(image.size()));
    return file.good();
  };
  const bool ok = write("dot.elf", dot_kernel().image) && write("dot_a.bin", dot_vector(dot_a)) &&
                  write("dot_b.bin", dot_vector(dot_b)) &&
                  write("loop_unhinted.elf", loop_kernel(false).image) &&
                  write("loop_hinted.elf", loop_kernel(true).image) &&
                  write("dp.elf", dp_kernel().image) && write("counter.elf", counter_kernel());
  return ok ? 0 : 1;
}
