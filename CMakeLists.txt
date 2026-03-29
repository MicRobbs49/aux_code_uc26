# == DO NOT EDIT THE FOLLOWING LINES for the Raspberry Pi Pico VS Code Extension to work ==
if(WIN32)
    set(USERHOME $ENV{USERPROFILE})
else()
    set(USERHOME $ENV{HOME})
endif()
set(sdkVersion 2.2.0)
set(toolchainVersion 14_2_Rel1)
set(picotoolVersion 2.2.0-a4)
set(picoVscode ${USERHOME}/.pico-sdk/cmake/pico-vscode.cmake)
if (EXISTS ${picoVscode})
    include(${picoVscode})
endif()
# ====================================================================================
set(PICO_BOARD pico CACHE STRING "Board type")

cmake_minimum_required(VERSION 3.13)

# Pull in SDK (must be before project)
include(pico_sdk_import.cmake)

project(aux_code_uc26 C CXX ASM)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

pico_sdk_init()

add_executable(aux_code_uc26
    aux_code_uc26.c
)

# Generate ws2812.pio.h from ws2812.pio
#pico_generate_pio_header(aux_code_uc26 ${CMAKE_CURRENT_LIST_DIR}/WS2812.pio)
pico_generate_pio_header(aux_code_uc26 ${CMAKE_CURRENT_LIST_DIR}/ws2812.pio)

target_link_libraries(aux_code_uc26
    pico_stdlib
    hardware_pio
    hardware_clocks
    hardware_pwm
    hardware_adc
)

pico_enable_stdio_usb(aux_code_uc26 1)
pico_enable_stdio_uart(aux_code_uc26 0)

pico_add_extra_outputs(aux_code_uc26)