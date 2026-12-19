file(GLOB_RECURSE forma_sources CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.c"
)
# The interface compiler is its own library below; the document library must never compile it or link Logos.
list(FILTER forma_sources EXCLUDE REGEX "/src/interface/")

add_library(forma SHARED ${forma_sources})
add_library(Forma::Forma ALIAS forma)

target_include_directories(forma PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(forma
    PRIVATE MergeSource::Options
    PUBLIC Nexus::Nexus Echo::Echo
)

# Record numbers and links are 32-bit unless a program needs tables past two billion records.
option(FORMA_INDEX_64 "Build Forma with 64-bit record numbers and links" OFF)
if(FORMA_INDEX_64)
    target_compile_definitions(forma PUBLIC FORMA_INDEX_64)
endif()

option(FORMA_BUILD_PYTHON "Build the CPython bindings" OFF)
if(FORMA_BUILD_PYTHON)
    add_subdirectory(python)
endif()

# FIDL, the interface description language (FIDL.md): a second, optional library. It links Logos but not the document
# library, so a checkout without Logos builds Forma with FORMA_BUILD_INTERFACE=OFF.
option(FORMA_BUILD_INTERFACE "Build Forma::Interface, the FIDL compiler library" ON)
if(FORMA_BUILD_INTERFACE)
    file(GLOB_RECURSE forma_interface_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/interface/*.c")
    add_library(forma_interface SHARED ${forma_interface_sources})
    add_library(Forma::Interface ALIAS forma_interface)
    target_include_directories(forma_interface PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    target_link_libraries(forma_interface
        PRIVATE MergeSource::Options Logos::Logos
        PUBLIC Nexus::Nexus Echo::Echo
    )

    # The command line: forma_interface check. The target has another name because the library already owns forma_interface.
    add_executable(forma_interface_cli tools/forma_interface.c)
    set_target_properties(forma_interface_cli PROPERTIES OUTPUT_NAME forma_interface)
    target_link_libraries(forma_interface_cli PRIVATE MergeSource::Options Forma::Interface)

    # The grammar is built into the library as the exact bytes of spec/fidl.gen, so a relocated binary needs no source tree.
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/spec/fidl.gen")
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/spec/fidl.gen" forma_interface_grammar_hex HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," forma_interface_grammar_bytes "${forma_interface_grammar_hex}")
    string(REPEAT "0x[0-9a-f][0-9a-f]," 16 forma_interface_grammar_row)
    string(REGEX REPLACE "(${forma_interface_grammar_row})" "\\1\n" forma_interface_grammar_bytes "${forma_interface_grammar_bytes}")
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/fi_grammar_text.h" CONTENT
        "#pragma once\n/* Generated from spec/fidl.gen; do not edit. */\nstatic const unsigned char forma_interface_grammar_text[] = {\n${forma_interface_grammar_bytes}\n};\n")

    # Editor artifacts come from the same grammar and the generic Genesis mapping; nothing is written by hand.
    include("${PROJECT_SOURCE_DIR}/libs/logos/cmake/LogosGenesis.cmake")
    set(FORMA_SUBLIME_PACKAGE_DIRECTORY "" CACHE PATH "Install the FIDL syntax into this Sublime Packages/User directory")
    set(forma_interface_sublime_install "")
    if(FORMA_SUBLIME_PACKAGE_DIRECTORY)
        set(forma_interface_sublime_install INSTALL_DIRECTORY "${FORMA_SUBLIME_PACKAGE_DIRECTORY}")
    endif()
    logos_genesis_sublime(forma_interface_sublime
        GRAMMAR "${CMAKE_CURRENT_SOURCE_DIR}/spec/fidl.gen"
        MAPPING "${CMAKE_CURRENT_SOURCE_DIR}/spec/fidl.mapping"
        ${forma_interface_sublime_install})
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/spec/sublime/Comments (Fidl).tmPreferences"
        "${forma_interface_sublime_OUTPUT_DIRECTORY}/Comments (Fidl).tmPreferences" COPYONLY)
    if(FORMA_SUBLIME_PACKAGE_DIRECTORY)
        add_custom_command(TARGET forma_interface_sublime POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${forma_interface_sublime_OUTPUT_DIRECTORY}/Comments (Fidl).tmPreferences"
                "${FORMA_SUBLIME_PACKAGE_DIRECTORY}/Comments (Fidl).tmPreferences"
            VERBATIM)
    endif()
endif()

add_executable(forma_codegen tools/forma_codegen.c)
target_link_libraries(forma_codegen PRIVATE MergeSource::Options Forma::Forma)

add_executable(forma_benchmark EXCLUDE_FROM_ALL benchmarks/f_benchmark.c)
target_link_libraries(forma_benchmark PRIVATE MergeSource::Options Forma::Forma)

# Marshal is not part of the workspace: give its source directory to build the same workload against it.
set(FORMA_MARSHAL_DIRECTORY "" CACHE PATH "Marshal sources, to benchmark Forma against it")
if(FORMA_MARSHAL_DIRECTORY)
    file(GLOB forma_marshal_sources "${FORMA_MARSHAL_DIRECTORY}/marshal_*.c" "${FORMA_MARSHAL_DIRECTORY}/f_*.c")
    list(FILTER forma_marshal_sources EXCLUDE REGEX "/(marshal_test[^/]*|f_mem_debug[^/]*)[.]c$")
    add_library(forma_marshal STATIC EXCLUDE_FROM_ALL ${forma_marshal_sources})
    target_include_directories(forma_marshal PUBLIC "${FORMA_MARSHAL_DIRECTORY}")
    set_target_properties(forma_marshal PROPERTIES C_STANDARD 99 C_EXTENSIONS ON)
    target_compile_options(forma_marshal PRIVATE -w)
    add_executable(forma_marshal_benchmark EXCLUDE_FROM_ALL benchmarks/f_marshal_benchmark.c)
    set_target_properties(forma_marshal_benchmark PROPERTIES C_STANDARD 99 C_EXTENSIONS ON)
    target_link_libraries(forma_marshal_benchmark PRIVATE forma_marshal m)
endif()

if(BUILD_TESTING)
    foreach(forma_test handle evolution journal format parser record fuzz)
        set(forma_test_target "forma_${forma_test}_tests")
        add_executable(${forma_test_target} "tests/f_${forma_test}_tests.c")
        target_link_libraries(${forma_test_target} PRIVATE MergeSource::Options Forma::Forma)
        target_compile_definitions(${forma_test_target}
            PRIVATE "FORMA_TEST_DIRECTORY=\"${CMAKE_CURRENT_BINARY_DIR}\""
        )
        add_test(NAME ${forma_test_target} COMMAND ${forma_test_target})
        set_tests_properties(${forma_test_target} PROPERTIES TIMEOUT 120)
    endforeach()

    # The same sources with byte swapping forced on, so the path a big-endian machine takes runs here.
    add_library(forma_swapped STATIC ${forma_sources})
    target_include_directories(forma_swapped PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_definitions(forma_swapped PRIVATE FORMA_FORCE_BYTE_SWAP=1)
    target_link_libraries(forma_swapped
        PRIVATE MergeSource::Options
        PUBLIC Nexus::Nexus Echo::Echo
    )
    foreach(forma_test swap handle evolution format record fuzz)
        set(forma_test_target "forma_swapped_${forma_test}_tests")
        add_executable(${forma_test_target} "tests/f_${forma_test}_tests.c")
        target_link_libraries(${forma_test_target} PRIVATE MergeSource::Options forma_swapped)
        target_compile_definitions(${forma_test_target}
            PRIVATE "FORMA_TEST_DIRECTORY=\"${CMAKE_CURRENT_BINARY_DIR}/swapped\""
        )
        add_test(NAME ${forma_test_target} COMMAND ${forma_test_target})
        set_tests_properties(${forma_test_target} PROPERTIES TIMEOUT 120)
    endforeach()
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/swapped")

    # The other record number width, so both builds are exercised whichever one forma is.
    add_library(forma_wide STATIC ${forma_sources})
    target_include_directories(forma_wide PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_definitions(forma_wide PUBLIC FORMA_INDEX_64)
    target_link_libraries(forma_wide
        PRIVATE MergeSource::Options
        PUBLIC Nexus::Nexus Echo::Echo
    )
    foreach(forma_test handle evolution journal format parser record fuzz)
        set(forma_test_target "forma_wide_${forma_test}_tests")
        add_executable(${forma_test_target} "tests/f_${forma_test}_tests.c")
        target_link_libraries(${forma_test_target} PRIVATE MergeSource::Options forma_wide)
        target_compile_definitions(${forma_test_target}
            PRIVATE "FORMA_TEST_DIRECTORY=\"${CMAKE_CURRENT_BINARY_DIR}/wide\""
        )
        add_test(NAME ${forma_test_target} COMMAND ${forma_test_target})
        set_tests_properties(${forma_test_target} PROPERTIES TIMEOUT 120)
    endforeach()
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/wide")

    # The generated header is made at build time from the sample, then compiled and used.
    set(forma_sample "${CMAKE_CURRENT_SOURCE_DIR}/tests/f_codegen_sample.h")
    set(forma_generated "${CMAKE_CURRENT_BINARY_DIR}/generated/f_codegen_generated.h")
    add_custom_command(
        OUTPUT "${forma_generated}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated"
        COMMAND forma_codegen "${forma_sample}" game "${forma_generated}"
        DEPENDS forma_codegen "${forma_sample}"
        VERBATIM
    )
    add_executable(forma_codegen_tests tests/f_codegen_tests.c tests/f_codegen_source.c "${forma_generated}")
    target_include_directories(forma_codegen_tests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_link_libraries(forma_codegen_tests PRIVATE MergeSource::Options Forma::Forma)
    target_compile_definitions(forma_codegen_tests
        PRIVATE "FORMA_TEST_DIRECTORY=\"${CMAKE_CURRENT_BINARY_DIR}\"" "FORMA_TEST_SOURCE=\"${forma_sample}\""
    )
    add_test(NAME forma_codegen_tests COMMAND forma_codegen_tests)
    set_tests_properties(forma_codegen_tests PROPERTIES TIMEOUT 120)
endif()

if(BUILD_TESTING AND FORMA_BUILD_INTERFACE)
    add_executable(forma_interface_grammar_tests tests/interface/fi_grammar_tests.c)
    target_link_libraries(forma_interface_grammar_tests PRIVATE MergeSource::Options Forma::Interface Logos::Logos)
    target_compile_definitions(forma_interface_grammar_tests PRIVATE
        "FORMA_INTERFACE_TEST_GRAMMAR=\"${CMAKE_CURRENT_SOURCE_DIR}/spec/fidl.gen\""
        "FORMA_INTERFACE_TEST_SPECIFICATION=\"${CMAKE_CURRENT_SOURCE_DIR}/FIDL.md\""
        "FORMA_INTERFACE_TEST_WRONG_GRAMMAR=\"${PROJECT_SOURCE_DIR}/libs/logos/stdlib/JSON.gen\""
    )

    add_test(NAME forma_interface_grammar COMMAND forma_interface_grammar_tests conformance)
    add_test(NAME forma_interface_grammar_expressions COMMAND forma_interface_grammar_tests expressions)
    add_test(NAME forma_interface_grammar_lexical COMMAND forma_interface_grammar_tests lexical)
    add_test(NAME forma_interface_grammar_embed COMMAND forma_interface_grammar_tests embed)
    add_test(NAME forma_interface_grammar_limits COMMAND forma_interface_grammar_tests limits)
    # The compiler API: the executable runs the module, path, limit and inspect tests; CMake scripts drive the golden text.
    add_executable(forma_interface_compiler_tests tests/interface/fi_compiler_tests.c)
    target_link_libraries(forma_interface_compiler_tests PRIVATE MergeSource::Options Forma::Interface Logos::Logos)
    add_executable(forma_interface_examples tests/interface/fi_examples.c)
    target_link_libraries(forma_interface_examples PRIVATE MergeSource::Options Forma::Interface)
    set(forma_interface_fixtures "${CMAKE_CURRENT_SOURCE_DIR}/tests/interface/fixtures")
    set(forma_interface_scratch "${CMAKE_CURRENT_BINARY_DIR}/interface_scratch")

    add_test(NAME forma_interface_examples
        COMMAND ${CMAKE_COMMAND}
            "-DCOMMAND=$<TARGET_FILE:forma_interface_examples>"
            "-DWORKING_DIRECTORY=${forma_interface_fixtures}"
            -DEXPECTED_STATUS=0
            "-DEXPECTED_STDOUT=${CMAKE_CURRENT_SOURCE_DIR}/tests/interface/expected/examples.stdout"
            "-DEXPECTED_STDERR=${CMAKE_CURRENT_SOURCE_DIR}/tests/interface/expected/examples.stderr"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/interface/fi_golden_test.cmake")
    add_test(NAME forma_interface_modules COMMAND forma_interface_compiler_tests modules)
    set_tests_properties(forma_interface_modules PROPERTIES WORKING_DIRECTORY "${forma_interface_fixtures}")
    add_test(NAME forma_interface_diagnostics
        COMMAND ${CMAKE_COMMAND} "-DCLI=$<TARGET_FILE:forma_interface_cli>" "-DFIXTURES=${forma_interface_fixtures}" -DGROUP=rules
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/interface/fi_cases_test.cmake")
    add_test(NAME forma_interface_cli_check
        COMMAND ${CMAKE_COMMAND} "-DCLI=$<TARGET_FILE:forma_interface_cli>" "-DFIXTURES=${forma_interface_fixtures}" -DGROUP=cli
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/interface/fi_cases_test.cmake")
    add_test(NAME forma_interface_inspect_modules
        COMMAND ${CMAKE_COMMAND}
            "-DCOMMAND=$<TARGET_FILE:forma_interface_compiler_tests>;inspect;inspect/root;Kinds;Faulty"
            "-DWORKING_DIRECTORY=${forma_interface_fixtures}"
            -DEXPECTED_STATUS=0
            "-DEXPECTED_STDOUT=${CMAKE_CURRENT_SOURCE_DIR}/tests/interface/expected/inspect_modules.json"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/interface/fi_golden_test.cmake")
    add_test(NAME forma_interface_paths
        COMMAND ${CMAKE_COMMAND} "-DTEST=$<TARGET_FILE:forma_interface_compiler_tests>" "-DSCRATCH=${forma_interface_scratch}/paths" -DMODE=paths
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/interface/fi_scratch_test.cmake")
    add_test(NAME forma_interface_limits
        COMMAND ${CMAKE_COMMAND} "-DTEST=$<TARGET_FILE:forma_interface_compiler_tests>" "-DSCRATCH=${forma_interface_scratch}/limits" -DMODE=limits
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/interface/fi_scratch_test.cmake")
    # The scaling benchmark is built on request (cmake --build <directory> --target forma_interface_scaling) and is not a CTest, because
    # its answer is a measurement: run it in a Release build and read the table.
    add_executable(forma_interface_scaling EXCLUDE_FROM_ALL tests/interface/fi_scaling.c)
    target_link_libraries(forma_interface_scaling PRIVATE MergeSource::Options Forma::Interface)

    set_tests_properties(forma_interface_examples forma_interface_modules forma_interface_diagnostics forma_interface_cli_check
        forma_interface_inspect_modules forma_interface_paths forma_interface_limits PROPERTIES TIMEOUT 120)

    add_test(NAME forma_interface_grammar_relocated
        COMMAND ${CMAKE_COMMAND}
            "-DTEST_EXECUTABLE=$<TARGET_FILE:forma_interface_grammar_tests>"
            "-DSCRATCH_DIRECTORY=${CMAKE_CURRENT_BINARY_DIR}/relocated"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/interface/fi_relocated_test.cmake")
    set_tests_properties(forma_interface_grammar forma_interface_grammar_expressions forma_interface_grammar_lexical
        forma_interface_grammar_embed forma_interface_grammar_limits forma_interface_grammar_relocated PROPERTIES TIMEOUT 120)

    # The editor test drives the Genesis tool, which Logos builds after this file is read, so it is named by a generator expression:
    # the Sublime syntax it generates from the grammar and mapping, and its language server.
    find_package(Python3 COMPONENTS Interpreter)

    if(Python3_FOUND)
        add_test(NAME forma_interface_editor
            COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_CURRENT_SOURCE_DIR}/tests/interface/fi_editor_tests.py"
                "$<TARGET_FILE:genesis>"
                "${CMAKE_CURRENT_SOURCE_DIR}/spec/fidl.gen"
                "${CMAKE_CURRENT_SOURCE_DIR}/spec/fidl.mapping"
                "${forma_interface_sublime_OUTPUT_DIRECTORY}")
        set_tests_properties(forma_interface_editor PROPERTIES TIMEOUT 120)
    else()
        message(STATUS "Forma interface: Python 3 is missing, so forma_interface_editor is not registered")
    endif()
endif()
