cmake_minimum_required(VERSION 3.13)

# SX1262 bring-up test. From this directory:
#
#   cmake -S . -B build -DPICO_BOARD=pico2 [-DPING_TXPOWER_DBM=-9] [-DPING_INTERVAL_MS=30000]
#   cmake --build build
#
# then copy build/sx1262-ping.uf2 (or sx1262-listen.uf2, or sx1262-noise.uf2) to
# the Pico.

include(pico_sdk_import.cmake)

project(sx1262_ping C CXX ASM)
set(CMAKE_C_STANDARD 11)

pico_sdk_init()

add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/../.. pico-rnode-sx1262)

set(PING_TXPOWER_DBM 7 CACHE STRING "TX power in dBm (-9..22)")
set(PING_INTERVAL_MS 30000 CACHE STRING "sx1262-ping: ms between pings (kept to a 1% duty cycle)")
option(PING_TRACE "Print every SPI transaction" OFF)

foreach(app sx1262-ping sx1262-listen)
  add_executable(${app} src/main.c)
  target_link_libraries(${app} pico_stdlib sx1262_pico)
  target_compile_options(${app} PRIVATE -Wall -Wextra)
  target_compile_definitions(${app} PRIVATE PING_TXPOWER_DBM=${PING_TXPOWER_DBM})
  if(PING_TRACE)
    target_compile_definitions(${app} PRIVATE PING_TRACE=1)
  endif()
  pico_enable_stdio_usb(${app} 1)
  pico_enable_stdio_uart(${app} 0)
  pico_add_extra_outputs(${app})
endforeach()

target_compile_definitions(sx1262-ping PRIVATE PING_INTERVAL_MS=${PING_INTERVAL_MS})

# Noise measurement (receive only): see src/noise.c.
add_executable(sx1262-noise src/noise.c)
target_link_libraries(sx1262-noise pico_stdlib sx1262_pico m)
target_compile_options(sx1262-noise PRIVATE -Wall -Wextra)
pico_enable_stdio_usb(sx1262-noise 1)
pico_enable_stdio_uart(sx1262-noise 0)
pico_add_extra_outputs(sx1262-noise)
target_compile_definitions(sx1262-listen PRIVATE PING_INTERVAL_MS=0)
