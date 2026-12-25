// fft_test.cpp
//
// Regression tests for source/fft/FFTimpl_bqfft.cpp -- the bqfft-backed
// implementation of the vamp_kiss_* API that the vamp-plugin-sdk host SDK
// compiles in place of KissFFT (see source/cmake/vamp_deps.cmake for how
// it is substituted, and the header comment of FFTimpl_bqfft.cpp for the
// conventions it promises).
//
// Every transform is checked against a naive O(n^2) DFT, computed here in
// plain double precision: that is the reference both KissFFT and bqfft
// are documented to compute, so parity with it is the same guarantee as
// parity with the KISS code being replaced. The naive reference is also
// the arbiter for the exotic sizes (odd, non-power-of-two) where the two
// libraries' internal paths differ the most.

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

// the shim is consumed exactly the way the Vamp SDK consumes
// FFTimpl.cpp: included directly into the translation unit
#include "../../source/fft/FFTimpl_bqfft.cpp"

using Kiss::vamp_kiss_fft_cpx;
using Kiss::vamp_kiss_fft_scalar;

static int g_failures = 0;

#define CHECK(cond, ...)                                                  \
    do {                                                                  \
        if (cond) {                                                       \
            std::printf("ok   - %s\n", #cond);                            \
        } else {                                                          \
            ++g_failures;                                                 \
            std::printf("FAIL - %s (%s:%d): ", #cond, __FILE__, __LINE__); \
            std::printf(__VA_ARGS__);                                     \
            std::printf("\n");                                            \
        }                                                                 \
    } while (0)

// deterministic pseudo-random data
static double
rnd(unsigned long& state)
{
    state = state * 6364136223846793005UL + 1442695040888963407UL;
    return (double((state >> 33) & 0x7fffffff) / double(0x7fffffff)) * 2.0 - 1.0;
}

// naive DFT: X[k] = sum_j x[j].e^{-2*pi*i*j*k/n}
static void
naive_forward(const std::vector<double>& re, const std::vector<double>& im,
              std::vector<double>& out_re, std::vector<double>& out_im)
{
    const int n = int(re.size());
    out_re.assign(n, 0.0);
    out_im.assign(n, 0.0);
    for (int k = 0; k < n; ++k) {
        for (int j = 0; j < n; ++j) {
            const double arg = -2.0 * M_PI * double(j) * double(k) / double(n);
            const double c = std::cos(arg);
            const double s = std::sin(arg);
            out_re[k] += re[j] * c - im[j] * s;
            out_im[k] += re[j] * s + im[j] * c;
        }
    }
}

// naive inverse DFT, UNSCALED (i.e. n x the true inverse -- the
// convention of both KissFFT and bqfft): x[j] = sum_k X[k].e^{+...}
static void
naive_inverse(const std::vector<double>& re, const std::vector<double>& im,
              std::vector<double>& out_re, std::vector<double>& out_im)
{
    const int n = int(re.size());
    out_re.assign(n, 0.0);
    out_im.assign(n, 0.0);
    for (int j = 0; j < n; ++j) {
        for (int k = 0; k < n; ++k) {
            const double arg = 2.0 * M_PI * double(j) * double(k) / double(n);
            const double c = std::cos(arg);
            const double s = std::sin(arg);
            out_re[j] += re[k] * c - im[k] * s;
            out_im[j] += re[k] * s + im[k] * c;
        }
    }
}

// combined absolute/relative tolerance
static bool
close(double a, double b, double tol)
{
    return std::fabs(a - b) <= tol * (1.0 + std::fabs(b));
}

// ---------------------------------------------------------------- real ---

static void
test_real(int n)
{
    unsigned long seed = 0x1234 + unsigned(n);
    std::vector<double> t(n);
    for (int i = 0; i < n; ++i) {
        t[i] = rnd(seed);
    }

    Kiss::vamp_kiss_fftr_cfg cfg =
        Kiss::vamp_kiss_fftr_alloc(n, false, 0, 0);
    CHECK(cfg != 0, "fftr_alloc(%d) failed", n);

    const int hs = n / 2 + 1;
    std::vector<vamp_kiss_fft_cpx> f(hs);
    Kiss::vamp_kiss_fftr(cfg, &t[0], &f[0]);

    // forward == naive DFT of the real signal, unscaled
    std::vector<double> nre, nim, dummy;
    naive_forward(t, std::vector<double>(n, 0.0), nre, nim);
    bool ok = true;
    for (int k = 0; k < hs; ++k) {
        ok = ok && close(f[k].r, nre[k], 1e-7) && close(f[k].i, nim[k], 1e-7);
    }
    CHECK(ok, "fftr(%d) disagrees with the naive DFT", n);

    // inverse: unscaled, so fftri(fftr(x)) == n * x, and the spectrum is
    // read back only through its lower n/2+1 bins
    std::vector<double> back(n);
    Kiss::vamp_kiss_fftri(cfg, &f[0], &back[0]);
    ok = true;
    for (int i = 0; i < n; ++i) {
        ok = ok && close(back[i], n * t[i], 1e-7);
    }
    CHECK(ok, "fftri(fftr(x)) != n*x for n=%d", n);

    // inverse == n x the naive inverse of the (hermitian-extended) spectrum
    std::vector<double> ere(n), eim(n);
    for (int k = 0; k < n; ++k) {
        const int kk = (k <= n / 2) ? k : n - k;
        ere[k] = f[kk].r;
        eim[k] = (k <= n / 2) ? f[kk].i : -f[kk].i;
    }
    std::vector<double> ire, iim;
    naive_inverse(ere, eim, ire, iim);
    ok = true;
    for (int i = 0; i < n; ++i) {
        ok = ok && close(back[i], ire[i], 1e-7);
    }
    CHECK(ok, "fftri(%d) disagrees with the naive inverse DFT", n);

    Kiss::vamp_kiss_fftr_free(cfg);
}

// ------------------------------------------------------------ complex ---

static void
test_complex(int n)
{
    unsigned long seed = 0x5678 + unsigned(n) * 7;
    std::vector<double> ar(n), ai(n);
    for (int i = 0; i < n; ++i) {
        ar[i] = rnd(seed);
        ai[i] = rnd(seed);
    }
    std::vector<vamp_kiss_fft_cpx> in(n), out(n);
    for (int i = 0; i < n; ++i) {
        in[i].r = ar[i];
        in[i].i = ai[i];
    }

    std::vector<double> nre, nim;
    naive_forward(ar, ai, nre, nim);

    // forward
    Kiss::vamp_kiss_fft_cfg fcfg = Kiss::vamp_kiss_fft_alloc(n, false, 0, 0);
    CHECK(fcfg != 0, "fft_alloc(%d) failed", n);
    Kiss::vamp_kiss_fft(fcfg, &in[0], &out[0]);
    bool ok = true;
    for (int k = 0; k < n; ++k) {
        ok = ok && close(out[k].r, nre[k], 1e-7) && close(out[k].i, nim[k], 1e-7);
    }
    CHECK(ok, "fft(%d, forward) disagrees with the naive DFT", n);

    // inverse: unscaled, n x the true inverse; a round trip must give
    // exactly n * the original
    Kiss::vamp_kiss_fft_cfg icfg = Kiss::vamp_kiss_fft_alloc(n, true, 0, 0);
    std::vector<vamp_kiss_fft_cpx> rt(n);
    Kiss::vamp_kiss_fft(icfg, &out[0], &rt[0]);
    std::vector<double> ire, iim;
    naive_inverse(nre, nim, ire, iim);
    ok = true;
    for (int i = 0; i < n; ++i) {
        ok = ok && close(rt[i].r, ire[i], 1e-7) && close(rt[i].i, iim[i], 1e-7);
        ok = ok && close(rt[i].r, n * in[i].r, 1e-7) && close(rt[i].i, n * in[i].i, 1e-7);
    }
    CHECK(ok, "fft(%d, inverse) is not the unscaled inverse", n);

    Kiss::vamp_kiss_fft_free(fcfg);
    Kiss::vamp_kiss_fft_free(icfg);
}

// --------------------------------------------------------------- alloc ---

static void
test_alloc_semantics()
{
    // KissFFT's real transform requires an even size, so allocation must
    // fail there; the adapter rejects odd blocksizes itself but relies
    // on alloc failing for anything else it cannot honour
    CHECK(Kiss::vamp_kiss_fftr_alloc(5, false, 0, 0) == 0,
          "fftr_alloc(5) should fail (odd)");
    CHECK(Kiss::vamp_kiss_fftr_alloc(0, false, 0, 0) == 0,
          "fftr_alloc(0) should fail");
    CHECK(Kiss::vamp_kiss_fft_alloc(0, false, 0, 0) == 0,
          "fft_alloc(0) should fail");

    // every even size and every complex size must succeed, including
    // non-power-of-two (slow-DFT fallback territory)
    CHECK(Kiss::vamp_kiss_fftr_alloc(2, false, 0, 0) != 0, "fftr_alloc(2) failed");
    CHECK(Kiss::vamp_kiss_fftr_alloc(30, false, 0, 0) != 0, "fftr_alloc(30) failed");
    CHECK(Kiss::vamp_kiss_fft_alloc(7, false, 0, 0) != 0, "fft_alloc(7) failed");
    CHECK(Kiss::vamp_kiss_fft_alloc(1, false, 0, 0) != 0, "fft_alloc(1) failed");
}

int
main()
{
    // real transforms: power-of-two and the non-power-of-two even sizes
    // that hit bqfft's slow path
    for (int n : {2, 4, 8, 16, 1024, 6, 30, 100}) {
        test_real(n);
    }

    // complex transforms: power-of-two, odd, and size 1
    for (int n : {1, 2, 3, 8, 15, 16, 1000}) {
        test_complex(n);
    }

    test_alloc_semantics();

    if (g_failures == 0) {
        std::printf("all fft tests passed\n");
        return 0;
    }
    std::printf("%d fft test(s) FAILED\n", g_failures);
    return 1;
}
