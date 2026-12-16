#include "indicators/ml/Venom930BreakoutCore.h"
#include <atomic>
#include <thread>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <limits>
#include <numeric>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <vector>
#include <utility>

#define M_PI 3.14159265358979323846

namespace ivb {
using std::string;
using std::vector;

static const double NaN = std::numeric_limits<double>::quiet_NaN();
static inline bool isn(double x) { return std::isnan(x); }
static inline bool fin(double x) { return std::isfinite(x); }
static inline double nmax(double a, double b) { return (isn(a) || isn(b)) ? NaN : std::max(a, b); }

constexpr int OPEN_MIN = 15;
constexpr int N_OPEN = OPEN_MIN / 5;
constexpr int BAR_MIN = 5;
constexpr int MULTS_N = 3, PLEV_N = 3;
static const double MULTS[MULTS_N] = {0.5, 1.0, 2.0};
static const double PLEVELS[PLEV_N] = {0.7, 0.5, 0.3};
enum Outcome { OC_NONE = -1, OC_TARGET = 0, OC_STALL = 1, OC_REVERSAL = 2 };

// ----------------------------------------------------------------------------- parameters
struct Params {
    // Fyers Standard supplies at most one year of intraday history; after
    // incomplete sessions and outcome warmup are excluded, 250 valid days
    // can be unreachable. Keep a substantial sample while allowing that feed.
    int k = 20, min_hist = 180, min_cand = 40;
    double wts[3] = {0.45, 0.20, 0.35};
    double min_move_or = 0.25;   // opening move < this * Reff   -> NEUTRAL
    double min_move_atr = 0.05;  // opening move < this * ATR    -> NEUTRAL
    int min_proj_n = 10;         // valid similar-day outcomes needed for projection lines
    double min_ess = 5.0;        // effective sample size needed for projection lines
    int min_mae_n = 6;           // breakouts needed (per side) to estimate a stop
    double min_mae_neff = 4.0;
    int min_out_n = 3;           // samples needed for a per-outcome MAE quantile
    double min_ext = 0.05;       // projection must be >= this many R beyond its reference
    double min_stop_r = 0.05;    // stop must be >= this many R away from its breakout level
};

// ----------------------------------------------------------------------------- result
struct ProjLine {
    string name;      // e.g. "with-move target 70%"
    string side;      // "with" | "ag"
    double price, prob, ext_r;
};
struct OutcomeStat { double p = NaN; int n = 0; double q = NaN; };
struct StopStat { int n = 0; double neff = 0, q = NaN; OutcomeStat by[3]; };

struct Levels {
    int date = 0;                 // yyyymmdd
    bool neutral = false;
    double direction = 0;         // +1 opening move up, -1 down, 0 flat
    double orh = NaN, orl = NaN, mid = NaN, reff = NaN;
    string lab_w, lab_a;          // "with-move"/"against"  or  "up"/"down" (neutral)
    // projection lines (empty if suppressed)
    vector<ProjLine> lines;
    // protection (stop) levels, NaN = rejected / unreliable (see reason_*)
    double stop_with = NaN, stop_against = NaN;     // by role
    double stop_up_break = NaN, stop_down_break = NaN;  // by physical side (up-break stop lies below ORH)
    string reason_with, reason_against;
    StopStat stat_with, stat_against;
    // probabilities
    double p_first_with = NaN, p_first_ag = NaN, p_nobreak = NaN, fake_with = NaN, fake_ag = NaN;
    double touch_with[MULTS_N] = {NaN, NaN, NaN}, touch_ag[MULTS_N] = {NaN, NaN, NaN};  // for MULTS
    double base_with[MULTS_N] = {NaN, NaN, NaN}, base_ag[MULTS_N] = {NaN, NaN, NaN};
    double p_dir = NaN, p_mix = NaN, p_chop = NaN;
    // quality
    string confidence;            // high | medium | low | suppressed
    bool low_conf = true;
    int n_valid = 0, regime = 0, n_regimes = 1, n_hist = 0, n_cand = 0;
    double ess = 0, mean_dist = NaN;
    bool expanded = false, relaxed = false;
    vector<int> sim_days;         // yyyymmdd, closest first
    vector<string> notes;
};

struct Bar { int ymd; int minute; double o, h, l, c, v; };  // minute = minutes after midnight (IST)

// ----------------------------------------------------------------------------- small helpers
static string fmt(const char* f, ...) {
    char buf[512];
    va_list a;
    va_start(a, f);
    vsnprintf(buf, sizeof buf, f, a);
    va_end(a);
    return buf;
}

static long days_from_civil(int y, int m, int d) {
    y -= m <= 2;
    const long era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (long)doe - 719468;
}
static int ymd_to_days(int ymd) { return (int)days_from_civil(ymd / 10000, (ymd / 100) % 100, ymd % 100); }

static vector<double> shiftv(const vector<double>& x, int k) {
    vector<double> r(x.size(), NaN);
    for (size_t i = k; i < x.size(); ++i) r[i] = x[i - k];
    return r;
}
// pandas rolling(w, min_periods=minp).mean(): NaNs are skipped, need >= minp valid values in window
static vector<double> rollmean(const vector<double>& x, int w, int minp) {
    vector<double> r(x.size(), NaN);
    for (int i = 0; i < (int)x.size(); ++i) {
        int lo = std::max(0, i - w + 1), cnt = 0;
        double s = 0;
        for (int j = lo; j <= i; ++j)
            if (!isn(x[j])) { s += x[j]; ++cnt; }
        if (cnt >= minp && cnt > 0) r[i] = s / cnt;
    }
    return r;
}
static inline double fixinf(double v) { return std::isfinite(v) ? v : NaN; }

static double median_of(vector<double> v) {
    if (v.empty()) return NaN;
    std::sort(v.begin(), v.end());
    size_t n = v.size();
    return n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

// weighted quantile, identical to the Python wq() (np.interp on mid-point cumulative weights)
static double wq(const vector<double>& x0, const vector<double>& w0, double q) {
    vector<std::pair<double, double>> v;
    for (size_t i = 0; i < x0.size(); ++i)
        if (fin(x0[i]) && fin(w0[i]) && w0[i] > 0) v.push_back({x0[i], w0[i]});
    if (v.empty()) return NaN;
    std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    double tot = 0;
    for (auto& p : v) tot += p.second;
    const size_t n = v.size();
    vector<double> c(n);
    double cum = 0;
    for (size_t i = 0; i < n; ++i) { cum += v[i].second; c[i] = (cum - 0.5 * v[i].second) / tot; }
    if (q <= c[0]) return v[0].first;
    if (q >= c[n - 1]) return v[n - 1].first;
    size_t j = std::upper_bound(c.begin(), c.end(), q) - c.begin();
    double t = (q - c[j - 1]) / (c[j] - c[j - 1]);
    return v[j - 1].first + t * (v[j].first - v[j - 1].first);
}
static double eff_n(const vector<double>& w) {
    double s = 0, s2 = 0;
    for (double x : w) { s += x; s2 += x * x; }
    return s2 > 0 ? s * s / s2 : 0.0;
}
// pandas rank(pct=True) with average ties
static vector<double> rank_pct(const vector<double>& x) {
    const int n = (int)x.size();
    vector<int> idx(n);
    std::iota(idx.begin(), idx.end(), 0);
    std::sort(idx.begin(), idx.end(), [&](int a, int b) { return x[a] < x[b]; });
    vector<double> r(n);
    for (int i = 0; i < n;) {
        int j = i;
        while (j + 1 < n && x[idx[j + 1]] == x[idx[i]]) ++j;
        double avg = 0.5 * (i + 1 + j + 1);
        for (int k = i; k <= j; ++k) r[idx[k]] = avg / n;
        i = j + 1;
    }
    return r;
}

// ----------------------------------------------------------------------------- linear algebra
// symmetric eigen-decomposition (cyclic Jacobi); A is n*n row-major
static void jacobi_eig(vector<double> A, int n, vector<double>& e, vector<double>& V) {
    V.assign(n * n, 0.0);
    for (int i = 0; i < n; ++i) V[i * n + i] = 1.0;
    double fro = 0;
    for (double x : A) fro += x * x;
    for (int sweep = 0; sweep < 100; ++sweep) {
        double off = 0;
        for (int i = 0; i < n; ++i)
            for (int j = i + 1; j < n; ++j) off += A[i * n + j] * A[i * n + j];
        if (off <= 1e-30 * fro) break;
        for (int p = 0; p < n - 1; ++p)
            for (int q = p + 1; q < n; ++q) {
                double apq = A[p * n + q];
                if (std::fabs(apq) < 1e-300) continue;
                double th = (A[q * n + q] - A[p * n + p]) / (2.0 * apq);
                double t = (th >= 0 ? 1.0 : -1.0) / (std::fabs(th) + std::sqrt(th * th + 1.0));
                double c = 1.0 / std::sqrt(t * t + 1.0), s = t * c;
                for (int k = 0; k < n; ++k) {
                    double akp = A[k * n + p], akq = A[k * n + q];
                    A[k * n + p] = c * akp - s * akq;
                    A[k * n + q] = s * akp + c * akq;
                }
                for (int k = 0; k < n; ++k) {
                    double apk = A[p * n + k], aqk = A[q * n + k];
                    A[p * n + k] = c * apk - s * aqk;
                    A[q * n + k] = s * apk + c * aqk;
                }
                for (int k = 0; k < n; ++k) {
                    double vkp = V[k * n + p], vkq = V[k * n + q];
                    V[k * n + p] = c * vkp - s * vkq;
                    V[k * n + q] = s * vkp + c * vkq;
                }
            }
    }
    e.resize(n);
    for (int i = 0; i < n; ++i) e[i] = A[i * n + i];
}
// scipy.linalg.pinvh for a symmetric matrix
static vector<double> pinvh(const vector<double>& A, int n) {
    vector<double> e, V;
    jacobi_eig(A, n, e, V);
    double mx = 0;
    for (double x : e) mx = std::max(mx, std::fabs(x));
    double cutoff = n * std::numeric_limits<double>::epsilon() * mx;
    vector<double> P(n * n, 0.0);
    for (int k = 0; k < n; ++k) {
        if (std::fabs(e[k]) <= cutoff) continue;
        double inv = 1.0 / e[k];
        for (int i = 0; i < n; ++i)
            for (int j = 0; j < n; ++j) P[i * n + j] += V[i * n + k] * inv * V[j * n + k];
    }
    return P;
}
// sklearn LedoitWolf().fit(X).precision_   (X: n*p row-major)
static vector<double> ledoit_wolf_precision(vector<double> X, int n, int p) {
    for (int j = 0; j < p; ++j) {
        double m = 0;
        for (int i = 0; i < n; ++i) m += X[i * p + j];
        m /= n;
        for (int i = 0; i < n; ++i) X[i * p + j] -= m;
    }
    vector<double> S(p * p, 0.0);
    for (int i = 0; i < n; ++i)
        for (int a = 0; a < p; ++a)
            for (int b = a; b < p; ++b) S[a * p + b] += X[i * p + a] * X[i * p + b];
    for (int a = 0; a < p; ++a)
        for (int b = a + 1; b < p; ++b) S[b * p + a] = S[a * p + b];
    double delta_ = 0, beta_ = 0, trace_sum = 0;
    for (double x : S) delta_ += x * x;
    delta_ /= (double)n * n;
    for (int i = 0; i < n; ++i) {
        double r = 0;
        for (int a = 0; a < p; ++a) { double x2 = X[i * p + a] * X[i * p + a]; r += x2; trace_sum += x2 / n; }
        beta_ += r * r;
    }
    double mu = trace_sum / p;
    double beta = 1.0 / ((double)p * n) * (beta_ / n - delta_);
    double delta = (delta_ - 2.0 * mu * trace_sum + p * mu * mu) / p;
    beta = std::min(beta, delta);
    double shrink = (beta == 0) ? 0.0 : beta / delta;
    vector<double> C(p * p);
    double tr = 0;
    for (int a = 0; a < p; ++a) tr += S[a * p + a] / n;
    double mu2 = tr / p;
    for (int a = 0; a < p; ++a)
        for (int b = 0; b < p; ++b) C[a * p + b] = (1.0 - shrink) * S[a * p + b] / n;
    for (int a = 0; a < p; ++a) C[a * p + a] += shrink * mu2;
    return pinvh(C, p);
}
// sklearn StandardScaler (population std; ~0 scale -> 1)
static void standardize(const vector<double>& X, int n, int p, const vector<double>& xt,
                        vector<double>& Z, vector<double>& zt) {
    Z.assign(n * p, 0.0);
    zt.assign(p, 0.0);
    for (int j = 0; j < p; ++j) {
        double m = 0, v = 0;
        for (int i = 0; i < n; ++i) m += X[i * p + j];
        m /= n;
        for (int i = 0; i < n; ++i) v += (X[i * p + j] - m) * (X[i * p + j] - m);
        double sd = std::sqrt(v / n);
        if (sd < 10 * std::numeric_limits<double>::epsilon()) sd = 1.0;
        for (int i = 0; i < n; ++i) Z[i * p + j] = (X[i * p + j] - m) / sd;
        zt[j] = (xt[j] - m) / sd;
    }
}
static vector<double> maha_block(const vector<double>& Xh, int H, int p, const vector<double>& xt) {
    vector<double> Z, zt;
    standardize(Xh, H, p, xt, Z, zt);
    vector<double> P = ledoit_wolf_precision(Z, H, p);
    vector<double> d(H);
    vector<double> df(p);
    for (int i = 0; i < H; ++i) {
        for (int j = 0; j < p; ++j) df[j] = Z[i * p + j] - zt[j];
        double q = 0;
        for (int a = 0; a < p; ++a)
            for (int b = 0; b < p; ++b) q += df[a] * P[a * p + b] * df[b];
        d[i] = std::sqrt(std::max(q, 0.0)) / std::sqrt((double)p);
    }
    return d;
}

// ----------------------------------------------------------------------------- GMM (diag) + KMeans
struct Gmm { int k = 0, d = 0; vector<double> w, mu, var; };

// Deterministic Lloyd KMeans initialization.
// The two starts are deliberately data-derived, not RNG-derived. Use the same
// implementation in the Python version if cross-language regime parity is required.
// NumPy legacy RandomState-compatible 53-bit uniform draws using MT19937.
// Used to reproduce sklearn's KMeans++ random stream for random_state=0.
struct NumpyRandomState {
    std::mt19937 mt;
    explicit NumpyRandomState(uint32_t seed = 0) : mt(seed) {}
    uint32_t next_u32() { return mt(); }
    double random_sample() {
        uint32_t a = next_u32() >> 5;
        uint32_t b = next_u32() >> 6;
        return (a * 67108864.0 + b) / 9007199254740992.0;
    }
    uint32_t interval(uint32_t max_inclusive) {
        uint32_t mask = max_inclusive;
        mask |= mask >> 1; mask |= mask >> 2; mask |= mask >> 4;
        mask |= mask >> 8; mask |= mask >> 16;
        uint32_t value;
        do { value = next_u32() & mask; } while (value > max_inclusive);
        return value;
    }
};

// sklearn KMeans(init="k-means++", n_init=1, algorithm="lloyd",
//               max_iter=300, tol=1e-4) initialization and Lloyd refinement.
static vector<int> kmeans_labels(const vector<double>& X, int n, int d, int k,
                                 NumpyRandomState& rng) {
    vector<int> labels(n, 0);
    if (k <= 1) return labels;

    vector<double> centers((size_t)k * d, 0.0);
    vector<double> closest(n, std::numeric_limits<double>::infinity());
    vector<double> candidate_dist(n);

    // sklearn 1.8 KMeans passes uniform sample weights to RandomState.choice(p=...).
    // For equal weights this is a uniform random_sample followed by searchsorted.
    int first = (int)(rng.random_sample() * n);
    if (first >= n) first = n - 1;
    for (int j = 0; j < d; ++j) centers[j] = X[first * d + j];

    auto sqdist = [&](int i, const double* c) {
        double z = 0.0;
        for (int j = 0; j < d; ++j) {
            double q = X[i * d + j] - c[j];
            z += q * q;
        }
        return z;
    };
    for (int i = 0; i < n; ++i) {
        closest[i] = sqdist(i, centers.data());
    }
    double potential = std::accumulate(closest.begin(), closest.end(), 0.0);

    // sklearn's greedy k-means++ uses 2 + log(k) local trials.
    const int local_trials = 2 + (int)std::log((double)k);
    vector<double> cumsum(n);
    for (int c = 1; c < k; ++c) {
        double cumulative = 0.0;
        for (int i = 0; i < n; ++i) {
            cumulative += closest[i];
            cumsum[i] = cumulative;
        }
        int best_candidate = 0;
        double best_potential = std::numeric_limits<double>::infinity();
        for (int t = 0; t < local_trials; ++t) {
            double r = rng.random_sample() * potential;
            int candidate = (int)(std::lower_bound(cumsum.begin(), cumsum.end(), r) - cumsum.begin());
            if (candidate >= n) candidate = n - 1;
            double new_potential = 0.0;
            for (int i = 0; i < n; ++i) {
                double dist = sqdist(i, &X[candidate * d]);
                candidate_dist[i] = std::min(closest[i], dist);
                new_potential += candidate_dist[i];
            }
            if (new_potential < best_potential) {
                best_potential = new_potential;
                best_candidate = candidate;
            }
        }
        for (int j = 0; j < d; ++j) centers[c * d + j] = X[best_candidate * d + j];
        potential = 0.0;
        for (int i = 0; i < n; ++i) {
            closest[i] = std::min(closest[i], sqdist(i, &centers[c * d]));
            potential += closest[i];
        }
    }

    // sklearn computes tol = mean(var(X, axis=0)) * 1e-4.
    double tol = 0.0;
    for (int j = 0; j < d; ++j) {
        double mean = 0.0;
        for (int i = 0; i < n; ++i) mean += X[i * d + j];
        mean /= n;
        double var = 0.0;
        for (int i = 0; i < n; ++i) {
            double q = X[i * d + j] - mean;
            var += q * q;
        }
        tol += var / n;
    }
    tol = (tol / d) * 1e-4;

    vector<double> sums((size_t)k * d);
    vector<int> counts(k);
    vector<double> assigned_dist(n);
    bool strict_convergence = false;
    vector<int> previous_labels(n, -1);
    for (int it = 0; it < 300; ++it) {
        std::fill(sums.begin(), sums.end(), 0.0);
        std::fill(counts.begin(), counts.end(), 0);
        bool labels_same = true;
        for (int i = 0; i < n; ++i) {
            int best = 0;
            double bd = std::numeric_limits<double>::infinity();
            for (int c = 0; c < k; ++c) {
                double q = sqdist(i, &centers[c * d]);
                if (q < bd) { bd = q; best = c; }
            }
            if (best != previous_labels[i]) labels_same = false;
            labels[i] = best;
            assigned_dist[i] = bd;
            ++counts[best];
            for (int j = 0; j < d; ++j) sums[best * d + j] += X[i * d + j];
        }

        // Relocate empty clusters using the farthest currently assigned samples.
        vector<int> empty;
        for (int c = 0; c < k; ++c) if (counts[c] == 0) empty.push_back(c);
        if (!empty.empty()) {
            vector<int> order(n);
            std::iota(order.begin(), order.end(), 0);
            std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
                return assigned_dist[a] > assigned_dist[b];
            });
            for (size_t z = 0; z < empty.size() && z < order.size(); ++z) {
                int c = empty[z], i = order[z], old = labels[i];
                if (counts[old] <= 1) continue;
                --counts[old];
                for (int j = 0; j < d; ++j) {
                    double v = X[i * d + j];
                    sums[old * d + j] -= v;
                    sums[c * d + j] = v;
                }
                counts[c] = 1;
                labels[i] = c;
            }
        }

        double center_shift = 0.0;
        for (int c = 0; c < k; ++c) {
            if (!counts[c]) continue;
            for (int j = 0; j < d; ++j) {
                double next = sums[c * d + j] / counts[c];
                double q = next - centers[c * d + j];
                center_shift += q * q;
                centers[c * d + j] = next;
            }
        }
        if (labels_same) { strict_convergence = true; break; }
        if (center_shift <= tol) break;
        previous_labels = labels;
    }

