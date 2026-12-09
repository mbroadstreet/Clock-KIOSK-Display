#pragma once

#include "ClockWeatherEngine.h"

#include <cstdlib>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <stdexcept>

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(#expr " (line " + std::to_string(__LINE__) + ")"); } while (false)

namespace test {
using namespace clockdisplay;
using namespace std::chrono;
struct Test {
    const char* name;
    void (*run)();
};
inline int run(std::initializer_list<Test> tests) {
    unsigned failures = 0;
    for (const auto& item : tests) {
        try { item.run(); std::cout << "PASS " << item.name << '\n'; }
        catch (const std::exception& e) { ++failures; std::cerr << "FAIL " << item.name << ": " << e.what() << '\n'; }
    }
    std::cout << tests.size() - failures << '/' << tests.size() << " cases passed\n";
    return failures ? 1 : 0;
}
template <class F> void rejects(F action, std::string_view expected) {
    try { action(); }
    catch (const std::exception& e) { CHECK(std::string_view(e.what()).find(expected) != std::string_view::npos); return; }
    throw std::runtime_error("expected rejection: " + std::string(expected));
}
class Workspace {
public:
    Workspace() {
        auto pattern = (std::filesystem::current_path() / "clock-test-XXXXXX").string();
        if (!::mkdtemp(pattern.data())) throw std::runtime_error("mkdtemp failed");
        dir = pattern;
    }
    Workspace(const Workspace&) = delete;
    Workspace& operator=(const Workspace&) = delete;
    ~Workspace() { std::error_code ec; std::filesystem::remove_all(dir, ec); }
    std::filesystem::path write(const char* name, std::string_view text) const {
        const auto path = dir / name;
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.close();
        if (!out) throw std::runtime_error("fixture write failed");
        return path;
    }
    std::filesystem::path dir;
};
inline WallTime utc(int y, int m, int d, int hour = 0, int min = 0, int sec = 0) {
    return WallTime(seconds(days_since_epoch({y, m, d}) * 86400 + hour * 3600 + min * 60 + sec));
}
class FakeClock final : public IClock {
public:
    WallTime wall = utc(2026, 12, 9, 4, 15, 50);
    MonoTime mono{};
    int offset = 0;
    ClockSample sample() const override {
        auto result = local_sample(wall + seconds(offset), mono);
        result.wall = wall;
        result.utc_offset_seconds = offset;
        return result;
    }
    void advance(WallTime::duration dt) { wall += dt; mono += dt; }
};
}
