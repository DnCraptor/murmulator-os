cmake_minimum_required(VERSION 3.22)
include(pico_sdk_import.cmake)

option(FLASH_SIZE "Target Flash Size" 4096)

if(NOT FLASH_SIZE)
set(FLASH_SIZE 4096)
endif ()

project(murmulator-os-drvs-hdmi C CXX ASM)
pico_sdk_init()

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

set(OUTPUT_DIR "${CMAKE_SOURCE_DIR}/../../bin/${CMAKE_BUILD_TYPE}")
set(COMPILED_DIR "${CMAKE_SOURCE_DIR}/../../apps/compiled")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${OUTPUT_DIR}")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${OUTPUT_DIR}")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${OUTPUT_DIR}")

set(FAMILY rp2040)
set(BOARD pico_sdk)

include(${CMAKE_CURRENT_LIST_DIR}/../../tools/mez.cmake)

configure_file(memmap.ld.in memmap.ld @ONLY)

foreach (OUTPUT hdmi rgb softtv)

set(TARGET ${OUTPUT}.drv)
add_executable(${TARGET} hdmi.c)

target_include_directories(${TARGET} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../../api
)

pico_set_linker_script(${TARGET} ${CMAKE_CURRENT_BINARY_DIR}/memmap.ld)

pico_set_program_name(${TARGET} "Murmulator OS video driver: ${OUTPUT}")
pico_set_program_version(${TARGET} "test")

target_link_libraries(${TARGET} PRIVATE
   # pico_runtime
   # pico_stdlib
)

#family_configure_device_example(${TARGET} noos)
# -fPIC -shared
target_link_options(${TARGET} PRIVATE -Xlinker --print-memory-usage -r)

if (CMAKE_C_COMPILER_ID STREQUAL "GNU")
target_compile_options(${TARGET} PUBLIC
        -fno-jump-tables
        -fno-exceptions
)
endif ()

if (OUTPUT STREQUAL "rgb")
    target_compile_definitions(${TARGET} PRIVATE RGB_OUTPUT)
elseif (OUTPUT STREQUAL "softtv")
    target_compile_definitions(${TARGET} PRIVATE SOFTTV_OUTPUT)
endif ()

set_target_properties(${TARGET} PROPERTIES OUTPUT_NAME "${TARGET}")

#pico_enable_stdio_uart(${TARGET} 0)
#pico_enable_stdio_usb(${TARGET} 0)
add_mez_output(${TARGET} ${COMPILED_DIR}/${TARGET})

endforeach ()