    // sklearn reruns E-step labels if convergence was not strict.
    (void)strict_convergence;
    for (int i = 0; i < n; ++i) {
        int best = 0;
        double bd = std::numeric_limits<double>::infinity();
        for (int c = 0; c < k; ++c) {
            double q = sqdist(i, &centers[c * d]);
            if (q < bd) { bd = q; best = c; }
        }
        labels[i] = best;
    }
    return labels;
}
static void gmm_mstep(Gmm& g, const vector<double>& Z, int n, const vector<double>& resp, double reg) {
    const int k = g.k, d = g.d;
    const double eps10 = 10 * std::numeric_limits<double>::epsilon();
    vector<double> nk(k, 0.0);
    for (int i = 0; i < n; ++i) for (int c = 0; c < k; ++c) nk[c] += resp[i * k + c];
    for (int c = 0; c < k; ++c) nk[c] += eps10;
    g.mu.assign((size_t)k * d, 0.0);
    g.var.assign((size_t)k * d, 0.0);
    for (int i = 0; i < n; ++i)
        for (int c = 0; c < k; ++c)
            for (int j = 0; j < d; ++j) g.mu[c * d + j] += resp[i * k + c] * Z[i * d + j];
    for (int c = 0; c < k; ++c) for (int j = 0; j < d; ++j) g.mu[c * d + j] /= nk[c];
    for (int i = 0; i < n; ++i)
        for (int c = 0; c < k; ++c)
            for (int j = 0; j < d; ++j) {
                double t = Z[i * d + j] - g.mu[c * d + j];
                g.var[c * d + j] += resp[i * k + c] * t * t;
            }
    for (int c = 0; c < k; ++c) for (int j = 0; j < d; ++j) g.var[c * d + j] = g.var[c * d + j] / nk[c] + reg;
    double sw = 0;
    for (double x : nk) sw += x;
    g.w.assign(k, 0.0);
    for (int c = 0; c < k; ++c) g.w[c] = nk[c] / sw;
}
// returns mean log-likelihood; fills resp (n*k) and optionally per-sample argmax
static double gmm_estep(const Gmm& g, const vector<double>& Z, int n, vector<double>& resp) {
    const int k = g.k, d = g.d;
    const double LOG2PI = std::log(2.0 * M_PI);
    vector<double> lc(k);
    for (int c = 0; c < k; ++c) {
        double s = 0;
        for (int j = 0; j < d; ++j) s += std::log(g.var[c * d + j]);
        lc[c] = std::log(g.w[c]) - 0.5 * (d * LOG2PI + s);
    }
    resp.assign((size_t)n * k, 0.0);
    double tot = 0;
    vector<double> lp(k);
    for (int i = 0; i < n; ++i) {
        double mx = -std::numeric_limits<double>::infinity();
        for (int c = 0; c < k; ++c) {
            double s = 0;
            for (int j = 0; j < d; ++j) { double t = Z[i * d + j] - g.mu[c * d + j]; s += t * t / g.var[c * d + j]; }
            lp[c] = lc[c] - 0.5 * s;
            mx = std::max(mx, lp[c]);
        }
        double se = 0;
        for (int c = 0; c < k; ++c) se += std::exp(lp[c] - mx);
        double lse = mx + std::log(se);
        tot += lse;
        for (int c = 0; c < k; ++c) resp[i * k + c] = std::exp(lp[c] - lse);
    }
    return tot / n;
}
static int gmm_predict_one(const Gmm& g, const double* z) {
    const int k = g.k, d = g.d;
    int best = 0;
    double bv = -std::numeric_limits<double>::infinity();
    for (int c = 0; c < k; ++c) {
        double s = 0, ls = 0;
        for (int j = 0; j < d; ++j) { double t = z[j] - g.mu[c * d + j]; s += t * t / g.var[c * d + j]; ls += std::log(g.var[c * d + j]); }
        double v = std::log(g.w[c]) - 0.5 * (d * std::log(2.0 * M_PI) + ls) - 0.5 * s;
        if (v > bv) { bv = v; best = c; }
    }
    return best;
}
static Gmm gmm_fit(const vector<double>& Z, int n, int d, int k, int n_init, double reg) {
    // sklearn GaussianMixture defaults:
    // covariance_type="diag", init_params="kmeans", max_iter=100,
    // tol=1e-3, n_init=2, reg_covar=1e-3, random_state=0.
    NumpyRandomState rng(0);
    Gmm best;
    double best_lower_bound = -std::numeric_limits<double>::infinity();

    for (int init = 0; init < n_init; ++init) {
        vector<int> labels = kmeans_labels(Z, n, d, k, rng);
        vector<double> resp((size_t)n * k, 0.0);
        for (int i = 0; i < n; ++i) resp[i * k + labels[i]] = 1.0;

        Gmm g;
        g.k = k;
        g.d = d;
        gmm_mstep(g, Z, n, resp, reg);

        double lower_bound = -std::numeric_limits<double>::infinity();
        double previous_lower_bound = -std::numeric_limits<double>::infinity();
        for (int it = 0; it < 100; ++it) {
            lower_bound = gmm_estep(g, Z, n, resp); // sklearn's lower_bound from E-step
            gmm_mstep(g, Z, n, resp, reg);
            if (std::isfinite(previous_lower_bound) &&
                std::fabs(lower_bound - previous_lower_bound) < 1e-3) break;
            previous_lower_bound = lower_bound;
        }

        // sklearn selects the best initialization by lower_bound_, not final BIC.
        if (lower_bound > best_lower_bound || best.k == 0) {
            best_lower_bound = lower_bound;
            best = std::move(g);
        }
    }
    return best;
}
static double gmm_bic(const Gmm& g, const vector<double>& Z, int n) {
    vector<double> resp;
    double score = gmm_estep(g, Z, n, resp);
    int npar = 2 * g.k * g.d + g.k - 1;
    return -2.0 * score * n + npar * std::log((double)n);
}
static void fit_regimes(const vector<double>& Xh, int H, int p, const vector<double>& xt,
                        vector<int>& lab, int& reg_t, int& K) {
    vector<double> Z, zt;
    standardize(Xh, H, p, xt, Z, zt);
    bool have = false;
    Gmm best;
    double bb = std::numeric_limits<double>::infinity();
    for (int k = 1; k <= 3; ++k) {
        if (H < 40 * k) break;
        Gmm g = gmm_fit(Z, H, p, k, 2, 1e-3);
        double b = gmm_bic(g, Z, H);
        if (b < bb) { bb = b; best = g; have = true; }
    }
    if (!have) { lab.assign(H, 0); reg_t = 0; K = 1; return; }
    lab.resize(H);
    for (int i = 0; i < H; ++i) lab[i] = gmm_predict_one(best, &Z[i * p]);
    reg_t = gmm_predict_one(best, zt.data());
    K = best.k;
}

