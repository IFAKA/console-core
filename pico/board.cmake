# board.cmake - the board code every game of the console shares (the Pico 2 / RP2350 host in this folder).
# A game's pico/CMakeLists.txt does, in this order:
#   set(PICO_BOARD pico2 CACHE STRING "")
#   include(<console-core>/pico/pico_sdk_import.cmake)
#   project(NAME C CXX ASM)  set(CMAKE_C_STANDARD 11)  pico_sdk_init()
#   include(<console-core>/pico/board.cmake)
#   game_target(NAME GAME_DIR <game>/src SOURCES <its .c files>)
get_filename_component(BOARD_DIR ${CMAKE_CURRENT_LIST_DIR} ABSOLUTE)
get_filename_component(REPO ${BOARD_DIR}/.. ABSOLUTE)
set(CPU_MHZ 250 CACHE STRING "system clock in MHz")
set(LCD_LINK_HZ 87000000 CACHE STRING "the 8-bit bus as a bit clock for the planner (core/budget.c): 16 bits per 183 ns pixel")
set(LCD_MADCTL "" CACHE STRING "panel orientation byte, e.g. 0x28 (empty: the driver's default)")
set(STRIP_H 16 CACHE STRING "rows in a strip")
set(NBUF 3 CACHE STRING "strip buffers (4 no longer fits: the game's statics grew, the link overflowed RAM by 9.6 KB; 3 frees 10 KB)")
# The view's hot code (LK_HOT in games/lightkeep, ~43 KB) runs from SRAM: the SDK's linker script copies the
# .time_critical.* sections there at boot. The 16 KB flash cache holds only a part of it (PICO.md, "Hot code in SRAM").
option(LK_HOT_SRAM "run the view's hot code from SRAM, not flash" ON)

# Options for the shooter-class games (PICO.md: "Mouse and keyboard", "Stereo", "Network"). All default to off: a game that sets none builds as before.
#   USB_HOST  = none | native | pio   a USB mouse and keyboard (native: the Pico's own port, OTG cable; pio: Pico-PIO-USB on 2 pins, PIO_USB_DIR=<its folder>)
#   AUDIO_OUT = mono | pwm2 | i2s     pwm2: two PWM pins; i2s: a PCM5102A (pins in pins.h)
#   NET       = ON                    the UDP service (include/svc_net.h); needs PICO_BOARD pico2_w; WIFI_SSID / WIFI_PASS from the environment
set(USB_HOST "none" CACHE STRING "none | native | pio")
set(AUDIO_OUT "mono" CACHE STRING "mono | pwm2 | i2s")
option(NET "the UDP network service (Pico 2 W)" OFF)
# LINK = ON: no screen needed. The picture goes to the Mac over the USB serial port and the keys come back (core/usblink.h; PICO.md, "Play over USB").
option(LINK "show and control the game on the Mac over USB" OFF)
# SCREEN = spi: the 4-wire 320x240 SPI module on a breadboard (pins.h PIN_SPI_LCD_*) instead of the handheld's 8-bit bus.
# KEYS_USB = ON: a real screen on the board, keys from the Mac window (build/pico-play --serial); no buttons needed.
set(SCREEN "8080" CACHE STRING "8080 | spi")
set(LCD_DRIVER "ILI9341" CACHE STRING "SCREEN=spi: ILI9341 | ST7789")
set(LCD_SPI_HZ 62500000 CACHE STRING "SCREEN=spi: the clock asked for (62.5 MHz seen clean over jumper wires; 25000000 if garbled). The SPI divides clk_sys by an even number (the SDK rounds DOWN): 250 MHz gives 125 / 62.5 / 41.7 / 31.25, 150 MHz gives 75 / 37.5 / 25. The planner and the Mac model get the rate the divider really gives, below")
# The rate spi_set_baudrate (pico-sdk hardware_spi/spi.c) settles on, with clk_peri = clk_sys (hal_pico.c lcd_init): the same two loops.
math(EXPR _spi_in "${CPU_MHZ} * 1000000")
set(_pre 2)
while(_pre LESS 254)                                                            # smallest prescale that puts the output in range
    math(EXPR _lim "${_pre} * 256 * ${LCD_SPI_HZ}")
    if(_spi_in LESS _lim)
        break()
    endif()
    math(EXPR _pre "${_pre} + 2")
