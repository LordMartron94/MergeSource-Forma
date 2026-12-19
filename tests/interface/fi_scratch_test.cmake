# Prepares a fresh scratch directory and runs a compiler test in it.
#   cmake -DTEST=<fi_compiler_tests> -DSCRATCH=<directory> -DMODE=<paths|limits> -P fi_scratch_test.cmake
# paths: the directory holds roots/a with a regular module, a symbolic link, a directory named like a module and two modules that
#   import them, and a Local.fidl beside the roots that no root contains. The symbolic link is made here because a checkout may not keep one.
# limits: the directory is empty; the test writes the files it needs.
foreach(required TEST SCRATCH MODE)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "fi_scratch_test: ${required} is required")
    endif()
endforeach()

file(REMOVE_RECURSE "${SCRATCH}")
file(MAKE_DIRECTORY "${SCRATCH}")

if(MODE STREQUAL "paths")
    file(MAKE_DIRECTORY "${SCRATCH}/roots/a/Dir.fidl")
    file(WRITE "${SCRATCH}/roots/a/Dir.fidl/inside.txt" "A directory that a module name must not turn into a file.\n")
    file(WRITE "${SCRATCH}/roots/a/Real.fidl" "module Real;\n")
    file(WRITE "${SCRATCH}/roots/a/Ok.fidl" "module Ok;\n")
    file(WRITE "${SCRATCH}/roots/a/Imports.fidl" "module Imports;\n\nimport Ok;\nimport Linked;\n")
    file(WRITE "${SCRATCH}/roots/a/ImportsDir.fidl" "module ImportsDir;\n\nimport Ok;\nimport Dir;\n")
    file(WRITE "${SCRATCH}/Local.fidl" "module Local;\n")
    file(CREATE_LINK "Real.fidl" "${SCRATCH}/roots/a/Linked.fidl" SYMBOLIC RESULT link_result)

    if(NOT link_result STREQUAL "0")
        message(FATAL_ERROR "fi_scratch_test: cannot create a symbolic link: ${link_result}")
    endif()

    set(arguments paths)
elseif(MODE STREQUAL "limits")
    set(arguments limits "${SCRATCH}")
else()
    message(FATAL_ERROR "fi_scratch_test: unknown MODE ${MODE}")
endif()

execute_process(
    COMMAND "${TEST}" ${arguments}
    WORKING_DIRECTORY "${SCRATCH}"
    RESULT_VARIABLE status
    OUTPUT_VARIABLE standard_output
    ERROR_VARIABLE standard_error)

if(NOT status EQUAL 0)
    message(FATAL_ERROR "${MODE}: exit status ${status}\n${standard_output}${standard_error}")
endif()

message(STATUS "fi_scratch_test ${MODE}: passed")
