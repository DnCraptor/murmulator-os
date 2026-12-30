cmake_minimum_required(VERSION 3.22)
include(pico_sdk_import.cmake)

# Pull in FreeRTOS
set( FREERTOS_KERNEL_PATH "../Source" )
include(FreeRTOS_Kernel_import.cmake)

project(murmulator-os C CXX ASM)
pico_sdk_init()

option(VGA "Enable VGA" ON)
#option(TFT "Enable TFT display" OFF)
#option(ILI9341 "Enable TFT ILI9341 display" OFF)
#option(FLASH_SIZE "Target Flash Size" 16384)

set(VGA ON)

if(NOT FLASH_SIZE)
#set(FLASH_SIZE 2048)
set(FLASH_SIZE 16384)
endif ()

set(OS_FLASH_SIZE 128)

set(MOS_VERSION "0.4.0")

# Target board, the names are the same as in pico-launcher:
#  m1p1 - Murmulator 1.x
#  m2p1 - Murmulator 2.0 with RP2040
#  PCp1 - Olimex RP2040-PICO-PC
set(MOS_BOARD "m1p1" CACHE STRING "Target board: m1p1, m2p1 or PCp1")
option(I2S "I2S sound (PWM otherwise)" ON)
option(MOS_ELF "Support of applications in .elf format (only .mez otherwise)" ON)

if(NOT MOS_BOARD MATCHES "^(m1p1|m2p1|PCp1)$")
    message(FATAL_ERROR "Unknown MOS_BOARD: ${MOS_BOARD}")
endif()
if(I2S AND NOT MOS_BOARD STREQUAL "PCp1") # there is no DAC on PICO-PC
    set(MOS_VERSION "${MOS_VERSION}-i2s")
    set(I2S_SOUND ON)
endif()

# the prefix "murmulator-os-" is used by `mc` to detect an update of M-OS
if(MOS_BOARD STREQUAL "m1p1")
    SET(BUILD_NAME "${PROJECT_NAME}-${MOS_VERSION}")
else()
    SET(BUILD_NAME "${PROJECT_NAME}-${MOS_BOARD}-${MOS_VERSION}")
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

set(OUTPUT_DIR "${CMAKE_SOURCE_DIR}/bin/${CMAKE_BUILD_TYPE}")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${OUTPUT_DIR}")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${OUTPUT_DIR}")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${OUTPUT_DIR}")

set(FAMILY rp2040)
set(BOARD pico_sdk)

add_subdirectory(drivers/audio)
add_subdirectory(drivers/ps2)
add_subdirectory(drivers/fatfs)
add_subdirectory(drivers/sdcard)
add_subdirectory(drivers/nespad)
add_subdirectory(drivers/psram)

add_subdirectory(drivers/vga-nextgen)
#add_subdirectory(drivers/st7789)
add_subdirectory(drivers/hdmi)
add_subdirectory(drivers/tv)
add_subdirectory(drivers/tv-software)
add_subdirectory(drivers/graphics)

# INCLUDE FILES THAT SHOULD BE COMPILED:
file(GLOB_RECURSE SRC "src/*.cpp" "src/*.c" "drivers/usb/*.c")
#  "Minimal/*.c" ?

message(STATUS "Add source files:")
foreach (SRC_FILE IN LISTS SRC)
    message(STATUS "${SRC_FILE}")
endforeach ()
message(STATUS "")

add_executable(${PROJECT_NAME} ${SRC})

target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/api
    ${CMAKE_CURRENT_SOURCE_DIR}/drivers/usb
)

configure_file(memmap.ld.in memmap.ld @ONLY)
pico_set_linker_script(${PROJECT_NAME} ${CMAKE_CURRENT_BINARY_DIR}/memmap.ld)

pico_set_program_name(${PROJECT_NAME} "Murmulator OS")
pico_set_program_version(${PROJECT_NAME} "${MOS_VERSION}")

target_link_libraries(${PROJECT_NAME} PRIVATE
        psram
        ps2
        sdcard
        fatfs
        nespad
        audio

        graphics

        pico_runtime
        pico_stdlib
        pico_rand
        pico_multicore
        hardware_dma
        hardware_pio
        hardware_i2c
        hardware_interp
        hardware_timer
        hardware_clocks
        hardware_pwm
        hardware_flash

        tinyusb_board
        tinyusb_device
        FreeRTOS-Kernel
        FreeRTOS-Kernel-Heap4
        
)

#family_configure_device_example(${PROJECT_NAME} noos)
target_link_options(${PROJECT_NAME} PRIVATE -Xlinker --print-memory-usage)
target_include_directories(${PROJECT_NAME} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR}/drivers/usb
)

