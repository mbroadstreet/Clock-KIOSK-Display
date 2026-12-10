// Disposable native child for the controller ABI tests; never opens a display.
#include <csignal>
#include <cstdlib>
#include <fstream>
#include <unistd.h>

int main() {
    if (std::getenv("CLOCK_TEST_IGNORE_TERM")) std::signal(SIGTERM, SIG_IGN);
    if (std::getenv("CLOCK_TEST_FAST_EXIT")) return 23;
    if (std::getenv("CLOCK_TEST_RESIDUAL")) {
        const auto child = fork();
        if (child < 0) return 2;
        if (child > 0) {
            std::ofstream out("descendant.pid");
            out << child << '\n';
            out.close();
            if (!out) return 2;
        }
    }
    for (;;) pause();
}
