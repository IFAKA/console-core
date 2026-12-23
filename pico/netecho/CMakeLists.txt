# Board test of the network service (pico/net_pico.c): an echo on UDP 9000 written on include/svc_net.h.
# WIFI_SSID / WIFI_PASS come from the environment at configure time (never written to a tracked file).
#   WIFI_SSID=... WIFI_PASS=... cmake -S pico/netecho -B build-netecho -DPICO_BOARD=pico2_w && cmake --build build-netecho
cmake_minimum_required(VERSION 3.13)
set(PICO_BOARD pico2_w CACHE STRING "")
include(${CMAKE_CURRENT_LIST_DIR}/../pico_sdk_import.cmake)
project(netecho C CXX ASM)
set(CMAKE_C_STANDARD 11)
pico_sdk_init()
get_filename_component(PICO_DIR ${CMAKE_CURRENT_LIST_DIR}/.. ABSOLUTE)
add_executable(netecho main.c echo.c ${PICO_DIR}/net_pico.c)
target_include_directories(netecho PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${PICO_DIR} ${PICO_DIR}/../include)
target_compile_options(netecho PRIVATE -O2 -Wall -Wextra)
# the environment is read at configure time and kept in the (untracked) build folder, so a later re-configure without it keeps them
if(NOT "$ENV{WIFI_SSID}" STREQUAL "")
    set(NET_SSID "$ENV{WIFI_SSID}" CACHE STRING "WiFi name")
    set(NET_PASS "$ENV{WIFI_PASS}" CACHE STRING "WiFi password")
endif()
target_compile_definitions(netecho PRIVATE NET_SSID="${NET_SSID}" NET_PASS="${NET_PASS}")
target_link_libraries(netecho pico_stdlib pico_cyw43_arch_lwip_threadsafe_background)
pico_enable_stdio_usb(netecho 1)
pico_enable_stdio_uart(netecho 0)
pico_add_extra_outputs(netecho)