if (CMAKE_C_COMPILER_ID STREQUAL "GNU")
target_compile_options(${PROJECT_NAME} PUBLIC
        -Wno-error=suggest-attribute=format
        -Wno-error=cast-qual
        -Wno-error=unused-parameter
        -Wno-error=conversion
        -Wno-error=format=
        -Wno-error=sign-compare
        -Wno-error=missing-field-initializers
        -Wno-error=switch
        -Wno-error=implicit-fallthrough=
        -Wno-error=stringop-truncation
        -Wno-error=restrict
        -w
)
endif ()

#set(DEFAULT_VIDEO_DRIVER SOFTTV_DRV)
#set(DEFAULT_VIDEO_DRIVER RGB_DRV)
if(MOS_BOARD STREQUAL "PCp1")
    set(DEFAULT_VIDEO_DRIVER HDMI_DRV)
elseif(NOT DEFAULT_VIDEO_DRIVER)
    set(DEFAULT_VIDEO_DRIVER VGA_DRV)
endif()

target_compile_definitions(${PROJECT_NAME} PRIVATE
        OVERCLOCKING=378
        PICO_FLASH_SIZE_BYTES=16777216

        # do not touch last 512 bytes in RAM on launch app, say, no more RAM
        RESERVED_RAM=512

        # PSRAM_MUTEX=1
        PSRAM_SPINLOCK=1
        PSRAM_ASYNC=1

        #BOOT_DEBUG_ACC=0
        #DEBUG_HEAP_SIZE=256
        #DEBUG_VGA=1
        #DEBUG_APP_LOAD=1
        #CFG_TUSB_DEBUG=3

        M_API_VERSION=26
        MIN_API_VERSION=14
        MOS_VERSION_STR="${MOS_VERSION}"
        DEFAULT_VIDEO_DRIVER=${DEFAULT_VIDEO_DRIVER}
        MOS_ELF=$<BOOL:${MOS_ELF}>

        TESTS=0
)

if(MOS_BOARD STREQUAL "m1p1")
    target_compile_definitions(${PROJECT_NAME} PRIVATE
        # VGA 8 pins starts from pin:
        VGA_BASE_PIN=6

        # HDMI 8 pins starts from pin:
        HDMI_BASE_PIN=6

        # TV (RGB) 8 pins starts from pin:
        TV_BASE_PIN=6

        # TFT
        TFT_CS_PIN=6
        TFT_RST_PIN=8
        TFT_LED_PIN=9
        TFT_DC_PIN=10
        TFT_DATA_PIN=12
        TFT_CLK_PIN=13

        # SDCARD
        SDCARD_PIN_SPI0_SCK=2
        SDCARD_PIN_SPI0_MOSI=3
        SDCARD_PIN_SPI0_MISO=4
        SDCARD_PIN_SPI0_CS=5

        # PS2 keyboard
        KBD_CLOCK_PIN=0
        KBD_DATA_PIN=1

        # NES Gamepad
        NES_GPIO_CLK=14
        NES_GPIO_DATA=16
        NES_GPIO_LAT=15

        PSRAM
        PSRAM_PIN_CS=18
        PSRAM_PIN_SCK=19
        PSRAM_PIN_MOSI=20
        PSRAM_PIN_MISO=21

        WAV_IN_PIO=22

        # I2S: PWM_PIN0 - DATA, PWM_PIN1 - BCLK, PWM_PIN1+1 - LRCLK
        PWM_PIN0=26
        PWM_PIN1=27
        BEEPER_PIN=28
    )
elseif(MOS_BOARD STREQUAL "m2p1")
    target_compile_definitions(${PROJECT_NAME} PRIVATE
        VGA_BASE_PIN=12
        HDMI_BASE_PIN=12
        TV_BASE_PIN=12

        # TFT
        TFT_CS_PIN=12
        TFT_RST_PIN=14
        TFT_LED_PIN=15
        TFT_DC_PIN=16
        TFT_DATA_PIN=18
        TFT_CLK_PIN=19

        # SDCARD
        SDCARD_PIN_SPI0_SCK=6
        SDCARD_PIN_SPI0_MOSI=7
        SDCARD_PIN_SPI0_MISO=4
        SDCARD_PIN_SPI0_CS=5

        # PS2 keyboard
        KBD_CLOCK_PIN=2
        KBD_DATA_PIN=3

        # NES Gamepad
        NES_GPIO_CLK=20
        NES_GPIO_DATA=26
        NES_GPIO_LAT=21

        WAV_IN_PIO=22
    )
    if(I2S_SOUND)
        target_compile_definitions(${PROJECT_NAME} PRIVATE
            # DATA - 9, BCLK - 10, LRCLK - 11
            PWM_PIN0=9
            PWM_PIN1=10
            BEEPER_PIN=11
        )
    else()
        target_compile_definitions(${PROJECT_NAME} PRIVATE
            PWM_PIN0=10
            PWM_PIN1=11
            BEEPER_PIN=9
        )
    endif()