// ----------------------------------------------------------------------------- validation
static bool validate_projection(double y, double ref, double direction, double reff, double min_ext) {
    return fin(y) && fin(ref) && direction * (y - ref) >= min_ext * reff;
}
// Stops by PHYSICAL side. Invalid estimates are REJECTED (NaN), never clamped.
static void validate_protection(double& su, double& sd, double orh, double orl, double reff, double min_dist,
                                string& why_up, string& why_dn) {
    why_up.clear();
    why_dn.clear();
    if (!fin(su)) { why_up = "no reliable estimate"; su = NaN; }
    else if (orh - su < min_dist * reff) { why_up = "stop on/above the up-break level (too tight or wrong side)"; su = NaN; }
    else if (su <= orl) { why_up = "stop beyond the opposite side of the range"; su = NaN; }
    if (!fin(sd)) { why_dn = "no reliable estimate"; sd = NaN; }
    else if (sd - orl < min_dist * reff) { why_dn = "stop on/below the down-break level (too tight or wrong side)"; sd = NaN; }
    else if (sd >= orh) { why_dn = "stop beyond the opposite side of the range"; sd = NaN; }
    if (fin(su) && fin(sd) && su <= sd) {
        why_up = why_dn = "up-stop and down-stop overlap";
        su = sd = NaN;
    }
}

