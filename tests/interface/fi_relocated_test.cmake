# Runs the grammar test from a copy in an empty directory, with that directory as the working directory, so the run holds nothing of
# the source tree: the FIDL grammar must come from the library, which the copy finds through the runtime path the build gave it.
#
# Usage: cmake -DTEST_EXECUTABLE=<file> -DSCRATCH_DIRECTORY=<dir> -P fi_relocated_test.cmake

if(NOT TEST_EXECUTABLE OR NOT SCRATCH_DIRECTORY)
    message(FATAL_ERROR "TEST_EXECUTABLE and SCRATCH_DIRECTORY are required")
endif()

file(REMOVE_RECURSE "${SCRATCH_DIRECTORY}")
file(MAKE_DIRECTORY "${SCRATCH_DIRECTORY}")
file(COPY "${TEST_EXECUTABLE}" DESTINATION "${SCRATCH_DIRECTORY}")
get_filename_component(executable_name "${TEST_EXECUTABLE}" NAME)

execute_process(
    COMMAND "${SCRATCH_DIRECTORY}/${executable_name}" relocated
    WORKING_DIRECTORY "${SCRATCH_DIRECTORY}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE errors)

message("${output}${errors}")

if(NOT result EQUAL 0)
    message(FATAL_ERROR "the relocated test ended with ${result}")
endif()

file(REMOVE_RECURSE "${SCRATCH_DIRECTORY}")
