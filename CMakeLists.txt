# SX1262 LoRa radio for pico-rnode-protocol, in three thin layers:
#
#   sx1262            the chip driver: plain C, no SDK, hardware through sx1262_hal_t
#   sx1262_pico       sx1262_hal_t for the Pico (hardware_spi, hardware_gpio)
#   pico_rnode_sx1262 pico_rnode_radio_ops_t on top of the driver. The consumer
#                     must also add the pico_rnode_protocol target (e.g.
#                     add_subdirectory of pico-rnode-protocol).

add_library(sx1262 INTERFACE)
target_sources(sx1262 INTERFACE
  ${CMAKE_CURRENT_LIST_DIR}/src/sx1262.c
)
target_include_directories(sx1262 INTERFACE
  ${CMAKE_CURRENT_LIST_DIR}/include
)

add_library(sx1262_pico INTERFACE)
target_sources(sx1262_pico INTERFACE
  ${CMAKE_CURRENT_LIST_DIR}/src/sx1262-pico.c
)
target_link_libraries(sx1262_pico INTERFACE
  sx1262
  hardware_spi
  hardware_gpio
  hardware_timer
)

add_library(pico_rnode_sx1262 INTERFACE)
target_sources(pico_rnode_sx1262 INTERFACE
  ${CMAKE_CURRENT_LIST_DIR}/src/pico-rnode-sx1262.c
)
target_link_libraries(pico_rnode_sx1262 INTERFACE
  sx1262
  pico_rnode_protocol
)
