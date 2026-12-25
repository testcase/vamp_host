# Copyright 2018 The Min-DevKit Authors. All rights reserved.
# Use of this source code is governed by the MIT License found in the License.md file.

cmake_minimum_required(VERSION 3.10...3.31)
set(AUTHOR_DOMAIN "org.tenuous")
set(COPYRIGHT_STRING "Copyright (c) 2026 Todd Ingalls")

set(C74_MIN_API_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../min-api)

include(${C74_MIN_API_DIR}/script/min-pretarget.cmake)


#############################################################
# MAX EXTERNAL
#############################################################

set( SOURCE_FILES
	${PROJECT_NAME}.cpp
)

add_library(
	${PROJECT_NAME}
	MODULE
	${SOURCE_FILES}
)

# the shared package header (MIN_DISCUSSION lives there)
include_directories(SYSTEM
	"${C74_INCLUDES}"
	"../shared"
)

# The vamp-plugin-sdk host SDK (with bqfft behind the vamp_kiss_* API)
# and the bqfft/bqvec FFT backend. See source/cmake/vamp_deps.cmake.
target_link_libraries(${PROJECT_NAME} PRIVATE vamp::hostsdk)

if (MSVC)
	target_compile_options(${PROJECT_NAME} PRIVATE /bigobj)
endif ()


include(${C74_MIN_API_DIR}/script/min-posttarget.cmake)

if (MSVC)
    # A plain (non-Jitter) object: max-posttarget links jitlib.lib into
    # every external, but jitlib.dll exports a C round() that collides
    # with the UCRT's (LNK2005: round already defined) as soon as the
    # object references round() -- and this object never calls Jitter
    # (nothing in the binary binds a _jit symbol). Drop it from the link.
    get_target_property(VAMP_LINK_LIBS ${PROJECT_NAME} LINK_LIBRARIES)
    list(FILTER VAMP_LINK_LIBS EXCLUDE REGEX "jitlib")
    set_target_properties(${PROJECT_NAME} PROPERTIES LINK_LIBRARIES "${VAMP_LINK_LIBS}")
endif ()


#############################################################
# REFERENCE PAGE GENERATOR
#
# Regenerates docs/vamp.host~.maxref.xml at build time, outside of Max:
# stock doc_generate against the min-api mock kernel, then the vamp
# enhancements (attribute defaults, enum lists, list sizes, class
# discussion) -- the same output the old "better docs" min-api patch
# used to produce, with no min-api modification. Runs as a POST_BUILD
# step of the external, so the refpage always ends up newer than the
# .mxo and doc_update inside Max leaves the enhanced page alone.
#############################################################

if (NOT TARGET mock_kernel)
    add_subdirectory(${C74_MIN_API_DIR}/test/mock ${CMAKE_BINARY_DIR}/mock)
endif ()

add_executable(${PROJECT_NAME}_docgen
    ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/docgen/vamp.host_tilde_docgen.cpp
    # headless link completion (see the file for why)
    ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/docgen/docgen_win_stubs.cpp
)
# the docgen includes the object source via #include: track it for
# rebuilds without compiling it separately (a custom target with
# SOURCES makes CMake watch the file but never build it)
add_custom_target(${PROJECT_NAME}_docgen_src
    SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/${PROJECT_NAME}.cpp
)
add_dependencies(${PROJECT_NAME}_docgen ${PROJECT_NAME}_docgen_src)
add_dependencies(${PROJECT_NAME} ${PROJECT_NAME}_docgen)

# the mock kernel is a shared library, so its dll must sit next to the
# docgen exe when the POST_BUILD step runs it: the dll location is the
# C74_MOCK_TARGET_DIR set at the top level (build/tests), so the docgen
# exe goes there too
set_target_properties(${PROJECT_NAME}_docgen PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/tests"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/tests")

target_include_directories(${PROJECT_NAME}_docgen SYSTEM PRIVATE
    "${C74_INCLUDES}"
    "${C74_MIN_API_DIR}/test"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../tools/docgen"
    "../shared"
)
# the object source includes the vamp-plugin-sdk host SDK headers
# (vamp::hostsdk carries the include path and the symbols)
target_link_libraries(${PROJECT_NAME}_docgen PRIVATE mock_kernel vamp::hostsdk)
target_compile_definitions(${PROJECT_NAME}_docgen PRIVATE MIN_TEST)
set_property(TARGET ${PROJECT_NAME}_docgen PROPERTY CXX_STANDARD 17)
set_property(TARGET ${PROJECT_NAME}_docgen PROPERTY CXX_STANDARD_REQUIRED ON)

if (APPLE)
    # MSP buffer symbols referenced by the compiled-in code are never
    # called under the mock kernel: resolve them weakly against the
    # SDK's framework like the min object unit tests do
    set_target_properties(${PROJECT_NAME}_docgen PROPERTIES
        LINK_FLAGS "-Wl,-F'${MAX_SDK_MSP_INCLUDES}', -weak_framework MaxAudioAPI")
endif ()


#############################################################
# UNIT TEST
#############################################################

include(${C74_MIN_API_DIR}/test/min-object-unittest.cmake)

# The unit test compiles the object source, so it needs the SDK headers
# and the hostsdk symbols as well (the harness links only mock_kernel).
# (VAMP_SDK_DIR comes from source/cmake/vamp_deps.cmake.)
if (TARGET ${TEST_NAME})
    target_link_libraries(${TEST_NAME} PRIVATE vamp::hostsdk)

    # and on Windows the same headless link-completion stubs as the docgen
    # (mock-kernel-exe link completion, an empty TU on other platforms --
    # see the file)
    target_sources(${TEST_NAME} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../../tools/docgen/docgen_win_stubs.cpp
    )

    if (APPLE)
        # the object reads buffer~; those MSP symbols are never called
        # under the mock kernel, so resolve them weakly like the docgens
        # in mlmat do
        set_target_properties(${TEST_NAME} PROPERTIES
            LINK_FLAGS "-Wl,-F'${MAX_SDK_MSP_INCLUDES}', -weak_framework MaxAudioAPI")
    endif ()

    # the harness points the test binary at the source tree's tests/
    # directory; keep it in the build tree instead
    set_target_properties(${TEST_NAME} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/tests"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/tests")
endif ()

# run the reference page generator LAST in the post-build sequence: the
# codesign step (registered by min-posttarget above) rewrites the
# external, so the page must be written after it to stay newer

add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
    COMMAND $<TARGET_FILE:${PROJECT_NAME}_docgen> "${CMAKE_SOURCE_DIR}/docs/vamp.host~.maxref.xml"
    COMMENT "generating enhanced reference page for vamp.host~"
)
