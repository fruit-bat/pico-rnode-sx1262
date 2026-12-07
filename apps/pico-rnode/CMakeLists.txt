cmake_minimum_required(VERSION 3.13)

# RNode firmware for a Pico with a Waveshare Core1262-868M HF. From this
# directory:
#
#   cmake -S . -B build -DPICO_BOARD=pico2
#   cmake --build build
#
# then copy build/pico-rnode.uf2 to the Pico. It appears as two USB serial
# ports: "RNode" for Reticulum, and "RNode log" with debug text. Expects
# pico-rnode-protocol and pico-kiss-protocol next to pico-rnode-sx1262.
#
# Add -DPICO_RNODE_TEST_COMMANDS=ON for the "cw" test command on the log port.

include(pico_sdk_import.cmake)

project(pico_rnode C CXX ASM)
set(CMAKE_C_STANDARD 11)

pico_sdk_init()

set(SX1262_ROOT ${CMAKE_CURRENT_LIST_DIR}/../..)
set(RNODE_ROOT ${SX1262_ROOT}/../pico-rnode-protocol CACHE PATH "pico-rnode-protocol checkout")
set(KISS_ROOT ${SX1262_ROOT}/../pico-kiss-protocol CACHE PATH "pico-kiss-protocol checkout")

add_subdirectory(${KISS_ROOT} pico-kiss-protocol)
add_subdirectory(${RNODE_ROOT} pico-rnode-protocol)
add_subdirectory(${SX1262_ROOT} pico-rnode-sx1262)

add_executable(pico-rnode src/main.c src/usb_descriptors.c)
target_include_directories(pico-rnode PRIVATE src)   # tusb_config.h
target_link_libraries(pico-rnode
  pico_stdlib
  pico_unique_id
  pico_bootrom
  hardware_flash
  pico_flash
  tinyusb_device
  sx1262_pico
  pico_rnode_sx1262
  pico_rnode_kiss
)
target_compile_options(pico-rnode PRIVATE -Wall -Wextra)

# Test commands on the log port ("cw MS": an unmodulated carrier, as
# interference for the channel test). Off by default: a normal build cannot
# be made to transmit by anything typed on the log port.
# Radios: 1, or 2 with a second Core1262 on SPI1 (SX1262_PICO_CORE1262_HF_SPI1
# in sx1262-pico.h). PICO_RNODE_MULTI speaks the multi-interface protocol, for
# Reticulum's RNodeMultiInterface; two radios need it, one radio can use it.
set(PICO_RNODE_RADIOS 1 CACHE STRING "Number of SX1262 radios (1 or 2)")
option(PICO_RNODE_MULTI "Multi-interface protocol (RNodeMultiInterface)" OFF)
if(PICO_RNODE_RADIOS GREATER 1)
  set(PICO_RNODE_MULTI ON CACHE BOOL "Multi-interface protocol (RNodeMultiInterface)" FORCE)
endif()
target_compile_definitions(pico-rnode PRIVATE
  PICO_RNODE_RADIOS=${PICO_RNODE_RADIOS}
  PICO_RNODE_MULTI=$<BOOL:${PICO_RNODE_MULTI}>)

option(PICO_RNODE_TEST_COMMANDS "Accept test commands (cw) on the log port" OFF)
target_compile_definitions(pico-rnode PRIVATE PICO_RNODE_TEST_COMMANDS=$<BOOL:${PICO_RNODE_TEST_COMMANDS}>)

# Two USB serial ports of our own (see src/usb_descriptors.c), so no stdio.
pico_enable_stdio_usb(pico-rnode 0)
pico_enable_stdio_uart(pico-rnode 0)
pico_add_extra_outputs(pico-rnode)
