cmake_minimum_required(VERSION 3.19)
project(Min-DevKit)

enable_testing()

string(REGEX REPLACE "(.*)/" "" THIS_PACKAGE_NAME "${CMAKE_CURRENT_SOURCE_DIR}")

if (APPLE)
    if (${CMAKE_GENERATOR} MATCHES "Xcode")
            if (${XCODE_VERSION} VERSION_LESS 10)
                message(STATUS "Xcode 10 or higher is required. Please install from the Mac App Store.")
                return ()
            elseif(${XCODE_VERSION} VERSION_GREATER_EQUAL 12)
                set(C74_BUILD_FAT YES)
            endif ()
    endif ()

    if (NOT CMAKE_OSX_ARCHITECTURES)
        if(C74_BUILD_FAT)
            set(CMAKE_OSX_ARCHITECTURES "x86_64;arm64" CACHE STRING "macOS architecture" FORCE)
        else()
            set(CMAKE_OSX_ARCHITECTURES ${CMAKE_SYSTEM_PROCESSOR} CACHE STRING "macOS architecture" FORCE)
        endif()
        message("CMAKE_OSX_ARCHITECTURES set to ${CMAKE_OSX_ARCHITECTURES}")
    endif()
endif()


# Misc setup and subroutines

# max-package.cmake reads the version from package-info.json.in when it
# exists (it does here), so no other version handling is needed.
include(${CMAKE_CURRENT_SOURCE_DIR}/source/min-api/script/min-package.cmake)

# Centralized third-party dependency targets (vamp::hostsdk, vamp::fft).
# The latter wraps bqfft+bqvec, and the former is the vamp-plugin-sdk host
# SDK with the KissFFT implementation replaced by it.
include(${CMAKE_CURRENT_SOURCE_DIR}/source/cmake/vamp_deps.cmake)

# Regression tests (tests/fft), and the mock kernel for the min object
# unit test harness. Both are small compared to the external itself, so
# built by default; disable with -DVAMP_BUILD_TESTS=OFF.
option(VAMP_BUILD_TESTS "Build the regression tests" ON)
if (VAMP_BUILD_TESTS)
    # Add the mock kernel ourselves with a build-tree target directory, so
    # the min object unit test harness (which runs in the projects below)
    # does not put its dll into the source tree's tests/ directory. Every
    # test executable (the object unit test and tests/fft) is placed in
    # the same directory, where the loader finds the dll.
    if (NOT TARGET mock_kernel)
        set(C74_MOCK_TARGET_DIR "${CMAKE_BINARY_DIR}/tests")
        add_subdirectory(${CMAKE_SOURCE_DIR}/source/min-api/test/mock ${CMAKE_BINARY_DIR}/mock)
    endif ()
endif ()

# Add the Lib, if it exists
if (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/source/min-lib/CMakeLists.txt")
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/source/min-lib)
endif ()


# Generate a project for every folder in the "source/projects" folder
SUBDIRLIST(PROJECT_DIRS ${CMAKE_CURRENT_SOURCE_DIR}/source/projects)
foreach (project_dir ${PROJECT_DIRS})
    if (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/source/projects/${project_dir}/CMakeLists.txt")
        message("Generating: ${project_dir}")
        add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/source/projects/${project_dir})
    endif ()
endforeach ()

# Regression tests (tests/fft). The mock kernel was added above, before
# the projects, so the unit test harness picks it up.
if (VAMP_BUILD_TESTS)
    if (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/fft/CMakeLists.txt")
        add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/tests/fft)
    endif ()
endif ()

# The min-api scripts force the deployment target back to 10.11 in each
# project subdirectory; re-set it here so it also covers the top-level
# targets (vamp::fft, vamp::hostsdk) and anything built after them.
if (APPLE)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "10.15" CACHE STRING "Minimum OS X deployment version" FORCE)
endif ()

# Comment the line below if you want automatic cmake regneration enabled
set(CMAKE_SUPPRESS_REGENERATION true)
