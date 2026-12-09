#include "LocalFile.h"

#include <cerrno>
#include <fcntl.h>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>

namespace clockdisplay {
std::string read_local_file(const std::filesystem::path& path, std::size_t limit) {
    struct File { int fd; ~File() { if (fd >= 0) ::close(fd); } } file{::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK)};
    auto fail = [&](const char* why) -> void { throw std::runtime_error(path.string() + ": " + why); };
    if (file.fd < 0) fail("cannot open local file");
    struct stat st{};
    if (::fstat(file.fd, &st) != 0 || !S_ISREG(st.st_mode)) fail("not a regular file");
    if (static_cast<unsigned long long>(st.st_size) > limit) fail("file too large");
    std::string result;
    char buf[4096];
    while (true) {
        const auto n = ::read(file.fd, buf, sizeof(buf));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) fail("read error");
        if (n == 0) return result;
        if (static_cast<std::size_t>(n) > limit - result.size()) fail("file too large");
        result.append(buf, static_cast<std::size_t>(n));
    }
}
}
