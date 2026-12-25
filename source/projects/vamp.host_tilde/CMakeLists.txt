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

# The vamp-plugin-sdk host SDK (with bqfft behind the vamp_kiss_* API)
# and the bqfft/bqvec FFT backend. See source/cmake/vamp_deps.cmake.
target_link_libraries(${PROJECT_NAME} PRIVATE vamp::hostsdk)

if (MSVC)
	target_compile_options(${PROJECT_NAME} PRIVATE /bigobj)
endif ()


include(${C74_MIN_API_DIR}/script/min-posttarget.cmake)


#############################################################
# UNIT TEST
#############################################################

include(${C74_MIN_API_DIR}/test/min-object-unittest.cmake)

# The unit test compiles the object source, so it needs the SDK headers
# and the hostsdk symbols as well (the harness links only mock_kernel).
# (VAMP_SDK_DIR comes from source/cmake/vamp_deps.cmake.)
if (TARGET ${TEST_NAME})
    target_link_libraries(${TEST_NAME} PRIVATE vamp::hostsdk)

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
