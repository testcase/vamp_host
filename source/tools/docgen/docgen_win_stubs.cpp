// Copyright 2026 Todd Ingalls. All rights reserved.
// Use of this source code is governed by the MIT License found in the License.md file.

/// @file
/// Windows-only linker stubs for the headless mock-kernel executables:
/// the reference page generator and the min object unit test.
///
/// Those build the min object headlessly against the min-api mock
/// kernel: the compiled-in object/wrap code references Max kernel
/// and MSP symbols that are never actually called while generating a
/// reference page or running the unit test. On macOS the executables
/// link with lazy binding (the uncalled symbols stay undefined) and
/// the MSP buffer symbols resolve weakly against the SDK's
/// MaxAudioAPI framework. On Windows they would have to come from the
/// SDK import libraries (MaxAPI.lib, MaxAudio.lib), but import
/// libraries create hard DLL dependencies at process start, and the
/// headless executables run on machines without Max installed. Instead
/// the mock kernel provides what it implements, and everything it does
/// not is stubbed here.
///
/// The list is the nm-derived difference between the mac headless
/// executable's undefined symbols and the mock kernel's exports (the
/// same method mlmat's docgen_win_stubs.cpp uses): anything the MSVC
/// link reports missing goes here. This TU is empty on other
/// platforms.

#ifdef _WIN32

extern "C" {

// --- MSP buffer API (normally MaxAudio.lib) ---
extern "C" long buffer_getchannelcount() { return 0; }
extern "C" long buffer_getframecount() { return 0; }
extern "C" void* buffer_ref_new() { return nullptr; }
extern "C" long buffer_ref_notify() { return 0; }
extern "C" void buffer_ref_set() { }
extern "C" void buffer_view() { }

// --- Max dictionary API (normally MaxAPI.lib) ---
// (dictionary_appendatom is min dict::operator[]'s create-on-miss call;
// dictionary_freekeys takes the count by value, but the stubs never run
// anyway)
extern "C" void dictionary_appendatom() { }
extern "C" void dictionary_freekeys() { }
extern "C" void dictionary_getkeys_ordered() { }

// raw-dictionary emission (vamp.host~.cpp's dict_* helpers) -- the mock
// kernel has no float/symbol-typed or nested read/write entry points
extern "C" void dictionary_appendfloat() { }
extern "C" void dictionary_appendsym() { }
extern "C" void dictionary_getfloat() { }
extern "C" void dictionary_getdictionary() { }

} // extern "C"

#endif // _WIN32
