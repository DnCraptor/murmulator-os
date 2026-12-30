cmake_minimum_required(VERSION 3.22)
include(pico_sdk_import.cmake)

option(FLASH_SIZE "Target Flash Size" 4096)

if(NOT FLASH_SIZE)
set(FLASH_SIZE 4096)
endif ()

project(murmulator-os-drvs-vga C CXX ASM)
pico_sdk_init()

SET(BUILD_NAME "vga.drv")

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

set(OUTPUT_DIR "${CMAKE_SOURCE_DIR}/../../bin/${CMAKE_BUILD_TYPE}")
set(COMPILED_DIR "${CMAKE_SOURCE_DIR}/../../apps/compiled")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${OUTPUT_DIR}")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${OUTPUT_DIR}")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${OUTPUT_DIR}")

set(FAMILY rp2040)
set(BOARD pico_sdk)

add_executable(${PROJECT_NAME} vga.c)

target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../../api
)

configure_file(memmap.ld.in memmap.ld @ONLY)
pico_set_linker_script(${PROJECT_NAME} ${CMAKE_CURRENT_BINARY_DIR}/memmap.ld)

pico_set_program_name(${PROJECT_NAME} "Murmulator OS video driver: VGA")
pico_set_program_version(${PROJECT_NAME} "test")

target_link_libraries(${PROJECT_NAME} PRIVATE
   # pico_runtime
   # pico_stdlib
)

#family_configure_device_example(${PROJECT_NAME} noos)
# -fPIC -shared
target_link_options(${PROJECT_NAME} PRIVATE -Xlinker --print-memory-usage -r)

if (CMAKE_C_COMPILER_ID STREQUAL "GNU")
target_compile_options(${PROJECT_NAME} PUBLIC
        -fno-jump-tables
        -fno-exceptions
)
endif ()

set_target_properties(${PROJECT_NAME} PROPERTIES OUTPUT_NAME "${BUILD_NAME}")

#pico_enable_stdio_uart(${PROJECT_NAME} 0)
#pico_enable_stdio_usb(${PROJECT_NAME} 0)

include(${CMAKE_CURRENT_LIST_DIR}/../../tools/mez.cmake)
add_mez_output(${PROJECT_NAME} ${COMPILED_DIR}/${BUILD_NAME})