endwhile()
set(_post 256)
while(_post GREATER 1)                                                          # largest post-divide with output <= asked
    math(EXPR _pm "${_post} - 1")
    math(EXPR _o "${_spi_in} / (${_pre} * ${_pm})")
    if(_o GREATER ${LCD_SPI_HZ})
        break()
    endif()
    set(_post ${_pm})
endwhile()
math(EXPR LCD_SPI_REAL_HZ "${_spi_in} / (${_pre} * ${_post})")
math(EXPR _ms10 "1228800 * 10000 / ${LCD_SPI_REAL_HZ}")
math(EXPR _ms "${_ms10} / 10")
if(SCREEN STREQUAL "spi")
    set(LCD_LINK_PLAN ${LCD_SPI_REAL_HZ})      # the planner's bus (core/budget.c SPI_HZ) is the SPI the chip really runs
    message(STATUS "SPI screen: asked ${LCD_SPI_HZ} Hz at clk_sys ${CPU_MHZ} MHz, the divider gives ${LCD_SPI_REAL_HZ} Hz (full screen ${_ms10} tenths of ms)")
else()
    set(LCD_LINK_PLAN ${LCD_LINK_HZ})
endif()
option(KEYS_USB "a real screen, keys from the Mac over USB" OFF)
set(PIO_USB_DIR "" CACHE PATH "Pico-PIO-USB folder (USB_HOST=pio)")
# the environment is read at configure time and kept in the (untracked) build folder, so a later re-configure without it keeps it
if(NOT "$ENV{WIFI_SSID}" STREQUAL "")
    set(NET_SSID "$ENV{WIFI_SSID}" CACHE STRING "WiFi name")
    set(NET_PASS "$ENV{WIFI_PASS}" CACHE STRING "WiFi password")
endif()

