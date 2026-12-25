file(GLOB_RECURSE forma_sources CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.c"
)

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
    add_custom_target(forma_generated_headers DEPENDS "${forma_generated}")
    # The workspace's `make check` makes these without building the rest.
    if(TARGET ergon_generated_headers)
        add_dependencies(ergon_generated_headers forma_generated_headers)
    endif()
    add_executable(forma_codegen_tests tests/f_codegen_tests.c tests/f_codegen_source.c "${forma_generated}")
    add_dependencies(forma_codegen_tests forma_generated_headers)
    target_include_directories(forma_codegen_tests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_link_libraries(forma_codegen_tests PRIVATE MergeSource::Options Forma::Forma)
    target_compile_definitions(forma_codegen_tests
        PRIVATE "FORMA_TEST_DIRECTORY=\"${CMAKE_CURRENT_BINARY_DIR}\"" "FORMA_TEST_SOURCE=\"${forma_sample}\""
    )
    add_test(NAME forma_codegen_tests COMMAND forma_codegen_tests)
    set_tests_properties(forma_codegen_tests PROPERTIES TIMEOUT 120)
endif()