else() # PCp1
    target_compile_definitions(${PROJECT_NAME} PRIVATE
        PICO_PC=1
        HDMI_ONLY=1

        VGA_BASE_PIN=12
        HDMI_BASE_PIN=12
        TV_BASE_PIN=12

        # SDCARD
        SDCARD_PIN_SPI0_SCK=6
        SDCARD_PIN_SPI0_MOSI=7
        SDCARD_PIN_SPI0_MISO=4
        SDCARD_PIN_SPI0_CS=22

        # External PS2 keyboard (USB keyboards are not supported yet)
        KBD_CLOCK_PIN=0
        KBD_DATA_PIN=1

        # NES Gamepad on UEXT1
        NES_GPIO_CLK=5
        NES_GPIO_DATA=20
        NES_GPIO_LAT=9

        PWM_PIN0=27
        PWM_PIN1=28
        BEEPER_PIN=26
    )
endif()

if(I2S_SOUND)
    target_compile_definitions(${PROJECT_NAME} PRIVATE I2S_SOUND)
endif()

pico_define_boot_stage2(slower_boot2 ${PICO_DEFAULT_BOOT_STAGE2_FILE})
math(EXPR CUSTOM_XIP_BASE "1024 * (${FLASH_SIZE} - ${OS_FLASH_SIZE}) + 0x10000000")
message(STATUS "${CUSTOM_XIP_BASE}")
target_compile_definitions(slower_boot2 PRIVATE CUSTOM_XIP_BASE=${CUSTOM_XIP_BASE})
target_compile_definitions(slower_boot2 PRIVATE PICO_FLASH_SPI_CLKDIV=4)
pico_set_boot_stage2(${PROJECT_NAME} slower_boot2)


target_compile_definitions(${PROJECT_NAME} PRIVATE
    FLASH_SIZE=${FLASH_SIZE}
    OS_FLASH_SIZE=${OS_FLASH_SIZE}
)

IF (TFT)
    target_link_libraries(${PROJECT_NAME} PRIVATE st7789)
    target_compile_definitions(${PROJECT_NAME} PRIVATE TFT)
    SET(BUILD_NAME "${BUILD_NAME}-TFT")
    IF (ILI9341)
        SET(BUILD_NAME "${BUILD_NAME}-ILI9341")
        target_compile_definitions(${PROJECT_NAME} PRIVATE ILI9341)
    ELSE ()
        SET(BUILD_NAME "${BUILD_NAME}-ST7789")
    ENDIF ()
ELSE ()
    target_compile_definitions(${PROJECT_NAME} PRIVATE VGA)
    target_link_libraries(${PROJECT_NAME} PRIVATE vga-nextgen)
    target_compile_definitions(${PROJECT_NAME} PRIVATE HDMI)
    target_link_libraries(${PROJECT_NAME} PRIVATE hdmi)
    target_compile_definitions(${PROJECT_NAME} PRIVATE TV)
    target_link_libraries(${PROJECT_NAME} PRIVATE tv)
   # target_compile_definitions(${PROJECT_NAME} PRIVATE SOFTTV)
   # target_link_libraries(${PROJECT_NAME} PRIVATE tv-software)
    IF (MOS_BOARD STREQUAL "PCp1")
        # VGA and RGB drivers are linked there as a part of M-OS API only
        SET(BUILD_NAME "${BUILD_NAME}-HDMI")
    ELSE ()
        SET(BUILD_NAME "${BUILD_NAME}-VGA-HDMI-RGB")
    ENDIF ()
ENDIF ()

set_target_properties(${PROJECT_NAME} PROPERTIES OUTPUT_NAME "${BUILD_NAME}")

pico_enable_stdio_uart(${PROJECT_NAME} 0)
pico_enable_stdio_usb(${PROJECT_NAME} 0)

#pico_set_binary_type(${PROJECT_NAME} no_flash)
#pico_set_binary_type(${PROJECT_NAME} copy_to_ram)

pico_add_extra_outputs(${PROJECT_NAME})