// ----------------------------------------------------------------------------- engine
enum Feat {
    CP0, CP1, CP2, LOC15, GAPCLOSE, PCLOC, PREVRET, RET5, CMA20,   // CLOSE block
    GAPAL, GAPABS, RANGE15, ER15, LVOL15,                          // OPEN block
    VR520, ER5, PREVRANGE, PREVER, PREVTR,                         // CTX block
    ABSRET5,                                                       // regime only
    NF
};
static const vector<int> CLOSE_COLS = {CP0, CP1, CP2, LOC15, GAPCLOSE, PCLOC, PREVRET, RET5, CMA20};
static const vector<int> OPEN_COLS = {GAPAL, GAPABS, RANGE15, ER15, LVOL15};
static const vector<int> CTX_COLS = {VR520, ER5, PREVRANGE, PREVER, PREVTR};
static const vector<int> REG_COLS = {VR520, ER5, PREVRANGE, ABSRET5};

class Engine {
public:
    explicit Engine(Params p = Params()) : P(p) {}

    // bars in IST, timestamp = bar start; 5-minute or 1-minute
    void set_bars(vector<Bar> bars) {
        auto key = [](const Bar& b) { return (long)b.ymd * 10000 + b.minute; };
        std::stable_sort(bars.begin(), bars.end(), [&](const Bar& a, const Bar& b) { return key(a) < key(b); });
        bars.erase(std::unique(bars.begin(), bars.end(), [&](const Bar& a, const Bar& b) { return key(a) == key(b); }), bars.end());
        bars.erase(std::remove_if(bars.begin(), bars.end(), [](const Bar& b) { return b.minute < 555 || b.minute > 929; }), bars.end());
        vector<double> diffs;
        for (size_t i = 1; i < bars.size(); ++i)
            diffs.push_back((double)(ymd_to_days(bars[i].ymd) - ymd_to_days(bars[i - 1].ymd)) * 1440.0 + bars[i].minute - bars[i - 1].minute);
        double step = median_of(diffs);
        if (!isn(step) && step < BAR_MIN - 0.01) {        // 1-minute -> 5-minute
            vector<Bar> out;
            for (const Bar& b : bars) {
                int bm = (b.minute / BAR_MIN) * BAR_MIN;
                if (!out.empty() && out.back().ymd == b.ymd && out.back().minute == bm) {
                    Bar& o = out.back();
                    o.h = std::max(o.h, b.h); o.l = std::min(o.l, b.l); o.c = b.c; o.v += b.v;
                } else out.push_back({b.ymd, bm, b.o, b.h, b.l, b.c, b.v});
            }
            bars.swap(out);
            bars.erase(std::remove_if(bars.begin(), bars.end(), [](const Bar& b) { return b.minute < 555 || b.minute > 929; }), bars.end());
        }
        days_.clear();
        for (const Bar& b : bars) {
            if (days_.empty() || days_.back().ymd != b.ymd) days_.push_back({b.ymd, {}});
            days_.back().b.push_back(b);
        }
    }

