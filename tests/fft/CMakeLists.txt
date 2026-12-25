# Regression tests for the bqfft-backed vamp_kiss_* FFT implementation
# (source/fft/FFTimpl_bqfft.cpp) that replaces KissFFT inside the
# vamp-plugin-sdk host SDK.
#
# fft_test.cpp checks every transform against a naive O(n^2) DFT -- the
# reference both KissFFT and bqfft claim to compute -- including the
# scaling conventions the SDK relies on (unscaled forward, n x inverse),
# the n/2+1 half-spectrum layout of the real transforms, odd and
# non-power-of-two sizes, and the alloc failure semantics.

# fft_test.cpp #includes the shim itself, the way the Vamp SDK consumes
# FFTimpl.cpp (a translation unit, not a library), so it is not compiled
# separately here.
add_executable(vamp_fft_test
    fft_test.cpp
)

target_link_libraries(vamp_fft_test PRIVATE vamp::fft)

# MSVC's <cmath> only defines M_PI with _USE_MATH_DEFINES.
target_compile_definitions(vamp_fft_test PRIVATE
    $<$<CXX_COMPILER_ID:MSVC>:_USE_MATH_DEFINES>)

set_property(TARGET vamp_fft_test PROPERTY CXX_STANDARD 17)
set_property(TARGET vamp_fft_test PROPERTY CXX_STANDARD_REQUIRED ON)

add_test(NAME vamp.fft COMMAND vamp_fft_test)
