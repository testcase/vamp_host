# vamp_host
This package was created using the Min-DevKit for Max, an API and supporting tools for writing externals in modern C++.
It also utilizes the [vamp-plugin-sdk](https://github.com/vamp-plugins/vamp-plugin-sdk). You can read more about vamp plugins [here.](https://www.vamp-plugins.org)
The host SDK's KissFFT is replaced at build time by [bqfft](https://github.com/breakfastquay/bqfft) + [bqvec](https://github.com/breakfastquay/bqvec) (vDSP on macOS, its built-in double-precision FFT elsewhere) -- see `source/cmake/vamp_deps.cmake` and `source/fft/FFTimpl_bqfft.cpp`.



## Prerequisites

You will need a compiler:

* On the Mac this means **Xcode 10 or later** (you can get from the App Store for free). 
* On Windows this means **Visual Studio 2022** (you can download a free version from Microsoft). The installer for Visual Studio offers an option to install Git, which you should choose to do.


You will also need to install a recent version of [CMake](https://cmake.org/download/) (version 3.21 or higher).

## Building

0. Clone this repo **into Max's Packages folder**. 
   Make sure you clone recursively so that all sub-modules are properly initiated : `git clone https://github.com/testcase/vamp_host.git --recursive`
1. In the Terminal or Console app of your choice, change directories (cd) into the vamp_host folder you cloned/installed in step 0.
2. Configure and build with the CMake presets (the `build/` folder is created in place):

### Mac 

```
cmake --preset macos
cmake --build build --config Release
```

This builds universal (x86_64 + arm64) externals. The externals are ad-hoc codesigned by the build itself, so no manual signing is needed.

If you add or change CMake files, re-run `cmake --preset macos` before building: the Xcode generator does not re-run CMake during a build.

### Windows

```
cmake --preset windows
cmake --build build --config Release
```

### Tests

```
ctest --test-dir build -C Release
```

runs the regression suite (the bqfft/vamp_kiss_* FFT parity tests and the object unit test).

## Reference pages

`docs/` is not tracked: the reference pages are build artifacts, regenerated on every build by the tools in `source/tools/docgen/` (stock `doc_generate` against the min-api mock kernel, plus an enhancement pass that adds attribute defaults, enum lists, list sizes and the class `<discussion>` -- see `source/tools/docgen/vamp_docgen.hpp` and the `MIN_DISCUSSION` macro in `source/projects/shared/vamp.hpp`). The generator runs as a POST_BUILD step of the external, so the page always ends up newer than the .mxo and `doc_update` inside Max leaves the enhanced page alone.

## Releases

Pushing a tag of the form `v1.0.0` triggers the GitHub Actions workflows in `.github/workflows/` on both macOS and Windows: they build, run the tests, stamp the tag's version into package-info.json, and attach the zipped package (with the freshly generated docs/) to a GitHub release with the same name. Manual workflow runs only build and upload an artifact. Branch pushes do not trigger CI.

## Contributors / Acknowledgements

Todd Ingalls testcase@asu.edu

## Support

For support, please contact the developer of this package. 
