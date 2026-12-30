# Conversion of a relocatable .elf (it should be linked with -r) to MEZ, see src/mez.h
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(ELF2MEZ ${CMAKE_CURRENT_LIST_DIR}/elf2mez.py)

function(add_mez_output TARGET FILE_NAME)
    add_custom_command(TARGET ${TARGET} POST_BUILD
        COMMAND ${Python3_EXECUTABLE} ${ELF2MEZ} $<TARGET_FILE:${TARGET}> ${FILE_NAME}
        VERBATIM
    )
endfunction()
