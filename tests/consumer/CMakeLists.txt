cmake_minimum_required(VERSION 3.5...${CMAKE_VERSION})
project(easy_profiler_install_consumer LANGUAGES CXX)

find_package(easy_profiler ${EASY_EXPECTED_VERSION} EXACT CONFIG REQUIRED
    PATHS "${EASY_PACKAGE_PREFIX}" NO_DEFAULT_PATH)

if (BUILD_SHARED_LIBS)
    set(expected_type SHARED_LIBRARY)
else ()
    set(expected_type STATIC_LIBRARY)
endif ()
get_target_property(actual_type easy_profiler::easy_profiler TYPE)
if (NOT actual_type STREQUAL expected_type)
    message(FATAL_ERROR "expected ${expected_type} in ${EASY_PACKAGE_PREFIX}, found ${actual_type}")
endif ()

add_executable(easy_profiler_install_consumer main.cpp)
target_link_libraries(easy_profiler_install_consumer PRIVATE
    easy_profiler::easy_profiler
)
if (easy_profiler_VERSION)
    target_compile_definitions(easy_profiler_install_consumer PRIVATE
        EASY_PACKAGE_VERSION="${easy_profiler_VERSION}"
    )
endif ()
set_target_properties(easy_profiler_install_consumer PROPERTIES
    CXX_STANDARD 11
    CXX_STANDARD_REQUIRED ON
)

# Consumers also use the v2.1 target name to copy the installed binary.
add_custom_command(TARGET easy_profiler_install_consumer POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E compare_files
        $<TARGET_FILE:easy_profiler> $<TARGET_FILE:easy_profiler::easy_profiler>
    VERBATIM
)

# Windows does not use an executable RPATH. Put the imported runtime next to
# the smoke-test executable so the shared-library configuration can run too.
if (WIN32)
    add_custom_command(TARGET easy_profiler_install_consumer POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:easy_profiler::easy_profiler>
            $<TARGET_FILE_DIR:easy_profiler_install_consumer>
        VERBATIM
    )
endif ()

# Building the external project also runs the executable, proving that the
# exported link interface and the installed runtime are usable.
add_custom_target(run_consumer
    COMMAND $<TARGET_FILE:easy_profiler_install_consumer>
    DEPENDS easy_profiler_install_consumer
    VERBATIM
)
