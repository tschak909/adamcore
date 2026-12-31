cmake_minimum_required(VERSION 3.16)
project(adamcore C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_compile_options(-Wall -Wextra)

# The source list lives in adamcore-sources.cmake and is used from there by
# this build AND by the hosts that stage these sources into their own tree, so
# adding a file here cannot silently break their link.
include(${CMAKE_CURRENT_LIST_DIR}/adamcore-sources.cmake)
adamcore_sources(ADAMCORE_SOURCES ROOT "${CMAKE_CURRENT_LIST_DIR}")

add_library(adamcore STATIC ${ADAMCORE_SOURCES})
target_include_directories(adamcore PUBLIC include PRIVATE src)
set_property(TARGET adamcore PROPERTY POSITION_INDEPENDENT_CODE ON)
if(WIN32)
  target_link_libraries(adamcore PUBLIC ws2_32)
endif()

add_executable(adamcore-cli cli/adamcore-cli.c)
target_link_libraries(adamcore-cli adamcore)

add_executable(eos_trace tests/machine/eos_trace.c)
target_include_directories(eos_trace PRIVATE src)
target_link_libraries(eos_trace adamcore)

enable_testing()

add_executable(harte_runner tests/z80/harte_runner.c tests/vendor/cJSON.c)
target_include_directories(harte_runner PRIVATE src tests/vendor)
target_link_libraries(harte_runner adamcore)

add_executable(zex_runner tests/z80/zex_runner.c)
target_include_directories(zex_runner PRIVATE src)
target_link_libraries(zex_runner adamcore)

add_executable(boip_fake_fujinet tests/adamnet/boip_fake_fujinet.c)
target_include_directories(boip_fake_fujinet PRIVATE src)
target_link_libraries(boip_fake_fujinet adamcore pthread)

add_executable(boip_trace_test tests/adamnet/boip_trace_test.c)
target_include_directories(boip_trace_test PRIVATE src)
target_link_libraries(boip_trace_test adamcore pthread)
add_test(NAME boip_trace COMMAND boip_trace_test)

add_executable(boip_keepalive_gap_test tests/adamnet/boip_keepalive_gap_test.c)
target_include_directories(boip_keepalive_gap_test PRIVATE src)
target_link_libraries(boip_keepalive_gap_test adamcore pthread)
add_test(NAME boip_keepalive_gap COMMAND boip_keepalive_gap_test)

add_executable(boip_listen_addr_test tests/adamnet/boip_listen_addr_test.c)
target_include_directories(boip_listen_addr_test PRIVATE src)
target_link_libraries(boip_listen_addr_test adamcore)
add_test(NAME boip_listen_addr COMMAND boip_listen_addr_test)

add_executable(block_ops_test tests/adamnet/block_ops_test.c)
target_include_directories(block_ops_test PRIVATE src)
target_link_libraries(block_ops_test adamcore)
add_test(NAME block_ops COMMAND block_ops_test)

add_executable(media_test tests/adamnet/media_test.c)
target_include_directories(media_test PRIVATE src)
target_link_libraries(media_test adamcore)
add_test(NAME media COMMAND media_test)

add_executable(keyboard_test tests/adamnet/keyboard_test.c)
target_include_directories(keyboard_test PRIVATE src)
target_link_libraries(keyboard_test adamcore)
add_test(NAME keyboard COMMAND keyboard_test)

add_executable(printer_test tests/adamnet/printer_test.c)
target_include_directories(printer_test PRIVATE src)
target_link_libraries(printer_test adamcore)
add_test(NAME printer COMMAND printer_test)

add_executable(blank_test tests/adamnet/blank_test.c)
target_link_libraries(blank_test adamcore)
add_test(NAME blank COMMAND blank_test)

add_executable(m1_wait_test tests/z80/m1_wait_test.c)
target_include_directories(m1_wait_test PRIVATE src)
target_link_libraries(m1_wait_test adamcore)
add_test(NAME m1_wait COMMAND m1_wait_test)

add_executable(cart_ops_test tests/machine/cart_ops_test.c)
target_link_libraries(cart_ops_test adamcore)
add_test(NAME cart_ops COMMAND cart_ops_test)

add_executable(cart_load_test tests/machine/cart_load_test.c)
target_link_libraries(cart_load_test adamcore)
add_test(NAME cart_load COMMAND cart_load_test)

add_executable(sgm_test tests/machine/sgm_test.c)
target_link_libraries(sgm_test adamcore)
add_test(NAME sgm COMMAND sgm_test)

add_executable(expander_test tests/machine/expander_test.c)
target_include_directories(expander_test PRIVATE src)
target_link_libraries(expander_test adamcore)
add_test(NAME expander COMMAND expander_test)

add_executable(expansion_rom_test tests/machine/expansion_rom_test.c)
target_include_directories(expansion_rom_test PRIVATE src)
target_link_libraries(expansion_rom_test adamcore)
add_test(NAME expansion_rom COMMAND expansion_rom_test)

add_executable(bus_hook_test tests/machine/bus_hook_test.c)
target_link_libraries(bus_hook_test adamcore)
add_test(NAME bus_hook COMMAND bus_hook_test)

add_executable(debug_state_test tests/machine/debug_state_test.c)
target_link_libraries(debug_state_test adamcore)
add_test(NAME debug_state COMMAND debug_state_test)

add_executable(clock_test tests/machine/clock_test.c)
target_include_directories(clock_test PRIVATE src)
target_link_libraries(clock_test adamcore)
add_test(NAME clock COMMAND clock_test)

add_executable(speech_test tests/machine/speech_test.c)
target_include_directories(speech_test PRIVATE src)
target_link_libraries(speech_test adamcore)
add_test(NAME speech COMMAND speech_test)

add_executable(parallel_test tests/machine/parallel_test.c)
target_include_directories(parallel_test PRIVATE src)
target_link_libraries(parallel_test adamcore)
add_test(NAME parallel COMMAND parallel_test)

add_executable(serial_test tests/machine/serial_test.c)
target_include_directories(serial_test PRIVATE src)
target_link_libraries(serial_test adamcore)
add_test(NAME serial COMMAND serial_test)

add_executable(modem_test tests/machine/modem_test.c)
target_include_directories(modem_test PRIVATE src)
target_link_libraries(modem_test adamcore)
add_test(NAME modem COMMAND modem_test)

add_executable(video_test tests/machine/video_test.c)
target_include_directories(video_test PRIVATE src)
target_link_libraries(video_test adamcore)
add_test(NAME video COMMAND video_test)

add_executable(h19_test tests/machine/h19_test.c)
target_include_directories(h19_test PRIVATE src)
target_link_libraries(h19_test adamcore)
add_test(NAME h19 COMMAND h19_test)

add_executable(ide_test tests/machine/ide_test.c)
target_include_directories(ide_test PRIVATE src)
target_link_libraries(ide_test adamcore)
add_test(NAME ide COMMAND ide_test)

add_executable(palette_test tests/machine/palette_test.c)
target_link_libraries(palette_test adamcore)
add_test(NAME palette COMMAND palette_test)

add_executable(spinner_test tests/machine/spinner_test.c)
target_include_directories(spinner_test PRIVATE src)
target_link_libraries(spinner_test adamcore)
add_test(NAME spinner COMMAND spinner_test)

add_executable(controller_test tests/machine/controller_test.c)
target_include_directories(controller_test PRIVATE src)
target_link_libraries(controller_test adamcore)
add_test(NAME controller COMMAND controller_test)

add_executable(psg_test tests/psg/psg_test.c)
target_link_libraries(psg_test adamcore)
# Captured with psg_test --capture. The split of the shared timeline out of
# the chip model must not change a single sample for a machine with no Super
# Game Module: that was checked against the pre-refactor renderer's
# 0x5c0921643042f3c0. The M1 wait state then moved the program's OUTs a few
# clocks later, which gave today's value; without the wait (z80.m1_wait = 0)
# the old one still comes out.
target_compile_definitions(psg_test PRIVATE GOLDEN_SUM=0xe390ed6f33d2b8c1ULL)
add_test(NAME psg COMMAND psg_test)

add_executable(debug_step_test tests/machine/debug_step_test.c)
target_include_directories(debug_step_test PRIVATE src)
target_link_libraries(debug_step_test adamcore)

add_test(NAME harte COMMAND harte_runner ${CMAKE_SOURCE_DIR}/tests/data/harte-z80)
add_test(NAME zexdoc COMMAND zex_runner ${CMAKE_SOURCE_DIR}/tests/data/zexdoc.com)
add_test(NAME boip COMMAND boip_fake_fujinet)
# Needs the (non-redistributable) system ROMs; skips when absent.
add_test(NAME debug_step COMMAND debug_step_test ${CMAKE_SOURCE_DIR}/tests/data/roms)
set_tests_properties(debug_step PROPERTIES SKIP_RETURN_CODE 77)
