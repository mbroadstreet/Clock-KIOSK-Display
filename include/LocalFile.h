#pragma once

#include <cstddef>
#include <filesystem>
#include <string>

namespace clockdisplay {
// Open nonblocking, confirm the opened descriptor is a regular file, and bound reads.
std::string read_local_file(const std::filesystem::path& path, std::size_t limit);
}
