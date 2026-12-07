cmake_minimum_required(VERSION 3.12)
project(pico_rnode_sx1262_tests C)

# Host tests, against a simulated SX1262. From the repository root:
#
#   cmake -S tests -B build/tests
#   cmake --build build/tests && ctest --test-dir build/tests --output-on-failure
#
# Expects pico-rnode-protocol and pico-kiss-protocol next to this repository.

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(SX1262_ROOT ${CMAKE_CURRENT_LIST_DIR}/..)
set(RNODE_ROOT ${SX1262_ROOT}/../pico-rnode-protocol CACHE PATH "pico-rnode-protocol checkout")

enable_testing()

add_library(sx1262_host STATIC
  ${SX1262_ROOT}/src/sx1262.c
  ${SX1262_ROOT}/src/pico-rnode-sx1262.c
  ${RNODE_ROOT}/src/pico-rnode-device.c
  ${RNODE_ROOT}/src/pico-rnode-text.c
  ${CMAKE_CURRENT_LIST_DIR}/sx1262_sim.c
)
target_include_directories(sx1262_host PUBLIC
  ${SX1262_ROOT}/include
  ${RNODE_ROOT}/include
  ${CMAKE_CURRENT_LIST_DIR}
)
target_compile_options(sx1262_host PUBLIC -Wall -Wextra -Wpedantic -Werror)

foreach(name sx1262 rnode_sx1262)
  add_executable(test_${name} test_${name}.c)
  target_link_libraries(test_${name} PRIVATE sx1262_host)
  add_test(NAME ${name} COMMAND test_${name})
endforeach()