    void build() { build_raw(); build_features(); build_outcomes(); build_mae(); }

    int n_days() const { return (int)R.size(); }
    int date_at(int row) const { return R[row].ymd; }

    // ---- the prediction ---------------------------------------------------------------
    std::optional<Levels> predict(int t) const {
        const int n = (int)R.size();
        if (t < 0 || t >= n) return std::nullopt;
        for (int c = 0; c < NF; ++c) if (isn(X[c][t])) return std::nullopt;
        if (isn(s_[t])) return std::nullopt;

        // history: complete past days with valid features AND valid outcomes
        vector<int> hist;
        for (int i = 0; i < t; ++i) {
            if (!R[i].complete || isn(s_[i])) continue;
            bool ok = true;
            for (int c = 0; c < NF && ok; ++c) if (isn(X[c][i])) ok = false;
            if (!ok || !fin(with_ext[i]) || !fin(ag_ext[i]) || isn(fb_with[i])) continue;
            hist.push_back(i);
        }
        const int H = (int)hist.size();
        if (H < P.min_hist) return std::nullopt;

        // vote labels (directional / mixed / choppy) from past er, tr ranks
        vector<double> erh(H), trh(H);
        for (int j = 0; j < H; ++j) { erh[j] = R[hist[j]].er; trh[j] = R[hist[j]].tr; }
        vector<double> r1 = rank_pct(erh), r2 = rank_pct(trh);
        vector<char> labels(H);
        for (int j = 0; j < H; ++j) {
            double sc = (r1[j] + r2[j]) / 2.0;
            labels[j] = sc >= 2.0 / 3.0 ? 'D' : (sc <= 1.0 / 3.0 ? 'C' : 'M');
        }

        // directional open and flat open are different situations: only compare like with like
        const bool neutral = (s_[t] == 0);
        vector<char> cls_h(H);
        int ncls = 0;
        for (int j = 0; j < H; ++j) { cls_h[j] = ((s_[hist[j]] == 0) == neutral); ncls += cls_h[j]; }
        if (ncls < P.min_cand) return std::nullopt;

        // regime gate (GMM + BIC, fitted on past days only)
        const int pr = (int)REG_COLS.size();
        vector<double> Xr((size_t)H * pr), xr(pr);
        for (int j = 0; j < H; ++j) for (int c = 0; c < pr; ++c) Xr[j * pr + c] = X[REG_COLS[c]][hist[j]];
        for (int c = 0; c < pr; ++c) xr[c] = X[REG_COLS[c]][t];
        vector<int> reg_h; int reg_t = 0, K = 1;
        fit_regimes(Xr, H, pr, xr, reg_h, reg_t, K);
        int n_cand_reg = 0;
        vector<char> cand(H);
        for (int j = 0; j < H; ++j) { bool c = (reg_h[j] == reg_t) && cls_h[j]; cand[j] = c; n_cand_reg += c; }
        const bool relaxed = n_cand_reg < P.min_cand;
        if (relaxed) for (int j = 0; j < H; ++j) cand[j] = cls_h[j];

        // 3-block Ledoit-Wolf Mahalanobis distance
        auto block = [&](const vector<int>& cols) {
            const int p = (int)cols.size();
            vector<double> Xh((size_t)H * p), xt(p);
            for (int j = 0; j < H; ++j) for (int c = 0; c < p; ++c) Xh[j * p + c] = X[cols[c]][hist[j]];
            for (int c = 0; c < p; ++c) xt[c] = X[cols[c]][t];
            return maha_block(Xh, H, p, xt);
        };
        vector<double> dc = block(CLOSE_COLS), dop = block(OPEN_COLS), dx = block(CTX_COLS), d(H);
        for (int j = 0; j < H; ++j) d[j] = P.wts[0] * dc[j] + P.wts[1] * dop[j] + P.wts[2] * dx[j];

        auto by_dist = [&](vector<int>& v) {
            std::stable_sort(v.begin(), v.end(), [&](int a, int b) { return d[a] < d[b]; });
        };
        vector<int> order;
        for (int j = 0; j < H; ++j) if (cand[j]) order.push_back(j);
        by_dist(order);
        bool expanded = false;
        if ((int)order.size() < P.k) {
            vector<char> in(H, 0);
            for (int j : order) in[j] = 1;
            vector<int> rest;
            for (int j = 0; j < H; ++j) if (cls_h[j] && !in[j]) rest.push_back(j);
            by_dist(rest);
            order.insert(order.end(), rest.begin(), rest.end());
            if ((int)order.size() > P.k) order.resize(P.k);
            expanded = true;
        } else order.resize(P.k);
        const int m = (int)order.size();
        if (m == 0) return std::nullopt;

        vector<int> sel(m);
        vector<double> dsel(m), w(m);
        for (int j = 0; j < m; ++j) { sel[j] = hist[order[j]]; dsel[j] = d[order[j]]; }
        const double med = median_of(dsel);
        double mean_dist = 0;
        for (int j = 0; j < m; ++j) { w[j] = std::exp(-dsel[j] / (med + 1e-9)); mean_dist += dsel[j]; }
        mean_dist /= m;

        Levels L;
        L.date = R[t].ymd;
        L.neutral = neutral;
        L.direction = s_[t];
        L.expanded = expanded; L.relaxed = relaxed;
        L.regime = reg_t; L.n_regimes = K; L.n_hist = H; L.n_cand = n_cand_reg; L.mean_dist = mean_dist;
        for (int j = 0; j < m; ++j) L.sim_days.push_back(R[sel[j]].ymd);

        // ---- projection samples: drop NaN, enforce minimum sizes
        vector<double> we(m), ae(m), wv(m);
        int n_valid = 0;
        for (int j = 0; j < m; ++j) {
            we[j] = with_ext[sel[j]]; ae[j] = ag_ext[sel[j]];
            bool ok = fin(we[j]) && fin(ae[j]);
            wv[j] = ok ? w[j] : 0.0;
            n_valid += ok;
        }
        const double ess = eff_n(wv);
        const bool proj_ok = n_valid >= P.min_proj_n && ess >= P.min_ess;
        if (!proj_ok)
            L.notes.push_back(fmt("projections suppressed: valid samples %d (<%d) or ESS %.1f (<%g)", n_valid, P.min_proj_n, ess, P.min_ess));
        double wvs = 0;
        for (double x : wv) wvs += x;
        auto tprob = [&](const vector<double>& x, double mult) {
            if (!proj_ok) return NaN;
            double s = 0;
            for (int j = 0; j < m; ++j) s += wv[j] * (x[j] >= mult ? 1.0 : 0.0);
            return s / wvs;
        };
        for (int i = 0; i < MULTS_N; ++i) { L.touch_with[i] = tprob(we, MULTS[i]); L.touch_ag[i] = tprob(ae, MULTS[i]); }
        double xw[PLEV_N], xa[PLEV_N];
        for (int i = 0; i < PLEV_N; ++i) {
            xw[i] = proj_ok ? wq(we, wv, 1.0 - PLEVELS[i]) : NaN;   // wv==0 entries are ignored (w>0 filter)
            xa[i] = proj_ok ? wq(ae, wv, 1.0 - PLEVELS[i]) : NaN;
        }

        const double sgn = sf_[t];
        const double orh = R[t].orh, orl = R[t].orl;
        const double reff = std::max(orh - orl, 0.3 * atr_[t]);
        const double lv_w = sgn > 0 ? orh : orl, lv_a = sgn > 0 ? orl : orh;
        L.orh = orh; L.orl = orl; L.mid = 0.5 * (orh + orl); L.reff = reff;
        L.lab_w = neutral ? "up" : "with-move";
        L.lab_a = neutral ? "down" : "against";

        // ---- projection lines: validated direction + strict probability ordering
        auto make_lines = [&](const double* ext, double ref, double direction, const char* side, const string& label) {
            double prev = 0.0;
            for (int i = 0; i < PLEV_N; ++i) {                      // 70% -> 50% -> 30%  => extension must grow
                double e = ext[i];
                double y = fin(e) ? ref + direction * e * reff : NaN;
                if (!validate_projection(y, ref, direction, reff, P.min_ext)) continue;
                if (e <= prev + 1e-6) continue;
                L.lines.push_back({fmt("%s target %d%%", label.c_str(), (int)std::lround(PLEVELS[i] * 100)), side, y, PLEVELS[i], e});
                prev = e;
            }
        };
        if (proj_ok) {
            make_lines(xw, lv_w, sgn, "with", L.lab_w);
            make_lines(xa, lv_a, -sgn, "ag", L.lab_a);
        }

        // ---- protection: MAE over ALL breakouts, validated, rejected if invalid
        L.stat_with = mae_stats(sel, w, true);
        L.stat_against = mae_stats(sel, w, false);
        const double q_up = sgn > 0 ? L.stat_with.q : L.stat_against.q;
        const double q_dn = sgn > 0 ? L.stat_against.q : L.stat_with.q;
        double su = fin(q_up) ? orh - q_up * reff : NaN;
        double sd = fin(q_dn) ? orl + q_dn * reff : NaN;
        string why_up, why_dn;
        validate_protection(su, sd, orh, orl, reff, P.min_stop_r, why_up, why_dn);
        L.stop_up_break = su; L.stop_down_break = sd;
        L.stop_with = sgn > 0 ? su : sd;
        L.stop_against = sgn > 0 ? sd : su;
        L.reason_with = sgn > 0 ? why_up : why_dn;
        L.reason_against = sgn > 0 ? why_dn : why_up;
        if (!L.reason_with.empty()) L.notes.push_back(L.lab_w + " protection rejected: " + L.reason_with);
        if (!L.reason_against.empty()) L.notes.push_back(L.lab_a + " protection rejected: " + L.reason_against);

        // ---- first-break probabilities, fake-out rates, regime-type probabilities
        double den = 0, a1 = 0, a2 = 0, a3 = 0;
        for (int j = 0; j < m; ++j) {
            double fb = fb_with[sel[j]];
            if (!fin(fb)) continue;
            den += w[j];
            if (fb > 0) a1 += w[j]; else if (fb < 0) a2 += w[j]; else a3 += w[j];
        }
        if (den > 0) { L.p_first_with = a1 / den; L.p_first_ag = a2 / den; L.p_nobreak = a3 / den; }
        auto wmean = [&](const vector<double>& col) {
            double s = 0, ws = 0;
            for (int j = 0; j < m; ++j) { double v = col[sel[j]]; if (fin(v)) { s += v * w[j]; ws += w[j]; } }
            return ws > 0 ? s / ws : NaN;
        };
        L.fake_with = wmean(fake_with); L.fake_ag = wmean(fake_ag);
        double wsum = 0, pD = 0, pM = 0, pC = 0;
        for (int j = 0; j < m; ++j) {
            wsum += w[j];
            char lb = labels[order[j]];
            (lb == 'D' ? pD : lb == 'M' ? pM : pC) += w[j];
        }
        L.p_dir = pD / wsum; L.p_mix = pM / wsum; L.p_chop = pC / wsum;

        // base rates from the same direction class
        for (int i = 0; i < MULTS_N; ++i) {
            double cw = 0, ca = 0; int cn = 0;
            for (int j = 0; j < H; ++j) if (cls_h[j]) { ++cn; cw += with_ext[hist[j]] >= MULTS[i]; ca += ag_ext[hist[j]] >= MULTS[i]; }
            L.base_with[i] = cw / cn; L.base_ag[i] = ca / cn;
        }

        // ---- confidence
        L.ess = ess; L.n_valid = n_valid;
        if (!proj_ok) L.confidence = "suppressed";
        else if (expanded || ess < 8 || n_valid < 15) L.confidence = "low";
        else if (relaxed || ess < 12) L.confidence = "medium";
        else L.confidence = "high";
        L.low_conf = (L.confidence == "low" || L.confidence == "suppressed");
        return L;
    }

private:
    struct Day { int ymd; vector<Bar> b; };
    struct Row {
        int di = 0, ymd = 0, post0 = 0;
        double fo = NaN, orh = NaN, orl = NaN, v15 = NaN, er15 = NaN, cp[N_OPEN] = {NaN, NaN, NaN};
        bool complete = false;
        double o = NaN, h = NaN, l = NaN, c = NaN, rng = NaN, er = NaN, tr = NaN;
        double up_px = NaN, dn_px = NaN, fb = NaN, fake_up = NaN, fake_dn = NaN;
    };

