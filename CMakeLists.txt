cmake_minimum_required(VERSION 3.18)
project(ClockKioskDisplay VERSION 0.2.0 LANGUAGES CXX)

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
pkg_check_modules(CAIRO REQUIRED IMPORTED_TARGET cairo)
pkg_check_modules(PANGOCAIRO REQUIRED IMPORTED_TARGET pangocairo)
pkg_check_modules(CURL REQUIRED IMPORTED_TARGET libcurl)

add_executable(clock-kiosk-display src/main.cpp)
set_target_properties(clock-kiosk-display PROPERTIES
    CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES CXX_EXTENSIONS NO)
target_compile_options(clock-kiosk-display PRIVATE -Wall -Wextra -Wpedantic)
target_compile_definitions(clock-kiosk-display PRIVATE CLOCK_DISPLAY_VERSION="${PROJECT_VERSION}")
target_link_libraries(clock-kiosk-display PRIVATE
    PkgConfig::SDL2 PkgConfig::CAIRO PkgConfig::PANGOCAIRO PkgConfig::CURL)

include(CTest)
if(BUILD_TESTING)
    add_test(NAME version COMMAND clock-kiosk-display --version)
    set_tests_properties(version PROPERTIES PASS_REGULAR_EXPRESSION "clock-kiosk-display ${PROJECT_VERSION}")
endif()
