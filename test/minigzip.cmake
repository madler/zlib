cmake_minimum_required(VERSION 3.15)

function(run_minigzip output)
    execute_process(
        COMMAND ${EMULATOR} "${MINIGZIP}" -c ${ARGN}
        OUTPUT_FILE "${output}"
        RESULT_VARIABLE result)
    if(NOT result STREQUAL "0")
        message(FATAL_ERROR "minigzip -c ${ARGN} failed (${result})")
    endif()
endfunction()

# Generate independent members so either direction can fail on its own.
file(WRITE first "one\n")
file(WRITE second "two\n")
run_minigzip(first.gz first)
run_minigzip(second.gz second)

if(MODE STREQUAL "compress")
    run_minigzip(combined first second)
    file(READ first.gz first HEX)
    file(READ second.gz second HEX)
else()
    run_minigzip(combined -d first.gz second.gz)
    file(READ first first HEX)
    file(READ second second HEX)
endif()

file(READ combined actual HEX)
if(NOT actual STREQUAL "${first}${second}")
    message(FATAL_ERROR "Incorrect multi-file ${MODE} output")
endif()
