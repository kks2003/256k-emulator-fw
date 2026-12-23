# -----------------------------------------------------------------------------
# Firmware slot 1: the original TVC256k++ firmware (dikdom/tvc256kplusplus,
# sources/firmware/TVC-IO, v0.25, commit da192ee), built from source and
# linked to run at flash offset 512 kB (see src/fw_select.h).
#
# Differences from upstream:
#  - linker/memmap_custom.ld: FLASH region at 0x10080000 instead of 0x10000000
#  - "EXT x,1" returns to the multi-emulator: menu-return/, REG_MENU_RETURN
#  - the Z80 card ROM is the upstream prebuilt binaries/tvc-256k++.bin plus that
#    small addition (menu-return/tvc-256k++.bin; the upstream one was
#    assembled with sjasm 0.42 from the Z80/*.asm sources included here; those
#    sources are unchanged since, apart from line endings)
#  - the shared libraries (lib/fatfs, lib/littlefs, lib/pico-pio-usb,
#    lib/tinyusb-new) are byte-identical to upstream and taken from this repo
# -----------------------------------------------------------------------------

set(ORIG_FW_DIR ${CMAKE_CURRENT_LIST_DIR}/tvc256kpp)
set(ORIG_FW_GEN ${CMAKE_CURRENT_BINARY_DIR}/orig-fw)
file(MAKE_DIRECTORY ${ORIG_FW_GEN})

add_executable(tvc256kpp-orig
    ${ORIG_FW_DIR}/TVC-IO-main.c
    ${ORIG_FW_DIR}/TVC-IO-main-sys.c
    ${ORIG_FW_DIR}/TVC-IO-main-gfx.c
    ${ORIG_FW_DIR}/psram.c
    ${ORIG_FW_DIR}/tvc-graphics.c
    ${ORIG_FW_DIR}/usb_descriptors.c
    ${ORIG_FW_DIR}/tvc-routines.c
    ${ORIG_FW_DIR}/tvc-usb.c
    ${ORIG_FW_DIR}/tvc-fatfs.c
    ${ORIG_FW_DIR}/tvc-fatfs-pendrive.c
    ${ORIG_FW_DIR}/tvc-fatfs-dskdrive.c
    ${ORIG_FW_DIR}/tvc-sid.c
    ${ORIG_FW_DIR}/tvc-sound.c
    ${ORIG_FW_DIR}/zx7Compress.c
    ${ORIG_FW_DIR}/tvc-lfs-flash.c
    ${ORIG_FW_DIR}/tvc-lfs-psram.c
    ${ORIG_FW_DIR}/tvc-lfs.c
    ${PICO_TINYUSB_PATH}/src/portable/raspberrypi/pio_usb/hcd_pio_usb.c
    ${LITTLEFS_SRC}
)

pico_set_program_name(tvc256kpp-orig "TVC-IO")
pico_set_program_version(tvc256kpp-orig "0.25")
pico_set_binary_type(tvc256kpp-orig copy_to_ram)
pico_set_linker_script(tvc256kpp-orig ${ORIG_FW_DIR}/linker/memmap_custom.ld)

# Separate output dir: the .pio file names are the same as this firmware's
pico_generate_pio_header(tvc256kpp-orig ${ORIG_FW_DIR}/tvc-system.pio OUTPUT_DIR ${ORIG_FW_GEN})
pico_generate_pio_header(tvc256kpp-orig ${ORIG_FW_DIR}/tvc-overlay.pio OUTPUT_DIR ${ORIG_FW_GEN})
pico_generate_pio_header(tvc256kpp-orig ${ORIG_FW_DIR}/tvc-dbushandler.pio OUTPUT_DIR ${ORIG_FW_GEN})

pico_enable_stdio_uart(tvc256kpp-orig 0)
pico_enable_stdio_usb(tvc256kpp-orig 0)

