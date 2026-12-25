// FFTimpl_bqfft.cpp
//
// Drop-in replacement for the Vamp SDK's KissFFT-based FFTimpl.cpp
// (source/vamp-plugin-sdk/src/vamp-sdk/FFTimpl.cpp), backed by bqfft
// + bqvec (BreakfastQuay) instead of KissFFT.
//
// The Vamp SDK compiles its FFT implementation by including FFTimpl.cpp
// directly into each translation unit that needs it: src/vamp-sdk/FFT.cpp
// and src/vamp-hostsdk/PluginInputDomainAdapter.cpp. Both consume only the
// small vamp_kiss_* API surface declared below, inside namespace Kiss.
// This file provides exactly that surface, so those SDK sources compile
// and run unchanged against bqfft:
//
//   * forward transforms are unscaled
//   * inverse transforms are unscaled (n x the true inverse; the SDK
//     applies its own 1/n), matching KissFFT's convention
//   * the real transforms read n time-domain samples and produce n/2+1
//     complex bins (forward), and vice versa (inverse)
//   * the real transforms require an even n (as KissFFT does); the
//     complex transform accepts any n
//   * like KissFFT, every block size is supported: bqfft uses vDSP on
//     macOS and its built-in double-precision FFT elsewhere, and falls
//     back to a slow DFT for sizes its fast paths can't handle (e.g.
//     non-power-of-two) rather than failing
//
// The complex transform is built from real transforms: for x = a + ib,
// X = FFT(a) + i.FFT(b), with the upper half of X reconstructed by
// conjugate symmetry of FFT(a) and FFT(b). The inverse splits the
// spectrum into conjugate-symmetric halves: A = (X[k] + conj(X[n-k]))/2
// is the spectrum whose real transform is Re IDFT(X), and
// B = (X[k] - conj(X[n-k]))/(2i) gives Im IDFT(X). bqfft's inverse
// performs the conjugate-symmetric extension itself, so only the
// n/2+1 lower bins of A and B are needed.
//
// SINGLE_PRECISION_FFT selects float, as with the KissFFT original
// (bqfft provides float overloads of all of its methods).
//
// Licensed under the MIT License found in the repo's License.md file, as
// are the other sources in this package. bqfft and bqvec are permissively
// licensed (see source/bqfft/COPYING and source/bqvec/COPYING).

// --- SDK namespace context ---------------------------------------------
// The SDK sources include this file inside their plugspace namespace:
// src/vamp-hostsdk/PluginInputDomainAdapter.cpp does
// _VAMP_SDK_HOSTSPACE_BEGIN(...) immediately before the include (and
// src/vamp-sdk/FFT.cpp does the equivalent for the plugin namespace).
// The standard C++ headers used below (bqfft/FFT.h pulls in <string>
// and <set>) must not be included inside that namespace -- they would
// define the standard library inside it -- so the enclosing namespace
// is closed for the includes and reopened afterwards. Everything this
// file declares then lives in the GLOBAL Kiss, which the SDK sources
// see through normal qualified lookup, and which is also where this
// file sits when it is included outside the SDK (the regression test).

#if defined(_VAMP_IN_HOSTSDK) && !defined(_VAMP_NO_HOST_NAMESPACE)
#  define VAMP_FFTIMPL_ENCLOSING_NS _VampHost
#elif defined(_VAMP_IN_PLUGINSDK) && defined(_VAMP_PLUGIN_IN_HOST_NAMESPACE)
#  define VAMP_FFTIMPL_ENCLOSING_NS _VampHost
#elif defined(_VAMP_IN_PLUGINSDK) && !defined(_VAMP_NO_PLUGIN_NAMESPACE)
#  define VAMP_FFTIMPL_ENCLOSING_NS _VampPlugin
#endif

#ifdef VAMP_FFTIMPL_ENCLOSING_NS
} // close the SDK's namespace for the includes below
#endif

#include <bqfft/FFT.h>

#include <cstddef>
#include <new>
#include <vector>

