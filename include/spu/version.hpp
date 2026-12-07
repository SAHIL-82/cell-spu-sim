#pragma once

#include <string_view>

namespace spu {

// Library version, as set by the CMake project.
std::string_view version() noexcept;

}  // namespace spu