    Params P;
    vector<Day> days_;
    vector<Row> R;
    vector<double> X[NF];
    vector<double> s_, sf_, atr_;
    vector<double> reff_, with_ext, ag_ext, fb_with, fake_with, fake_ag, ae_with, ae_ag;
    vector<int> oc_with, oc_ag;

    void build_raw() {
        R.clear();
        const int exp_full = 375 / BAR_MIN;
        const int cutoff = 9 * 60 + 15 + OPEN_MIN;
        for (int di = 0; di < (int)days_.size(); ++di) {
            const auto& b = days_[di].b;
            const int nb = (int)b.size();
            int nf = 0;
            while (nf < nb && b[nf].minute < cutoff) ++nf;
            if (nf < N_OPEN) continue;
            Row r;
            r.di = di; r.ymd = days_[di].ymd; r.post0 = nf;
            r.fo = b[0].o;
            r.orh = -1e300; r.orl = 1e300; r.v15 = 0;
            double p15 = 0, prev = r.fo;
            for (int i = 0; i < N_OPEN; ++i) {
                r.orh = std::max(r.orh, b[i].h); r.orl = std::min(r.orl, b[i].l); r.v15 += b[i].v;
                p15 += std::fabs(b[i].c - prev); prev = b[i].c; r.cp[i] = b[i].c;
            }
            r.er15 = p15 > 0 ? std::fabs(b[N_OPEN - 1].c - r.fo) / p15 : 0.0;
            r.complete = nb >= 0.9 * exp_full && b[nb - 1].minute >= 15 * 60 && nb - nf > 0;
            if (r.complete) {
                r.o = b[0].o; r.c = b[nb - 1].c;
                r.h = -1e300; r.l = 1e300;
                double path = 0; prev = r.o;
                for (int i = 0; i < nb; ++i) { r.h = std::max(r.h, b[i].h); r.l = std::min(r.l, b[i].l); path += std::fabs(b[i].c - prev); prev = b[i].c; }
                int iu = -1, idn = -1;
                double mxh = -1e300, mnl = 1e300;
                for (int i = nf; i < nb; ++i) {
                    mxh = std::max(mxh, b[i].h); mnl = std::min(mnl, b[i].l);
                    if (iu < 0 && b[i].h > r.orh) iu = i;
                    if (idn < 0 && b[i].l < r.orl) idn = i;
                }
                int fb;
                if (iu < 0 && idn < 0) fb = 0;
                else if (idn < 0) fb = 1;
                else if (iu < 0) fb = -1;
                else if (iu != idn) fb = iu < idn ? 1 : -1;
                else fb = b[iu].c >= b[iu].o ? 1 : -1;
                r.rng = r.h - r.l;
                r.er = path > 0 ? std::fabs(r.c - r.o) / path : 0.0;
                r.tr = r.h > r.l ? std::fabs(r.c - r.o) / (r.h - r.l) : 0.0;
                r.up_px = std::max(0.0, mxh - r.orh);
                r.dn_px = std::max(0.0, r.orl - mnl);
                r.fb = fb;
                const double clast = b[nb - 1].c;
                r.fake_up = iu >= 0 ? (clast < r.orh ? 1.0 : 0.0) : NaN;
                r.fake_dn = idn >= 0 ? (clast > r.orl ? 1.0 : 0.0) : NaN;
            }
            R.push_back(r);
        }
    }

