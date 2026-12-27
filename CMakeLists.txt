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

# Pull in Raspberry Pi Pico SDK (must be before project)
include(pico_sdk_import.cmake)

project(256k-emulator-fw C CXX ASM)

set(PICO_TINYUSB_PATH "${CMAKE_CURRENT_LIST_DIR}/lib/tinyusb-new" CACHE INTERNAL "")

pico_sdk_init()

# Only the original firmware uses it (orig-fw/tvc256kpp.cmake)
set(LITTLEFS_SRC
    ${CMAKE_CURRENT_LIST_DIR}/lib/littlefs/lfs.c
    ${CMAKE_CURRENT_LIST_DIR}/lib/littlefs/lfs_util.c
)

add_subdirectory(lib/fatfs)
add_subdirectory(lib/pico-pio-usb)
add_subdirectory(lib/tinyusb-new/src)

add_executable(256k-emulator-fw
    src/main.c
    src/spectrum/z80emu.c
    src/spectrum/z80bus.c
    src/spectrum/spectrum_ula.c
    src/spectrum/spectrum.c
    src/spectrum/spectrum_tape.c
    src/usb_host.c
    src/commander.c
    src/fw_select.c
    src/gameboy.c
    lib/minigb_apu/minigb_apu.c
    src/emu_mem.c
    src/ay8912.c
    src/sn76489.c
    src/tms9918.c
    src/sg1000/sg1000.c
    src/sms/sms.c
    src/sms/sms_vdp.c
    src/jupace/jupace.c
    src/cpc/cpc.c
    src/cpc/fdc765.c
    src/coleco/coleco.c
    src/msx/msx.c
    src/sysrom.c
    src/cartsave.c
    src/nes/nes.c
    src/nes/nes_cpu.c
    src/nes/nes_ppu.c
    src/nes/nes_apu.c
    src/nes/nes_mapper.c
    src/m6502.c
    src/a2600/a2600.c
    src/a2600/a2600_cart.c
    src/a2600/tia.c
    src/zx81/zx81.c
    src/hbf/hbf.c
    src/hbf/hbf_dos.c
    src/hbf/disk_mode.c
    src/hbf/image_fs.c
    src/primo/primo.c
    src/ht1080z/ht1080z.c
    orig-fw/tvc256kpp/psram.c
    ${PICO_TINYUSB_PATH}/src/portable/raspberrypi/pio_usb/hcd_pio_usb.c
    src/lfs_none.c                      # in place of LittleFS
)

pico_set_program_name(256k-emulator-fw "256k-emulator-fw")
pico_set_program_version(256k-emulator-fw "0.24.1")

pico_set_binary_type(256k-emulator-fw copy_to_ram)

target_compile_definitions(256k-emulator-fw PRIVATE
    PICO_FLASH_SAFE_EXECUTE_PICO_SUPPORT_MULTICORE_LOCKOUT=0
    PIO_USB_USE_TINYUSB
    PICO_FLASH_ASSUME_CORE0_SAFE=1
    PICO_FLASH_ASSUME_CORE1_SAFE=1
    PICO_USE_SW_SPIN_LOCKS=0
    EMU_FF_UTF8=1
)

# Generate PIO headers
pico_generate_pio_header(256k-emulator-fw ${CMAKE_CURRENT_LIST_DIR}/src/tvc-system.pio)
pico_generate_pio_header(256k-emulator-fw ${CMAKE_CURRENT_LIST_DIR}/src/tvc-overlay.pio)
pico_generate_pio_header(256k-emulator-fw ${CMAKE_CURRENT_LIST_DIR}/src/tvc-dbushandler.pio)

target_include_directories(256k-emulator-fw PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/src
    ${CMAKE_CURRENT_LIST_DIR}/src/spectrum
    ${CMAKE_CURRENT_LIST_DIR}/src/tvc_rom
    ${CMAKE_CURRENT_LIST_DIR}/lib/fatfs
    ${CMAKE_CURRENT_LIST_DIR}/lib/pico-pio-usb/src
    ${CMAKE_CURRENT_LIST_DIR}/lib/littlefs
    ${CMAKE_CURRENT_LIST_DIR}/lib/peanut-gb
    ${CMAKE_CURRENT_LIST_DIR}/lib/minigb_apu
)

target_link_libraries(256k-emulator-fw
    pico_stdlib
    pico_multicore
    hardware_pio
    hardware_dma
    hardware_clocks
    hardware_vreg
    hardware_pwm
    fatfs
    tinyusb_host
    pico_pio_usb
)

pico_add_extra_outputs(256k-emulator-fw)

# Game Boy sound (minigb_apu): 44.1 kHz like the card's audio output, int16
set_source_files_properties(src/gameboy.c lib/minigb_apu/minigb_apu.c PROPERTIES
    COMPILE_DEFINITIONS "AUDIO_SAMPLE_RATE=44100;MINIGB_APU_AUDIO_FORMAT_S16SYS")

# -----------------------------------------------------------------------------
# Firmware slot 1: original TVC256k++ firmware (see orig-fw/tvc256kpp.cmake)
# and the combined UF2 that flashes all firmware slots at once.
# -----------------------------------------------------------------------------
include(orig-fw/tvc256kpp.cmake)

find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/256k-multi-fw.uf2
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_LIST_DIR}/tools/make_multi_uf2.py
            ${CMAKE_CURRENT_BINARY_DIR}/256k-multi-fw.uf2
            ${CMAKE_CURRENT_BINARY_DIR}/256k-emulator-fw.uf2
            ${CMAKE_CURRENT_BINARY_DIR}/tvc256kpp-orig.uf2
    DEPENDS 256k-emulator-fw tvc256kpp-orig ${CMAKE_CURRENT_LIST_DIR}/tools/make_multi_uf2.py
    COMMENT "Combining firmware slots into 256k-multi-fw.uf2"
)
add_custom_target(multi_fw_uf2 ALL DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/256k-multi-fw.uf2)

# Everything runs from RAM: code that need not be fast is compiled for size. The audio
# ring makes .bss start at a multiple of 16 kB, so a little growth of the code may
# cost 16 kB. (Not in the original firmware, which shares the FatFs sources.)
set_source_files_properties(src/commander.c src/cartsave.c src/sysrom.c src/hbf/hbf_dos.c
    src/hbf/disk_mode.c src/hbf/image_fs.c lib/fatfs/source/ff.c lib/fatfs/source/ffunicode.c
    lib/fatfs/source/diskio_usb.c PROPERTIES COMPILE_OPTIONS
    "$<$<STREQUAL:$<TARGET_PROPERTY:NAME>,256k-emulator-fw>:-Os>")
