cmake_minimum_required(VERSION 3.16)
project(bolusguard VERSION 0.1.0 LANGUAGES C CXX)

# C++17 without GNU extensions everywhere; optimised builds keep their symbols for the target backtraces
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_BUILD_TYPE "${CMAKE_BUILD_TYPE}" CACHE STRING "Debug, Release or RelWithDebInfo")
if(CMAKE_BUILD_TYPE STREQUAL "")
  set_property(CACHE CMAKE_BUILD_TYPE PROPERTY VALUE RelWithDebInfo)
endif()

add_compile_options(-Wall -Wextra -Wshadow)

if(CMAKE_SYSTEM_NAME STREQUAL "QNX")
  set(BG_QNX ON)
  # -std=c++17 (no GNU extensions) hides POSIX and QNX declarations in the SDP 8.0 headers
  # (timer_create, CLOCK_MONOTONIC, SIGEV_PULSE_INIT); _QNX_SOURCE exposes them.
  add_compile_definitions(_QNX_SOURCE)
else()
  set(BG_QNX OFF)
endif()

option(BG_BUILD_CONSOLE "Build the SDL2 console" ON)
option(BG_BUILD_TESTS "Build tests" ON)

# ---- portable core: all safety logic, no OS calls -------------------------------------------
add_library(bg_core STATIC
  src/core/wire.cpp
  src/core/policy.cpp
  src/core/insulin.cpp
  src/core/supervisor.cpp
  src/core/supervisor_inputs.cpp
  src/core/supervisor_commands.cpp
  src/core/names.cpp
  src/core/next_step.cpp
  src/core/recall_board.cpp
  src/core/pump_model.cpp
  src/core/replay.cpp
  src/core/scenario.cpp
  src/core/controller.cpp
  src/core/sim.cpp)
target_include_directories(bg_core PUBLIC src/core)
target_compile_options(bg_core PRIVATE -Wconversion -Wno-sign-conversion)

# ---- platform layer: QNX or the host stand-in -----------------------------------------------
if(BG_QNX)
  add_library(bg_platform STATIC
    src/platform/qnx/msg_qnx.cpp
    src/platform/qnx/pump_port_qnx.cpp
    src/platform/qnx/rt_qnx.cpp)
  target_compile_definitions(bg_platform PUBLIC BG_PLATFORM_QNX=1)
  target_link_libraries(bg_platform PUBLIC bg_core slog2 secpol)
else()
  add_library(bg_platform STATIC
    src/platform/host/msg_linux.cpp
    src/platform/host/pump_port_linux.cpp
    src/platform/host/rt_linux.cpp)
  target_compile_definitions(bg_platform PUBLIC BG_PLATFORM_HOST=1)
  target_link_libraries(bg_platform PUBLIC bg_core)
endif()
target_include_directories(bg_platform PUBLIC src/platform)

# ---- processes -------------------------------------------------------------------------------
add_executable(bolusguard src/apps/bolusguard_main.cpp src/apps/common.cpp)
target_link_libraries(bolusguard PRIVATE bg_platform)
# Test-only ablation: bolusguard with the glucose projection and calculator check off. Not in the image.
add_executable(bolusguard-ablated src/apps/bolusguard_main.cpp src/apps/common.cpp)
target_link_libraries(bolusguard-ablated PRIVATE bg_platform)
target_compile_definitions(bolusguard-ablated PRIVATE BG_ABLATE_PROJECTION=1)
if(BG_QNX)
  # Test-only QNX ablations, never in the image: each one has a single QNX mechanism removed, to measure
  # what it buys on the target (tools/qnx_ablations_qnx.sh, results/qemu/first/).
  add_library(bg_platform_noprio STATIC
    src/platform/qnx/msg_qnx.cpp
    src/platform/qnx/pump_port_qnx.cpp
    src/platform/qnx/rt_qnx.cpp)
  target_compile_definitions(bg_platform_noprio PUBLIC BG_PLATFORM_QNX=1 PRIVATE BG_ABLATE_FIXED_PRIORITY=1)
  target_include_directories(bg_platform_noprio PUBLIC src/platform)
  target_link_libraries(bg_platform_noprio PUBLIC bg_core slog2 secpol)
  add_executable(bolusguard-noprio src/apps/bolusguard_main.cpp src/apps/common.cpp)
  target_link_libraries(bolusguard-noprio PRIVATE bg_platform_noprio)
  add_executable(bolusguard-nopulse src/apps/bolusguard_main.cpp src/apps/common.cpp)
  target_link_libraries(bolusguard-nopulse PRIVATE bg_platform)
  target_compile_definitions(bolusguard-nopulse PRIVATE BG_ABLATE_DISCONNECT=1)