    void build_features() {
        const int n = (int)R.size();
        const double eps = 1e-9;
        auto col = [&](auto f) { vector<double> v(n); for (int i = 0; i < n; ++i) v[i] = f(R[i]); return v; };
        vector<double> fo = col([](const Row& r) { return r.fo; }), orh = col([](const Row& r) { return r.orh; }),
                       orl = col([](const Row& r) { return r.orl; }), v15 = col([](const Row& r) { return r.v15; }),
                       er15 = col([](const Row& r) { return r.er15; }), cc = col([](const Row& r) { return r.c; }),
                       oo = col([](const Row& r) { return r.o; }), hh = col([](const Row& r) { return r.h; }),
                       ll = col([](const Row& r) { return r.l; }), rng = col([](const Row& r) { return r.rng; }),
                       er = col([](const Row& r) { return r.er; }), tr = col([](const Row& r) { return r.tr; }),
                       cp2 = col([](const Row& r) { return r.cp[N_OPEN - 1]; });
        vector<double> cp[N_OPEN];
        for (int k = 0; k < N_OPEN; ++k) cp[k] = col([k](const Row& r) { return r.cp[k]; });

        vector<double> prev_c = shiftv(cc, 1), prev_o = shiftv(oo, 1), prev_h = shiftv(hh, 1), prev_l = shiftv(ll, 1);
        atr_ = shiftv(rollmean(rng, 10, 5), 1);
        vector<double> c6 = shiftv(cc, 6), cma = shiftv(rollmean(cc, 20, 10), 1);
        vector<double> v10 = shiftv(rollmean(v15, 10, 5), 1);
        vector<double> r5 = shiftv(rollmean(rng, 5, 3), 1), r20 = shiftv(rollmean(rng, 20, 10), 1);
        vector<double> er5v = shiftv(rollmean(er, 5, 3), 1), rng1 = shiftv(rng, 1), er1 = shiftv(er, 1), tr1 = shiftv(tr, 1);

        s_.assign(n, NaN); sf_.assign(n, NaN);
        for (int c = 0; c < NF; ++c) X[c].assign(n, NaN);
        const double sq5 = std::sqrt(5.0);
        for (int i = 0; i < n; ++i) {
            const double atr = atr_[i];
            // opening direction with minimum-move threshold -> +1 / -1 / 0 (neutral)
            const double reff0 = nmax(orh[i] - orl[i], 0.3 * atr);
            const double move = cp2[i] - fo[i];
            const double thr = nmax(P.min_move_or * reff0, P.min_move_atr * atr);
            double s = (std::fabs(move) < thr) ? 0.0 : (move > 0 ? 1.0 : (move < 0 ? -1.0 : 0.0));
            if (isn(atr)) s = NaN;
            s_[i] = s;
            const double sf = (!isn(s) && s == 0) ? 1.0 : s;      // neutral days: unmirrored ("with" = UP)
            sf_[i] = sf;
            for (int k = 0; k < N_OPEN; ++k) X[CP0 + k][i] = fixinf((cp[k][i] - fo[i]) / atr * sf);
            const double loc = (cp2[i] - orl[i]) / (orh[i] - orl[i] + eps);
            X[LOC15][i] = fixinf(sf > 0 ? loc : 1 - loc);
            X[GAPCLOSE][i] = fixinf((cp2[i] - prev_c[i]) / atr * sf);
            const double pcl = (prev_c[i] - prev_l[i]) / (prev_h[i] - prev_l[i] + eps);
            X[PCLOC][i] = fixinf(sf > 0 ? pcl : 1 - pcl);
            X[PREVRET][i] = fixinf((prev_c[i] - prev_o[i]) / atr * sf);
            X[RET5][i] = fixinf((prev_c[i] - c6[i]) / (atr * sq5) * sf);
            X[CMA20][i] = fixinf((prev_c[i] - cma[i]) / atr * sf);
            const double gap_n = (fo[i] - prev_c[i]) / atr;
            X[GAPAL][i] = fixinf(gap_n * sf);
            X[GAPABS][i] = fixinf(std::fabs(gap_n));
            X[RANGE15][i] = fixinf((orh[i] - orl[i]) / atr);
            X[ER15][i] = fixinf(er15[i]);
            X[LVOL15][i] = fixinf(std::log((v15[i] + 1) / (v10[i] + 1)));
            X[VR520][i] = fixinf(r5[i] / r20[i]);
            X[ER5][i] = fixinf(er5v[i]);
            X[PREVRANGE][i] = fixinf(rng1[i] / atr);
            X[PREVER][i] = fixinf(er1[i]);
            X[PREVTR][i] = fixinf(tr1[i]);
            X[ABSRET5][i] = fixinf(std::fabs(prev_c[i] - c6[i]) / (atr * sq5));
        }
    }

