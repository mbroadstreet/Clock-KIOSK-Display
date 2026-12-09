#include <iostream>
#include <string_view>

int main(int argc, char* argv[]) {
    if (argc == 2 && std::string_view{argv[1]} == "--version") {
        std::cout << "clock-kiosk-display " << CLOCK_DISPLAY_VERSION << '\n';
        return 0;
    }
    std::cerr << "M2 skeleton: only --version is implemented\n";
    return 1;
}
