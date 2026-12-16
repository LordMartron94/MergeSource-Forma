cmake_minimum_required(VERSION 3.20)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(FormaPython LANGUAGES C)

    # A standalone wheel consumes an already built Forma and its public headers.
    find_path(FORMA_INCLUDE_DIR forma.h REQUIRED)
    find_path(NEXUS_INCLUDE_DIR nexus.h REQUIRED)
    find_path(ECHO_INCLUDE_DIR echo.h REQUIRED)
    find_path(STB_INCLUDE_DIR stb_sprintf.h REQUIRED)
    find_library(FORMA_LIBRARY NAMES forma REQUIRED)
    find_library(NEXUS_LIBRARY NAMES nexus REQUIRED)
    find_library(ECHO_LIBRARY NAMES echo REQUIRED)

    add_library(Forma::Forma INTERFACE IMPORTED)
    set_target_properties(Forma::Forma PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES "${FORMA_INCLUDE_DIR};${NEXUS_INCLUDE_DIR};${ECHO_INCLUDE_DIR};${STB_INCLUDE_DIR}"
        INTERFACE_LINK_LIBRARIES "${FORMA_LIBRARY};${NEXUS_LIBRARY};${ECHO_LIBRARY}"
    )

    option(FORMA_INDEX_64 "Match a Forma built with 64-bit record indices" OFF)
    if(FORMA_INDEX_64)
        set_property(TARGET Forma::Forma PROPERTY INTERFACE_COMPILE_DEFINITIONS FORMA_INDEX_64)
    endif()
endif()

find_package(Python3 3.12 REQUIRED COMPONENTS Interpreter Development.Module)

Python3_add_library(forma_python MODULE WITH_SOABI src/forma/_native.c)
target_link_libraries(forma_python PRIVATE Forma::Forma)
set_target_properties(forma_python PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
    OUTPUT_NAME _native
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/forma"
)

foreach(forma_python_file __init__.py _native.py _native.pyi py.typed)
    configure_file("src/forma/${forma_python_file}" "forma/${forma_python_file}" COPYONLY)
    install(FILES "src/forma/${forma_python_file}" DESTINATION forma)
endforeach()

install(TARGETS forma_python LIBRARY DESTINATION forma RUNTIME DESTINATION forma)

if(BUILD_TESTING)
    add_test(NAME forma_python_bindings
        COMMAND "${CMAKE_COMMAND}" -E env
            "PYTHONPATH=${CMAKE_CURRENT_BINARY_DIR}"
            "${Python3_EXECUTABLE}" -m unittest discover
            -s "${CMAKE_CURRENT_SOURCE_DIR}/tests" -v
    )
    set_tests_properties(forma_python_bindings PROPERTIES TIMEOUT 60)
endif()