    void build_outcomes() {
        const int n = (int)R.size();
        reff_.assign(n, NaN); with_ext.assign(n, NaN); ag_ext.assign(n, NaN); fb_with.assign(n, NaN);
        fake_with.assign(n, NaN); fake_ag.assign(n, NaN);
        for (int i = 0; i < n; ++i) {
            if (isn(sf_[i])) continue;
            const double sf = sf_[i];
            reff_[i] = nmax(R[i].orh - R[i].orl, 0.3 * atr_[i]);
            const double up = R[i].up_px / reff_[i], dn = R[i].dn_px / reff_[i];
            with_ext[i] = sf > 0 ? up : dn;
            ag_ext[i] = sf > 0 ? dn : up;
            fb_with[i] = R[i].fb * sf;
            fake_with[i] = sf > 0 ? R[i].fake_up : R[i].fake_dn;
            fake_ag[i] = sf > 0 ? R[i].fake_dn : R[i].fake_up;
        }
    }

    // MAE of EVERY historical breakout (target / stall / reversal), see the Python docstring.
    void build_mae() {
        const int n = (int)R.size();
        ae_with.assign(n, NaN); ae_ag.assign(n, NaN);
        oc_with.assign(n, OC_NONE); oc_ag.assign(n, OC_NONE);
        for (int i = 0; i < n; ++i) {
            if (!R[i].complete) continue;
            const double reff = reff_[i], sf = sf_[i];
            if (isn(reff) || reff <= 0 || isn(sf)) continue;
            const auto& b = days_[R[i].di].b;
            if ((int)b.size() <= R[i].post0) continue;
            double mu, md; int ou, od;
            mae_side(b, R[i].post0, R[i].orh, +1, reff, mu, ou);
            mae_side(b, R[i].post0, R[i].orl, -1, reff, md, od);
            if (sf > 0) { ae_with[i] = mu; ae_ag[i] = md; oc_with[i] = ou; oc_ag[i] = od; }
            else        { ae_with[i] = md; ae_ag[i] = mu; oc_with[i] = od; oc_ag[i] = ou; }
        }
    }
    static void mae_side(const vector<Bar>& b, int p0, double level, int dir, double reff, double& mae, int& oc) {
        const int n = (int)b.size();
        int bi = -1;
        for (int j = p0; j < n; ++j) if (dir > 0 ? b[j].h > level : b[j].l < level) { bi = j; break; }
        if (bi < 0) { mae = NaN; oc = OC_NONE; return; }
        int e = -1;
        for (int j = bi; j < n; ++j) if (dir > 0 ? b[j].h >= level + reff : b[j].l <= level - reff) { e = j; break; }
        if (e >= 0) oc = OC_TARGET;
        else {
            e = n - 1;
            const double cl = b[n - 1].c;
            oc = (dir > 0 ? cl < level : cl > level) ? OC_REVERSAL : OC_STALL;
        }
        if (dir > 0) { double mn = 1e300; for (int j = bi; j <= e; ++j) mn = std::min(mn, b[j].l); mae = std::max(0.0, level - mn) / reff; }
        else         { double mx = -1e300; for (int j = bi; j <= e; ++j) mx = std::max(mx, b[j].h); mae = std::max(0.0, mx - level) / reff; }
    }

    // 75th-percentile adverse excursion over ALL breakouts of one side + per-outcome breakdown
    StopStat mae_stats(const vector<int>& sel, const vector<double>& w, bool with_side) const {
        const vector<double>& v = with_side ? ae_with : ae_ag;
        const vector<int>& oc = with_side ? oc_with : oc_ag;
        StopStat st;
        vector<double> xs, ws;
        vector<int> ocs;
        for (size_t j = 0; j < sel.size(); ++j) {
            double x = v[sel[j]];
            if (fin(x) && fin(w[j]) && w[j] > 0) { xs.push_back(x); ws.push_back(w[j]); ocs.push_back(oc[sel[j]]); }
        }
        st.n = (int)xs.size();
        if (st.n == 0) return st;
        st.neff = eff_n(ws);
        if (st.n >= P.min_mae_n && st.neff >= P.min_mae_neff) st.q = wq(xs, ws, 0.75);
        double tot = 0;
        for (double x : ws) tot += x;
        for (int c = 0; c < 3; ++c) {
            vector<double> xc, wc;
            double pc = 0;
            for (size_t j = 0; j < xs.size(); ++j) if (ocs[j] == c) { xc.push_back(xs[j]); wc.push_back(ws[j]); pc += ws[j]; }
            st.by[c].n = (int)xc.size();
            st.by[c].p = pc / tot;
            st.by[c].q = (int)xc.size() >= P.min_out_n ? wq(xc, wc, 0.75) : NaN;
        }
        return st;
    }
};

}  // namespace ivb
namespace vc::ml::ivb {

std::vector<DayLevels> calculate(const std::vector<Bar>& inputBars)
{
    std::vector<::ivb::Bar> bars;
    bars.reserve(inputBars.size());
    for (const auto& bar : inputBars)
        bars.push_back(::ivb::Bar{bar.ymd, bar.minute, bar.open, bar.high, bar.low, bar.close, bar.volume});

    ::ivb::Engine engine;
    engine.set_bars(std::move(bars));
    engine.build();

    const int count = engine.n_days();
    std::vector<std::optional<::ivb::Levels>> calculated(static_cast<std::size_t>(count));
    const unsigned int concurrency = std::max(1u, std::min(4u, std::thread::hardware_concurrency()));
    std::atomic<int> nextRow{0};
    std::vector<std::thread> workers;
    workers.reserve(concurrency);
    for (unsigned int worker = 0; worker < concurrency; ++worker) {
        workers.emplace_back([&] {
            for (;;) {
                const int row = nextRow.fetch_add(1, std::memory_order_relaxed);
                if (row >= count) break;
                calculated[static_cast<std::size_t>(row)] = engine.predict(row);
            }
        });
    }
    for (auto& worker : workers) worker.join();

    std::vector<DayLevels> result;
    result.reserve(calculated.size());
    for (auto& item : calculated) {
        if (!item) continue;
        const auto& level = *item;
        DayLevels day;
        day.ymd = level.date;
        day.orh = level.orh;
        day.orl = level.orl;
        day.mid = level.mid;
        day.stopUpBreak = level.stop_up_break;
        day.stopDownBreak = level.stop_down_break;
        day.projections.reserve(level.lines.size());
        for (const auto& line : level.lines) {
            if (!std::isfinite(line.price) || !std::isfinite(line.prob)) continue;
            day.projections.push_back({line.side == "with", line.price, line.prob});
        }
        result.push_back(std::move(day));
    }
    return result;
}

} // namespace vc::ml::ivb





