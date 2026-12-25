# Copyright 2026 Todd Ingalls. All rights reserved.
# Use of this source code is governed by the MIT License found in the License.md file.

# ---------------------------------------------------------------------------
# vamp central dependency configuration
#
# Included once from the top-level CMakeLists.txt. Provides the targets
# that source/projects/vamp.host_tilde links against:
#
#   vamp::hostsdk  -- the Vamp plugin host SDK (submodule:
#                     vamp-plugins/vamp-plugin-sdk), compiled with the
#                     KissFFT implementation replaced by bqfft (see below)
#
#   vamp::fft      -- bqfft + bqvec (submodules), the FFT used behind the
#                     vamp_kiss_* API everywhere in this package.
#                     On macOS bqfft is compiled with HAVE_VDSP so it uses
#                     Accelerate's vDSP internally; elsewhere it falls back
#                     to its built-in double-precision FFT, and for sizes
#                     that path cannot handle (e.g. non-power-of-two) bqfft
#                     further falls back to a slow DFT -- so every block
#                     size a plugin can declare is supported.
#
# The KissFFT replacement: the SDK compiles its FFT by including
# src/vamp-sdk/FFTimpl.cpp directly into FFT.cpp and
# PluginInputDomainAdapter.cpp, and the relative include path in the latter
# cannot be shadowed through the include path. So the hostsdk target here
# generates its own copy of PluginInputDomainAdapter.cpp at configure
# time, with the single FFTimpl include swapped for our bqfft-backed
# implementation (source/fft/FFTimpl_bqfft.cpp, which provides the exact
# vamp_kiss_* API surface those SDK sources expect). The SDK submodule
# itself stays pristine.
# ---------------------------------------------------------------------------

if (MSVC)
    # max-pretarget.cmake compiles every project target with the static
    # CRT (/MT). Targets defined here at the top level see only CMake's
    # default (/MD); match pretarget or the externals fail with LNK2038
    # (RuntimeLibrary mismatch) linking vamp::hostsdk and vamp::fft.
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif ()

# --- bqfft + bqvec (vamp::fft) ----------------------------------------------

add_library(vamp_fft STATIC
    "${CMAKE_SOURCE_DIR}/source/bqfft/src/FFT.cpp"
    "${CMAKE_SOURCE_DIR}/source/bqvec/src/Allocators.cpp"
    "${CMAKE_SOURCE_DIR}/source/bqvec/src/VectorOpsComplex.cpp"
)
add_library(vamp::fft ALIAS vamp_fft)

# bqfft/bqvec are third-party: SYSTEM so warnings from their headers are
# suppressed, both when compiling their .cpp files and in consumers that
# include bqfft headers (FFTimpl_bqfft.cpp).
target_include_directories(vamp_fft SYSTEM PUBLIC
    "${CMAKE_SOURCE_DIR}/source/bqfft"
    "${CMAKE_SOURCE_DIR}/source/bqvec"
)

# MSVC's <cmath> needs _USE_MATH_DEFINES before M_PI is visible.
target_compile_definitions(vamp_fft PRIVATE
    $<$<CXX_COMPILER_ID:MSVC>:_USE_MATH_DEFINES>
)

if(APPLE)
    # Let bqfft use vDSP from the Accelerate framework on macOS.
    target_compile_definitions(vamp_fft PRIVATE HAVE_VDSP=1)
    find_library(VAMP_ACCELERATE_LIB Accelerate REQUIRED)
    target_link_libraries(vamp_fft PRIVATE ${VAMP_ACCELERATE_LIB})
else()
    # bqfft needs an explicit backend on non-Apple platforms: use its
    # self-contained built-in double-precision FFT (no external
    # dependency). Without one, FFT.cpp #errors at compile time.
    target_compile_definitions(vamp_fft PRIVATE USE_BUILTIN_FFT=1)
endif()

set_property(TARGET vamp_fft PROPERTY CXX_STANDARD 17)
set_property(TARGET vamp_fft PROPERTY CXX_STANDARD_REQUIRED ON)

# --- vamp-plugin-sdk host SDK with the bqfft FFT -----------------------------

set(VAMP_SDK_DIR "${CMAKE_SOURCE_DIR}/source/vamp-plugin-sdk")

if(NOT EXISTS "${VAMP_SDK_DIR}/src/vamp-hostsdk/PluginInputDomainAdapter.cpp")
    message(FATAL_ERROR
        "The vamp-plugin-sdk submodule is not checked out. Run:\n"
        "    git submodule update --init --recursive\n"
        "then re-run cmake.")
endif()