namespace Kiss {

#ifdef SINGLE_PRECISION_FFT
typedef float vamp_kiss_fft_scalar;
#else
typedef double vamp_kiss_fft_scalar;
#endif

typedef struct {
    vamp_kiss_fft_scalar r;
    vamp_kiss_fft_scalar i;
} vamp_kiss_fft_cpx;

// State for the complex<->complex transform.
struct vamp_kiss_fft_state {
    int nfft;
    int inverse_fft;
    breakfastquay::FFT fft;
    std::vector<vamp_kiss_fft_scalar> in_re;  // n: deinterleaved Re/Im input
    std::vector<vamp_kiss_fft_scalar> in_im;
    std::vector<vamp_kiss_fft_scalar> sp_re;  // n/2+1: half spectrum A
    std::vector<vamp_kiss_fft_scalar> sp_im;
    std::vector<vamp_kiss_fft_scalar> sp2_re;  // n/2+1: half spectrum B
    std::vector<vamp_kiss_fft_scalar> sp2_im;
    std::vector<vamp_kiss_fft_scalar> full;    // n: time-domain scratch

    vamp_kiss_fft_state(int n, int inverse) :
        nfft(n), inverse_fft(inverse), fft(n) {
        in_re.resize(n);
        in_im.resize(n);
        sp_re.resize(n / 2 + 1);
        sp_im.resize(n / 2 + 1);
        sp2_re.resize(n / 2 + 1);
        sp2_im.resize(n / 2 + 1);
        full.resize(n);
    }
};

typedef vamp_kiss_fft_state* vamp_kiss_fft_cfg;

// State for the real<->complex transform.
struct vamp_kiss_fftr_state {
    int nfft;
    int inverse_fft;
    breakfastquay::FFT fft;
    std::vector<vamp_kiss_fft_scalar> sp_re;  // n/2+1: half-spectrum scratch
    std::vector<vamp_kiss_fft_scalar> sp_im;

