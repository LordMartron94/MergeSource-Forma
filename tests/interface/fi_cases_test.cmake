# Runs the command line on every case directory of a fixture group and compares what it prints with the committed text.
#   cmake -DCLI=<forma_interface> -DFIXTURES=<fixtures directory> -DGROUP=<rules|cli> -P fi_cases_test.cmake
# A case directory holds case.cmake (MODULE, ROOTS, MAPS and STATUS, or ARGS and STATUS) and expected.stderr. Each case runs twice,
# in two processes, and both runs must print the same text: the diagnostics are deterministic.
foreach(required CLI FIXTURES GROUP)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "fi_cases_test: ${required} is required")
    endif()
endforeach()

file(GLOB case_files RELATIVE "${FIXTURES}" "${FIXTURES}/${GROUP}/*/case.cmake")
list(SORT case_files)

if(NOT case_files)
    message(FATAL_ERROR "fi_cases_test: no case in ${FIXTURES}/${GROUP}")
endif()

set(passed 0)

foreach(case_file IN LISTS case_files)
    get_filename_component(case_directory "${case_file}" DIRECTORY)
    unset(MODULE)
    unset(ROOTS)
    unset(MAPS)
    unset(ARGS)
    unset(STATUS)
    include("${FIXTURES}/${case_file}")

    if(DEFINED ARGS)
        set(arguments ${ARGS})
    else()
        set(arguments check --module "${MODULE}")

        foreach(root IN LISTS ROOTS)
            list(APPEND arguments --root "${root}")
        endforeach()

        foreach(map IN LISTS MAPS)
            list(APPEND arguments --map "${map}")
        endforeach()
    endif()

    file(READ "${FIXTURES}/${case_directory}/expected.stderr" expected)
    set(first_run "")

    foreach(run 1 2)
        execute_process(
            COMMAND "${CLI}" ${arguments}
            WORKING_DIRECTORY "${FIXTURES}"
            RESULT_VARIABLE status
            OUTPUT_VARIABLE standard_output
            ERROR_VARIABLE standard_error)

        if(NOT status EQUAL STATUS)
            message(FATAL_ERROR "${case_directory}: exit status ${status}, expected ${STATUS}\n${standard_error}")
        endif()

        if(NOT standard_output STREQUAL "")
            message(FATAL_ERROR "${case_directory}: unexpected output on standard output:\n${standard_output}")
        endif()

        if(NOT standard_error STREQUAL expected)
            message(FATAL_ERROR "${case_directory}: standard error differs from expected.stderr\n--- expected\n${expected}\n--- actual\n${standard_error}")
        endif()

        if(run EQUAL 1)
            set(first_run "${standard_error}")
        elseif(NOT standard_error STREQUAL first_run)
            message(FATAL_ERROR "${case_directory}: the two processes printed different text")
        endif()
    endforeach()

    math(EXPR passed "${passed} + 1")
endforeach()

message(STATUS "fi_cases_test ${GROUP}: ${passed} cases passed, each in two processes")
