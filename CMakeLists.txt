cmake_minimum_required(VERSION 3.18)
project(ClockKioskDisplay VERSION 0.2.0 LANGUAGES CXX)

find_package(PkgConfig REQUIRED)
find_package(Python3 3.8 REQUIRED COMPONENTS Interpreter)
find_package(Threads REQUIRED)
pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
pkg_check_modules(CAIRO REQUIRED IMPORTED_TARGET cairo)
pkg_check_modules(PANGOCAIRO REQUIRED IMPORTED_TARGET pangocairo)
pkg_check_modules(CURL REQUIRED IMPORTED_TARGET libcurl)

function(clock_cpp target)
    set_target_properties(${target} PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES CXX_EXTENSIONS NO)
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
endfunction()

set(ICON_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/weather-icons/svg")
file(GLOB ICON_SVGS CONFIGURE_DEPENDS "${ICON_DIR}/*.svg")
set(BAKED_ICONS "${CMAKE_BINARY_DIR}/generated/BakedWeatherIcons.h")
add_custom_command(OUTPUT "${BAKED_ICONS}"
    COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tools/bake_weather_icons.py" "${ICON_DIR}" "${BAKED_ICONS}"
    DEPENDS tools/bake_weather_icons.py ${ICON_SVGS}
    VERBATIM)
add_custom_target(baked_weather_icons DEPENDS "${BAKED_ICONS}")

add_library(clock_core STATIC src/Config.cpp src/LocalFile.cpp src/Layout.cpp src/Strings.cpp
    src/WeatherModel.cpp src/FileWeatherProvider.cpp src/ClockWeatherEngine.cpp src/WeatherWorker.cpp)
# On a case-insensitive source mount, a normal -I makes our Strings.h
# shadow libc's <strings.h> (even from inside its extern "C" blocks).
target_compile_options(clock_core PUBLIC "SHELL:-iquote \"${CMAKE_CURRENT_SOURCE_DIR}/include\"")
target_include_directories(clock_core SYSTEM PRIVATE third_party)
target_link_libraries(clock_core PUBLIC Threads::Threads)
clock_cpp(clock_core)

add_library(clock_open_meteo STATIC src/OpenMeteoProvider.cpp)
target_link_libraries(clock_open_meteo PUBLIC clock_core PRIVATE PkgConfig::CURL)
target_include_directories(clock_open_meteo SYSTEM PRIVATE third_party)
target_compile_definitions(clock_open_meteo PRIVATE CLOCK_DISPLAY_VERSION="${PROJECT_VERSION}")
clock_cpp(clock_open_meteo)

add_library(clock_view STATIC src/Fonts.cpp src/ClockView.cpp src/VectorIcons.cpp "${BAKED_ICONS}")
add_dependencies(clock_view baked_weather_icons)
target_include_directories(clock_view PRIVATE "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(clock_view PUBLIC clock_core PkgConfig::PANGOCAIRO PkgConfig::CAIRO)
clock_cpp(clock_view)

add_library(clock_shell STATIC src/SdlShell.cpp)
target_link_libraries(clock_shell PUBLIC clock_view PkgConfig::SDL2)
clock_cpp(clock_shell)

add_executable(clock-kiosk-display src/main.cpp)
clock_cpp(clock-kiosk-display)
target_compile_definitions(clock-kiosk-display PRIVATE CLOCK_DISPLAY_VERSION="${PROJECT_VERSION}")
target_link_libraries(clock-kiosk-display PRIVATE clock_shell clock_open_meteo)
add_custom_command(TARGET clock-kiosk-display POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E create_symlink "$<TARGET_FILE_NAME:clock-kiosk-display>"
            "$<TARGET_FILE_DIR:clock-kiosk-display>/clock-pi-display" VERBATIM)

include(CTest)
if(BUILD_TESTING)
    # Exercised by the /dev/shm Python controller unittest, not by the display.
    add_executable(clock_controller_fixture tests/controller/owned_child.cpp)
    clock_cpp(clock_controller_fixture)

    add_test(NAME version COMMAND clock-kiosk-display --version)
    set_tests_properties(version PROPERTIES PASS_REGULAR_EXPRESSION "clock-kiosk-display ${PROJECT_VERSION}")

    function(clock_test name layer)
        add_executable(${name} "tests/${name}.cpp")
        clock_cpp(${name})
        target_link_libraries(${name} PRIVATE ${layer})
        add_test(NAME ${name} COMMAND ${name} ${ARGN})
        set_tests_properties(${name} PROPERTIES ENVIRONMENT "TZ=UTC" TIMEOUT 20)
    endfunction()
    set(FIXTURES "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
    clock_test(config_and_reload_tests clock_view)
    clock_test(layout_geometry_tests clock_core)
    clock_test(engine_clock_and_poll_tests clock_core)
    clock_test(file_weather_provider_tests clock_core "${FIXTURES}")
    clock_test(open_meteo_provider_tests clock_open_meteo "${FIXTURES}/spokane-reference.json")
    target_include_directories(open_meteo_provider_tests SYSTEM PRIVATE third_party)
    clock_test(pangocairo_render_tests clock_shell "${FIXTURES}/spokane-reference.json")
    set_tests_properties(pangocairo_render_tests PROPERTIES ENVIRONMENT "TZ=UTC;SDL_VIDEODRIVER=dummy")
    add_test(NAME headless_cli_tests COMMAND Python3::Interpreter -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/headless_cli_tests.py" "$<TARGET_FILE:clock-kiosk-display>" "${CMAKE_CURRENT_SOURCE_DIR}")
    set_tests_properties(headless_cli_tests PROPERTIES TIMEOUT 30)
    add_test(NAME svg_baker_tests COMMAND Python3::Interpreter -B
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/svg_baker_tests.py" "${CMAKE_CURRENT_SOURCE_DIR}")
    set_tests_properties(svg_baker_tests PROPERTIES TIMEOUT 20)
endif()