    vamp_kiss_fftr_state(int n, int inverse) :
        nfft(n), inverse_fft(inverse), fft(n) {
        sp_re.resize(n / 2 + 1);
        sp_im.resize(n / 2 + 1);
    }
};

typedef vamp_kiss_fftr_state* vamp_kiss_fftr_cfg;

// The mem/lenmem arguments exist in the KissFFT API for caller-managed
// allocation; every caller in the Vamp SDK passes 0, 0, so they are
// accepted and ignored here.

vamp_kiss_fft_cfg
vamp_kiss_fft_alloc(int nfft, int inverse_fft, void* /* mem */, size_t* /* lenmem */)
{
    if (nfft < 1) {
        return 0;
    }
    try {
        return new vamp_kiss_fft_state(nfft, inverse_fft);
    } catch (...) {
        return 0;
    }
}

void
vamp_kiss_fft_free(void* cfg)
{
    delete static_cast<vamp_kiss_fft_state*>(cfg);
}

vamp_kiss_fftr_cfg
vamp_kiss_fftr_alloc(int nfft, int inverse_fft, void* /* mem */, size_t* /* lenmem */)
{
    // KissFFT's real transform requires an even size
    if (nfft < 2 || (nfft % 2)) {
        return 0;
    }
    try {
        return new vamp_kiss_fftr_state(nfft, inverse_fft);
    } catch (...) {
        return 0;
    }
}

void
vamp_kiss_fftr_free(void* cfg)
{
    delete static_cast<vamp_kiss_fftr_state*>(cfg);
}

// Complex<->complex transform, unscaled in both directions (the inverse
// returns n x the true inverse, as KissFFT does).

void
vamp_kiss_fft(vamp_kiss_fft_cfg cfg, const vamp_kiss_fft_cpx* fin, vamp_kiss_fft_cpx* fout)
{
    const int n = cfg->nfft;

    if (!cfg->inverse_fft) {

        for (int i = 0; i < n; ++i) {
            cfg->in_re[i] = fin[i].r;
            cfg->in_im[i] = fin[i].i;
        }

        cfg->fft.forward(&cfg->in_re[0], &cfg->sp_re[0], &cfg->sp_im[0]); // A
        cfg->fft.forward(&cfg->in_im[0], &cfg->sp2_re[0], &cfg->sp2_im[0]); // B

        // lower half: X[k] = A[k] + i.B[k]
        for (int k = 0; k <= n / 2; ++k) {
            fout[k].r = cfg->sp_re[k] - cfg->sp2_im[k];
            fout[k].i = cfg->sp_im[k] + cfg->sp2_re[k];
        }

        // upper half: X[k] = conj(A[n-k]) + i.conj(B[n-k]) (a, b real)
        for (int k = n / 2 + 1; k < n; ++k) {
            const int kk = n - k;
            fout[k].r = cfg->sp_re[kk] + cfg->sp2_im[kk];
            fout[k].i = cfg->sp2_re[kk] - cfg->sp_im[kk];
        }

    } else {

        // A[k] = (X[k] + conj(X[n-k]))/2 and
        // B[k] = (X[k] - conj(X[n-k]))/(2i), k = 0..n/2 (n-k modulo n);
        // both are conjugate-symmetric, so bqfft's inverse can extend
        // them to the full spectrum itself
        for (int k = 0; k <= n / 2; ++k) {
            const int k1 = (n - k) % n;
            cfg->sp_re[k] = (fin[k].r + fin[k1].r) / 2;
            cfg->sp_im[k] = (fin[k].i - fin[k1].i) / 2;
            // B = (X[k] - conj(X[k1]))/(2i): with the numerator
            // (r_k - r_{k1}) + i(i_k + i_{k1}), division by 2i negates
            // and swaps, so B_im carries the opposite sign of r_k
            cfg->sp2_re[k] = (fin[k].i + fin[k1].i) / 2;
            cfg->sp2_im[k] = (fin[k1].r - fin[k].r) / 2;
        }

        // IDFT(A) = Re IDFT(X), IDFT(B) = Im IDFT(X) -- both real
        cfg->fft.inverse(&cfg->sp_re[0], &cfg->sp_im[0], &cfg->full[0]);
        for (int i = 0; i < n; ++i) {
            fout[i].r = cfg->full[i];
        }
        cfg->fft.inverse(&cfg->sp2_re[0], &cfg->sp2_im[0], &cfg->full[0]);
        for (int i = 0; i < n; ++i) {
            fout[i].i = cfg->full[i];
        }
    }
}

// Real<->complex transforms, unscaled in both directions (fftri returns
// n x the true inverse, as KissFFT does; the SDK applies its own 1/n).
// The direction is a property of the call, not of the configuration:
// a cfg built for one direction also answers the other correctly
// (KissFFT, whose cfg is direction-specific, would not).

void
vamp_kiss_fftr(vamp_kiss_fftr_cfg cfg, const vamp_kiss_fft_scalar* timedata, vamp_kiss_fft_cpx* freqdata)
{
    const int hs = cfg->nfft / 2 + 1;
    cfg->fft.forward(timedata, &cfg->sp_re[0], &cfg->sp_im[0]);
    for (int i = 0; i < hs; ++i) {
        freqdata[i].r = cfg->sp_re[i];
        freqdata[i].i = cfg->sp_im[i];
    }
}

void
vamp_kiss_fftri(vamp_kiss_fftr_cfg cfg, const vamp_kiss_fft_cpx* freqdata, vamp_kiss_fft_scalar* timedata)
{
    const int hs = cfg->nfft / 2 + 1;
    for (int i = 0; i < hs; ++i) {
        cfg->sp_re[i] = freqdata[i].r;
        cfg->sp_im[i] = freqdata[i].i;
    }
    cfg->fft.inverse(&cfg->sp_re[0], &cfg->sp_im[0], timedata);
}

} // namespace Kiss

#ifdef VAMP_FFTIMPL_ENCLOSING_NS
// Reopen the SDK's namespace and LEAVE IT OPEN: the enclosing SDK file
// is still inside its plugspace and closes it itself with
// _VAMP_SDK_HOSTSPACE_END / _VAMP_SDK_PLUGSPACE_END.
namespace VAMP_FFTIMPL_ENCLOSING_NS {
#undef VAMP_FFTIMPL_ENCLOSING_NS
#endif