# PICO_HEAP_SIZE: the linker's minimum heap (2 KB by default); the game never mallocs, and the governor's 58 B of state needed the room.
# game_target(name GAME_DIR dir SOURCES files... [EXTRA files...] [PIO files...]): a game on the Pico 2 with the board code of this folder.
#   GAME_DIR = the game's source folder (an include path), SOURCES = its .c files, EXTRA = more board files of this folder, PIO = PIO programs.
function(game_target name)
    cmake_parse_arguments(G "" "GAME_DIR" "SOURCES;EXTRA;PIO" ${ARGN})
    add_executable(${name}
        ${BOARD_DIR}/hal_pico.c ${BOARD_DIR}/svc_pico.c ${G_EXTRA}
        ${REPO}/core/gfx.c ${REPO}/core/flashstore.c
        ${G_SOURCES})
    target_include_directories(${name} PRIVATE ${BOARD_DIR} ${REPO}/include ${REPO}/core ${G_GAME_DIR})
    target_compile_definitions(${name} PRIVATE
        GAME_STRIPS GAME_CORES=2 LK_GOV=1 LK_GOV_FRAME_US=31000 LK_MHZ=${CPU_MHZ} STRIP_H=${STRIP_H} NBUF=${NBUF}
        CPU_MHZ=${CPU_MHZ} SPI_HZ=${LCD_LINK_PLAN}u
        PICO_FLASH_SIZE_BYTES=4194304
        PICO_HEAP_SIZE=0x400
        PICO_STDIO_USB_CONNECT_WAIT_TIMEOUT_MS=0)
    pico_generate_pio_header(${name} ${BOARD_DIR}/lcd8080.pio)
    target_sources(${name} PRIVATE ${REPO}/core/hid_boot.c)
    set(stdio_usb 1)
    if(PICO_BOARD STREQUAL "pico2_w")
        target_compile_definitions(${name} PRIVATE BOARD_W)
    endif()
    if(AUDIO_OUT STREQUAL "pwm2")
        target_compile_definitions(${name} PRIVATE AUDIO_PWM2 AUDIO_STEREO_OUT)
    elseif(AUDIO_OUT STREQUAL "i2s")
        target_compile_definitions(${name} PRIVATE AUDIO_I2S AUDIO_STEREO_OUT)
        pico_generate_pio_header(${name} ${BOARD_DIR}/i2s_out.pio)
    endif()
    if(NOT USB_HOST STREQUAL "none")
        target_sources(${name} PRIVATE ${BOARD_DIR}/usb_host.c)
        target_compile_definitions(${name} PRIVATE USB_HOST)
        target_include_directories(${name} PRIVATE ${BOARD_DIR}/usbhost)      # its tusb_config.h (only a host build sees it)
        target_link_libraries(${name} tinyusb_host tinyusb_board)
        set(stdio_usb 0)                        # the SDK turns stdio over USB off when TinyUSB host is linked (no serial console either way)
        if(USB_HOST STREQUAL "native")
            target_compile_definitions(${name} PRIVATE USB_HOST_NATIVE)
        else()
            target_compile_definitions(${name} PRIVATE USB_HOST_PIO)
            if(PIO_USB_DIR STREQUAL "")
                message(FATAL_ERROR "USB_HOST=pio needs -DPIO_USB_DIR=<Pico-PIO-USB folder>")
            endif()
            if(NOT TARGET pico_pio_usb)
                add_subdirectory(${PIO_USB_DIR} pio_usb EXCLUDE_FROM_ALL)
            endif()
            target_link_libraries(${name} pico_pio_usb)
            target_compile_definitions(${name} PRIVATE PIO_USB_USE_TINYUSB)
            target_sources(${name} PRIVATE ${PICO_SDK_PATH}/lib/tinyusb/src/portable/raspberrypi/pio_usb/hcd_pio_usb.c)
        endif()
    endif()
    if(NET)
        target_sources(${name} PRIVATE ${BOARD_DIR}/net_pico.c)
        target_compile_definitions(${name} PRIVATE NET_SSID="${NET_SSID}" NET_PASS="${NET_PASS}")
        target_link_libraries(${name} pico_cyw43_arch_lwip_threadsafe_background)
    else()
        target_sources(${name} PRIVATE ${REPO}/core/svc_net_none.c)
    endif()
    foreach(p ${G_PIO})
        pico_generate_pio_header(${name} ${BOARD_DIR}/${p})
    endforeach()

    if(LINK)
        # two strip buffers are enough (a strip is free once sent) and give the RAM for bigger USB buffers; saves keep to 512 KB
        target_compile_definitions(${name} PRIVATE LINK FS_BYTES=0x80000 CFG_TUD_CDC_TX_BUFSIZE=1024 CFG_TUD_CDC_EP_BUFSIZE=512 CFG_TUD_CDC_RX_BUFSIZE=512)
        target_compile_options(${name} PRIVATE -UNBUF -DNBUF=2)
    endif()
    if(SCREEN STREQUAL "spi")
        target_compile_definitions(${name} PRIVATE LCD_ON_SPI LCD_SPI_REAL_HZ=${LCD_SPI_REAL_HZ}u LCD_SPI_HZ=${LCD_SPI_HZ}u)
        if(LCD_DRIVER STREQUAL "ST7789")
            target_compile_definitions(${name} PRIVATE LCD_DRIVER_ST7789)
        endif()
        target_link_libraries(${name} hardware_spi)
    endif()
    if(KEYS_USB)
        # saves keep to 512 KB, as with LINK: what lies above 0x180000 on the flash is not touched
        target_compile_definitions(${name} PRIVATE LINK_KEYS FS_BYTES=0x80000)
    endif()
    if(BENCH_SAMPLE)                            # bench targets only use it (the code sits inside bench)
        target_compile_definitions(${name} PRIVATE $<$<BOOL:$<FILTER:$<TARGET_PROPERTY:NAME>,INCLUDE,_bench$>>:BENCH_SAMPLE>)
        target_link_libraries(${name} hardware_exception)
    endif()
    if(LK_HOT_SRAM)
        target_compile_definitions(${name} PRIVATE LK_HOT_SRAM)
    endif()
    if(NOT LCD_MADCTL STREQUAL "")
        target_compile_definitions(${name} PRIVATE LCD_MADCTL=${LCD_MADCTL})
    endif()
    # -O2 like the QEMU estimate; the game's own files warn as they do on the Mac
    target_compile_options(${name} PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
    target_link_libraries(${name} pico_stdlib pico_multicore pico_flash hardware_pio hardware_dma hardware_pwm
                          hardware_i2c hardware_irq hardware_sync hardware_flash hardware_vreg)
    pico_enable_stdio_usb(${name} ${stdio_usb})
    pico_enable_stdio_uart(${name} 0)
    pico_add_extra_outputs(${name})
endfunction()