# Embedded binaries (symbol names must match upstream: _binary_tvc_256k___bin_*,
# _binary____binaries_c16_hungarian_bin_*, _binary____binaries_tvc_16cimage_bmp_*)
add_custom_command(
    OUTPUT ${ORIG_FW_GEN}/tvc-256k++.o
    COMMAND ${CMAKE_OBJCOPY} -I binary -O elf32-littlearm -B arm --rename-section .data=.flashdata --set-section-flags .flashdata=alloc,load,readonly tvc-256k++.bin ${ORIG_FW_GEN}/tvc-256k++.o
    DEPENDS ${ORIG_FW_DIR}/../menu-return/tvc-256k++.bin
    WORKING_DIRECTORY ${ORIG_FW_DIR}/../menu-return
    COMMENT "Embedding original TVC256k++ Z80 card ROM"
)
add_custom_command(
    OUTPUT ${ORIG_FW_GEN}/c16-hungarian.o
    COMMAND ${CMAKE_OBJCOPY} -I binary -O elf32-littlearm -B arm --rename-section .data=.flashdata --set-section-flags .flashdata=alloc,load,readonly ../binaries/c16-hungarian.bin ${ORIG_FW_GEN}/c16-hungarian.o
    DEPENDS ${ORIG_FW_DIR}/binaries/c16-hungarian.bin
    WORKING_DIRECTORY ${ORIG_FW_DIR}/Z80
    COMMENT "Embedding original TVC256k++ Hungarian charset"
)
add_custom_command(
    OUTPUT ${ORIG_FW_GEN}/tvc-16cimage.o
    COMMAND ${CMAKE_OBJCOPY} -I binary -O elf32-littlearm -B arm --rename-section .data=.flashdata --set-section-flags .flashdata=alloc,load,readonly ../binaries/tvc-16cimage.bmp ${ORIG_FW_GEN}/tvc-16cimage.o
    DEPENDS ${ORIG_FW_DIR}/binaries/tvc-16cimage.bmp
    WORKING_DIRECTORY ${ORIG_FW_DIR}/Z80
    COMMENT "Embedding original TVC256k++ start image"
)
target_sources(tvc256kpp-orig PRIVATE
    ${ORIG_FW_GEN}/tvc-256k++.o
    ${ORIG_FW_GEN}/c16-hungarian.o
    ${ORIG_FW_GEN}/tvc-16cimage.o
)

target_include_directories(tvc256kpp-orig PRIVATE
    ${ORIG_FW_DIR}
    ${ORIG_FW_GEN}
    ${CMAKE_CURRENT_LIST_DIR}/../lib/fatfs
    ${CMAKE_CURRENT_LIST_DIR}/../lib/pico-pio-usb/src
    ${CMAKE_CURRENT_LIST_DIR}/../lib/littlefs
)

target_link_libraries(tvc256kpp-orig
    fatfs
    tinyusb_host
    tinyusb_device
    pico_pio_usb
    hardware_pio
    hardware_dma
    hardware_xip_cache
    hardware_exception
    hardware_pwm
    hardware_flash
    hardware_sync
    pico_multicore
    pico_stdlib
)

target_compile_definitions(tvc256kpp-orig PUBLIC
    PIO_USB_USE_TINYUSB
    PICO_FLASH_ASSUME_CORE0_SAFE=1
    PICO_FLASH_ASSUME_CORE1_SAFE=1
    PICO_FLASH_SAFE_EXECUTE_PICO_SUPPORT_MULTICORE_LOCKOUT=0
    PRIVATE PICO_USE_SW_SPIN_LOCKS=0
)
target_compile_options(tvc256kpp-orig PRIVATE -fno-builtin-memcpy -fno-builtin-strcpy)

# Built with GCC 13 (this repo's CI) instead of upstream's GCC 14.2 the image
# is ~4 kB larger and overflows the 512 kB RAM (copy_to_ram). Optimize only
# code that is not timing critical for size; the bus handler, video, sound,
# SID and PSRAM code keep the default (-O3) optimization.
set_source_files_properties(
    ${ORIG_FW_DIR}/tvc-fatfs.c
    ${ORIG_FW_DIR}/tvc-fatfs-pendrive.c
    ${ORIG_FW_DIR}/tvc-fatfs-dskdrive.c
    ${ORIG_FW_DIR}/tvc-lfs.c
    ${ORIG_FW_DIR}/tvc-lfs-flash.c
    ${ORIG_FW_DIR}/tvc-lfs-psram.c
    ${ORIG_FW_DIR}/zx7Compress.c
    ${ORIG_FW_DIR}/usb_descriptors.c
    ${LITTLEFS_SRC}
    PROPERTIES COMPILE_OPTIONS "-Os"
)

pico_add_extra_outputs(tvc256kpp-orig)