endif()
add_executable(dosectl src/apps/dosectl_main.cpp src/apps/common.cpp)
target_link_libraries(dosectl PRIVATE bg_platform)
# Test-only controller with the scenario fault hooks (S07 crash loop, S15 direct pump write, crash,
# hang). bg-e2e runs this one; slm deploys `dosectl`, which has none.
add_executable(dosectl-test src/apps/dosectl_main.cpp src/apps/common.cpp)
target_link_libraries(dosectl-test PRIVATE bg_platform)
target_compile_definitions(dosectl-test PRIVATE BG_FAULT_HOOKS=1)
add_executable(cgmfeed src/apps/cgmfeed_main.cpp src/apps/common.cpp)
target_link_libraries(cgmfeed PRIVATE bg_platform)
add_executable(bgload src/apps/bgload_main.cpp src/apps/common.cpp)
target_link_libraries(bgload PRIVATE bg_platform)
add_executable(bgprobe src/apps/bgprobe_main.cpp src/apps/common.cpp)
target_link_libraries(bgprobe PRIVATE bg_platform)
if(BG_QNX)
  add_executable(pumpd src/platform/qnx/pumpd_resmgr.cpp src/apps/common.cpp)
  target_link_libraries(pumpd PRIVATE bg_platform)
  add_executable(bgwatch src/apps/bgwatch_main.cpp)
  target_link_libraries(bgwatch PRIVATE bg_platform)
  add_executable(bgbeatattack src/apps/bgbeatattack_main.cpp)
  add_executable(pumpd-noperm src/platform/qnx/pumpd_resmgr.cpp src/apps/common.cpp)
  target_link_libraries(pumpd-noperm PRIVATE bg_platform)
  target_compile_definitions(pumpd-noperm PRIVATE BG_ABLATE_PUMP_PERMISSION=1)
  add_executable(bg-qnxab src/apps/qnxab_main.cpp src/apps/common.cpp)
  target_link_libraries(bg-qnxab PRIVATE bg_platform)
else()
  add_executable(pumpd src/platform/host/pumpd_host.cpp src/apps/common.cpp)
  target_link_libraries(pumpd PRIVATE bg_platform)
endif()
add_executable(bg-e2e src/apps/e2e_main.cpp src/apps/common.cpp)
target_link_libraries(bg-e2e PRIVATE bg_platform)

add_executable(bg-sim src/apps/sim_main.cpp)
target_link_libraries(bg-sim PRIVATE bg_core)
add_executable(bg-fuzz src/apps/fuzz_main.cpp)
target_link_libraries(bg-fuzz PRIVATE bg_core)

# ---- console ---------------------------------------------------------------------------------
if(BG_BUILD_CONSOLE)
  find_package(SDL2 CONFIG QUIET)
  if(NOT SDL2_FOUND)
    include(FindPkgConfig OPTIONAL)   # no pkg-config on the QNX sysroot is fine
    if(COMMAND pkg_search_module)
      pkg_search_module(BG_SDL2_PKG QUIET IMPORTED_TARGET sdl2 SDL2)
    endif()
  endif()
  if(TARGET SDL2::SDL2)
    set(BG_SDL SDL2::SDL2)
  elseif(TARGET PkgConfig::BG_SDL2_PKG)
    set(BG_SDL PkgConfig::BG_SDL2_PKG)
  endif()
  if(BG_SDL)
    add_executable(bgconsole src/console/console_main.cpp src/console/typeface.cpp src/console/strip_view.cpp src/console/pen.cpp src/apps/common.cpp)
    target_include_directories(bgconsole PRIVATE third_party/stb src/console)
    target_link_libraries(bgconsole PRIVATE bg_platform ${BG_SDL})
    target_compile_definitions(bgconsole PRIVATE BG_FONT_DIR="${CMAKE_SOURCE_DIR}/assets/fonts")
    # third-party single-header code: keep our warnings off it
    set_source_files_properties(src/console/typeface.cpp src/console/console_main.cpp PROPERTIES COMPILE_OPTIONS "-Wno-shadow;-Wno-unused-function;-Wno-missing-field-initializers")
  else()
    message(STATUS "SDL2 not found: console not built")
  endif()
endif()

# ---- tests -----------------------------------------------------------------------------------
if(BG_BUILD_TESTS AND NOT BG_QNX)
  enable_testing()
  add_executable(bg-tests
    tests/run_all.cpp
    tests/test_wire.cpp
    tests/test_policy.cpp
    tests/test_insulin.cpp
    tests/test_supervisor.cpp
    tests/test_supervisor_liveness.cpp
    tests/test_probe_dosing.cpp
    tests/test_probe_meals.cpp
    tests/test_pump.cpp
    tests/test_parser.cpp
    tests/test_replay.cpp
    tests/test_next_step.cpp
    tests/test_recall_board.cpp)
  target_link_libraries(bg-tests PRIVATE bg_core)
  target_compile_definitions(bg-tests PRIVATE BG_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
  add_test(NAME unit COMMAND bg-tests)

  # Every scenario file is a test, in the simulator and with real processes.
  file(GLOB BG_SCENARIOS ${CMAKE_SOURCE_DIR}/scenarios/*.scn)
  foreach(scn ${BG_SCENARIOS})
    get_filename_component(sname ${scn} NAME_WE)
    add_test(NAME sim/${sname} COMMAND bg-sim --data ${CMAKE_SOURCE_DIR}/data --check ${scn})
    add_test(NAME e2e/${sname} COMMAND bg-e2e --bin $<TARGET_FILE_DIR:bolusguard> --data ${CMAKE_SOURCE_DIR}/data ${scn})
    set_tests_properties(e2e/${sname} PROPERTIES RUN_SERIAL TRUE TIMEOUT 180 SKIP_RETURN_CODE 77)
  endforeach()
  add_test(NAME fuzz/dose-numbers COMMAND bg-fuzz --data ${CMAKE_SOURCE_DIR}/data --n 2000 --baseline 1)
  add_test(NAME sim/real-data-sweep COMMAND bg-sim --data ${CMAKE_SOURCE_DIR}/data --sweep)
endif()
