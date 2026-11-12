cmake_minimum_required(VERSION 3.13)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Setup Pico SDK
if(WIN32)
    set(USERHOME $ENV{USERPROFILE})
else()
    set(USERHOME $ENV{HOME})
endif()
set(picoVscode ${USERHOME}/.pico-sdk/cmake/pico-vscode.cmake)
if (EXISTS ${picoVscode})
    include(${picoVscode})
endif()

set(PICO_BOARD weact_studio_rp2350b_core CACHE STRING "Board type")

include(pico_sdk_import.cmake)

project(256k-emulator-fw C CXX ASM)

pico_sdk_init()

add_executable(256k-emulator-fw
    src/main.c
    src/spectrum/z80emu.c
    src/spectrum/spectrum_ula.c
    src/spectrum/spectrum.c
)

pico_set_program_name(256k-emulator-fw "256k-emulator-fw")
pico_set_program_version(256k-emulator-fw "0.1.2")

pico_set_binary_type(256k-emulator-fw copy_to_ram)

target_compile_definitions(256k-emulator-fw PRIVATE
    PICO_FLASH_SAFE_EXECUTE_PICO_SUPPORT_MULTICORE_LOCKOUT=0
)

# Generate PIO headers
pico_generate_pio_header(256k-emulator-fw ${CMAKE_CURRENT_LIST_DIR}/src/tvc-system.pio)
pico_generate_pio_header(256k-emulator-fw ${CMAKE_CURRENT_LIST_DIR}/src/tvc-overlay.pio)
pico_generate_pio_header(256k-emulator-fw ${CMAKE_CURRENT_LIST_DIR}/src/tvc-dbushandler.pio)

target_include_directories(256k-emulator-fw PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/src
    ${CMAKE_CURRENT_LIST_DIR}/src/spectrum
    ${CMAKE_CURRENT_LIST_DIR}/src/tvc_rom
)

target_link_libraries(256k-emulator-fw
    pico_stdlib
    pico_multicore
    hardware_pio
    hardware_dma
    hardware_clocks
    hardware_vreg
    hardware_pwm
)

pico_add_extra_outputs(256k-emulator-fw)