# Generate our copy of PluginInputDomainAdapter.cpp with the FFTimpl
# include (the only line that needs changing) pointed at our bqfft-backed
# implementation. Everything else is byte-identical to the SDK's file, so
# the generated copy tracks upstream SDK updates automatically.
# The second rewrite replaces the SDK's one round() call with arithmetic:
# on Windows jitlib.lib (linked into every external by max-posttarget)
# exports a C round() that collides with the UCRT's (LNK2005: round
# already defined) as soon as anything in the link references it, so the
# whole linked package must be free of CRT round references. The rate is
# always positive, so the +0.5 truncation rounds identically.
file(READ "${VAMP_SDK_DIR}/src/vamp-hostsdk/PluginInputDomainAdapter.cpp" VAMP_IDA_CONTENT)
string(REPLACE
    "\"../vamp-sdk/FFTimpl.cpp\""
    "\"${CMAKE_SOURCE_DIR}/source/fft/FFTimpl_bqfft.cpp\""
    VAMP_IDA_CONTENT_GEN
    "${VAMP_IDA_CONTENT}")
if(VAMP_IDA_CONTENT_GEN STREQUAL "${VAMP_IDA_CONTENT}")
    message(FATAL_ERROR
        "vamp_deps.cmake could not find the FFTimpl.cpp include in the SDK's "
        "PluginInputDomainAdapter.cpp -- the upstream file changed. Update "
        "the string(REPLACE) in source/cmake/vamp_deps.cmake to match it.")
endif()
string(FIND "${VAMP_IDA_CONTENT_GEN}" "roundedRate = (unsigned int)round(m_inputSampleRate);" VAMP_IDA_ROUND_POS)
if(VAMP_IDA_ROUND_POS EQUAL -1)
    message(FATAL_ERROR
        "vamp_deps.cmake could not find the round(m_inputSampleRate) call in "
        "the SDK's PluginInputDomainAdapter.cpp -- the upstream file "
        "changed. Update the second string(REPLACE) in source/cmake/"
        "vamp_deps.cmake to match it.")
endif()
string(REPLACE
    "roundedRate = (unsigned int)round(m_inputSampleRate);"
    "roundedRate = (unsigned int)(m_inputSampleRate + 0.5);"
    VAMP_IDA_CONTENT_GEN
    "${VAMP_IDA_CONTENT_GEN}")
set(VAMP_IDA_GENERATED "${CMAKE_BINARY_DIR}/generated/PluginInputDomainAdapter.cpp")
file(WRITE "${VAMP_IDA_GENERATED}" "${VAMP_IDA_CONTENT_GEN}")

# The adapter also includes "Window.h" relative to its own location, so
# the generated copy needs that header beside it.
configure_file("${VAMP_SDK_DIR}/src/vamp-hostsdk/Window.h"
    "${CMAKE_BINARY_DIR}/generated/Window.h" COPYONLY)

add_library(vamp_hostsdk STATIC
    "${VAMP_SDK_DIR}/src/vamp-hostsdk/Files.cpp"
    "${VAMP_SDK_DIR}/src/vamp-hostsdk/PluginBufferingAdapter.cpp"
    "${VAMP_SDK_DIR}/src/vamp-hostsdk/PluginChannelAdapter.cpp"
    "${VAMP_SDK_DIR}/src/vamp-hostsdk/PluginHostAdapter.cpp"
    "${VAMP_IDA_GENERATED}"
    "${VAMP_SDK_DIR}/src/vamp-hostsdk/PluginLoader.cpp"
    "${VAMP_SDK_DIR}/src/vamp-hostsdk/PluginSummarisingAdapter.cpp"
    "${VAMP_SDK_DIR}/src/vamp-hostsdk/PluginWrapper.cpp"
    "${VAMP_SDK_DIR}/src/vamp-hostsdk/RealTime.cpp"
    "${VAMP_SDK_DIR}/src/vamp-hostsdk/host-c.cpp"
    "${VAMP_SDK_DIR}/src/vamp-hostsdk/acsymbols.c"
)
add_library(vamp::hostsdk ALIAS vamp_hostsdk)

# The SDK headers are included as <vamp-hostsdk/...> / <vamp-sdk/...> /
# <vamp/...> from the package root.
target_include_directories(vamp_hostsdk SYSTEM PUBLIC
    "${VAMP_SDK_DIR}"
)

# PluginLoader dlopen()s plugin libraries; M_PI on MSVC (as upstream).
target_link_libraries(vamp_hostsdk
    PUBLIC ${CMAKE_DL_LIBS}
    PRIVATE vamp_fft
)
if(MSVC)
    target_compile_definitions(vamp_hostsdk PUBLIC _USE_MATH_DEFINES)
endif()

set_property(TARGET vamp_hostsdk PROPERTY CXX_STANDARD 17)
set_property(TARGET vamp_hostsdk PROPERTY CXX_STANDARD_REQUIRED ON)
