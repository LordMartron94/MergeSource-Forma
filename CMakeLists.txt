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

add_executable(forma_codegen tools/forma_codegen.c)
target_link_libraries(forma_codegen PRIVATE MergeSource::Options Forma::Forma)

if(BUILD_TESTING)
    foreach(forma_test handle evolution journal format parser fuzz)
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
    foreach(forma_test swap handle evolution format fuzz)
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
