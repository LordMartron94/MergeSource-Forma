# Runs one command in a working directory and compares its output with committed text, in two separate processes.
#   cmake -DCOMMAND=<program;argument;...> -DWORKING_DIRECTORY=<directory> -DEXPECTED_STATUS=<n>
#         [-DEXPECTED_STDOUT=<file>] [-DEXPECTED_STDERR=<file>] -P fi_golden_test.cmake
# A stream without an expected file must be empty. Both runs must print identical text, which is what makes a golden file possible.
foreach(required COMMAND WORKING_DIRECTORY EXPECTED_STATUS)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "fi_golden_test: ${required} is required")
    endif()
endforeach()

set(want_stdout "")
set(want_stderr "")

if(DEFINED EXPECTED_STDOUT)
    file(READ "${EXPECTED_STDOUT}" want_stdout)
endif()

if(DEFINED EXPECTED_STDERR)
    file(READ "${EXPECTED_STDERR}" want_stderr)
endif()

foreach(run 1 2)
    execute_process(
        COMMAND ${COMMAND}
        WORKING_DIRECTORY "${WORKING_DIRECTORY}"
        RESULT_VARIABLE status
        OUTPUT_VARIABLE standard_output
        ERROR_VARIABLE standard_error)

    if(NOT status EQUAL EXPECTED_STATUS)
        message(FATAL_ERROR "run ${run}: exit status ${status}, expected ${EXPECTED_STATUS}\n${standard_error}")
    endif()

    if(NOT standard_output STREQUAL want_stdout)
        message(FATAL_ERROR "run ${run}: standard output differs\n--- expected\n${want_stdout}\n--- actual\n${standard_output}")
    endif()

    if(NOT standard_error STREQUAL want_stderr)
        message(FATAL_ERROR "run ${run}: standard error differs\n--- expected\n${want_stderr}\n--- actual\n${standard_error}")
    endif()
endforeach()

message(STATUS "fi_golden_test: both runs matched")
