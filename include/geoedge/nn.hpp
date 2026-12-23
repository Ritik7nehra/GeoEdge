// A small learned damage detector, run without any ML framework: dilated 1D convolutions over the N segments
// of the beam, in float32 and in int8. Trained in PyTorch (ml/train.py), exported by ml/export_nn.py.
//
// The forward pass uses only stack arrays: no heap allocation after load().
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

#include "geoedge/reconstruct.hpp"

namespace geoedge {

inline constexpr float kKappaScale = 0.05f;    // must match ml/common.py
inline constexpr float kStrainScale = 5e-4f;

template <int N>
class SegNet {
public:
    static constexpr int kMaxCh = 16, kMaxK = 5, kMaxLayers = 4;
    static constexpr int kPad = 8;            // largest padding: dilation 4 x half-kernel 2
    static constexpr int kRow = N + 2 * kPad;
    // Channels a LearnedDetector can supply: 4 fibers + position, or 3 curvature components + position. A model whose first
    // layer asks for more would make the detector read and write past its input buffer, so load() refuses it.
    static constexpr int kMaxInputCh = 5;

    struct Layer {
        int cin = 0, cout = 0, k = 0, dil = 1;
        bool relu = false;
        std::array<float, kMaxCh * kMaxCh * kMaxK> w{};
        std::array<std::int8_t, kMaxCh * kMaxCh * kMaxK> wq{};
        std::array<float, kMaxCh> b{};
        float w_scale = 1, in_scale = 1;
    };

    // Returns an empty string on success, otherwise what went wrong.
    std::string load(const std::string& path) {
        std::FILE* f = std::fopen(path.c_str(), "rb");
        if (!f) return "cannot open " + path;
        std::string err = read(f);
        std::fclose(f);
        return err;
    }

    bool loaded() const { return count_ > 0; }
    int input_channels() const { return layers_[0].cin; }
    int layer_count() const { return count_; }

    // x: input_channels() x N, row-major.  logits: N values (positive = damaged).
    // Activations live in zero-padded rows (kPad zeros each side) so that the inner loop over positions has no
    // bounds test and the compiler can vectorise it.
    void forward(const float* x, float* logits) const {
        std::array<float, kMaxCh * kRow> a{}, b{};
        for (int c = 0; c < layers_[0].cin; ++c)
            for (int i = 0; i < N; ++i) a[static_cast<std::size_t>(c * kRow + kPad + i)] = x[c * N + i];
        for (int l = 0; l < count_; ++l) {
            const Layer& L = layers_[static_cast<std::size_t>(l)];
            const int pad = L.dil * (L.k / 2);
            const bool last = l == count_ - 1;
            for (int co = 0; co < L.cout; ++co) {
                float acc[N];
                for (int i = 0; i < N; ++i) acc[i] = L.b[static_cast<std::size_t>(co)];
                for (int ci = 0; ci < L.cin; ++ci)
                    for (int t = 0; t < L.k; ++t) {
                        const float w = L.w[static_cast<std::size_t>((co * L.cin + ci) * L.k + t)];
                        const float* in = a.data() + ci * kRow + kPad + t * L.dil - pad;
                        for (int i = 0; i < N; ++i) acc[i] += w * in[i];
                    }
                for (int i = 0; i < N; ++i) {
                    const float v = (L.relu && acc[i] < 0.f) ? 0.f : acc[i];
                    if (last)
                        logits[co * N + i] = v;
                    else
                        b[static_cast<std::size_t>(co * kRow + kPad + i)] = v;
                }
            }
            if (!last) a = b;
        }
    }

    // Same network in int8: int8 weights and activations, int32 accumulation, float rescale between layers.
    void forward_int8(const float* x, float* logits) const {
        std::array<std::int8_t, kMaxCh * kRow> qa{}, qb{};
        const Layer& first = layers_[0];
        for (int c = 0; c < first.cin; ++c)
            for (int i = 0; i < N; ++i) qa[static_cast<std::size_t>(c * kRow + kPad + i)] = quantize(x[c * N + i], first.in_scale);
        for (int l = 0; l < count_; ++l) {
            const Layer& L = layers_[static_cast<std::size_t>(l)];
            const bool last = l == count_ - 1;
            const float next_scale = last ? 1.f : layers_[static_cast<std::size_t>(l) + 1].in_scale;
            const float rescale = L.w_scale * L.in_scale;
            const int pad = L.dil * (L.k / 2);
            for (int co = 0; co < L.cout; ++co) {
                std::int32_t acc[N] = {};
                for (int ci = 0; ci < L.cin; ++ci)
                    for (int t = 0; t < L.k; ++t) {
                        const std::int32_t w = L.wq[static_cast<std::size_t>((co * L.cin + ci) * L.k + t)];
                        const std::int8_t* in = qa.data() + ci * kRow + kPad + t * L.dil - pad;
                        for (int i = 0; i < N; ++i) acc[i] += w * static_cast<std::int32_t>(in[i]);
                    }
                for (int i = 0; i < N; ++i) {
                    float v = static_cast<float>(acc[i]) * rescale + L.b[static_cast<std::size_t>(co)];
                    if (last) {
                        logits[co * N + i] = v;
                    } else {
                        if (L.relu && v < 0.f) v = 0.f;
                        qb[static_cast<std::size_t>(co * kRow + kPad + i)] = quantize(v, next_scale);
                    }
                }
            }
            if (!last) qa = qb;
        }
    }

    const Layer& layer(int l) const { return layers_[static_cast<std::size_t>(l)]; }

private:
    static std::int8_t quantize(float v, float scale) {
        const long q = std::lrintf(v / scale);
        return static_cast<std::int8_t>(std::max(-127L, std::min(127L, q)));
    }

    template <typename T>
    static bool rd(std::FILE* f, T* p, std::size_t n) {
        return std::fread(p, sizeof(T), n, f) == n;
    }

    std::string read(std::FILE* f) {
        char magic[8];
        std::int32_t n = 0;
        if (!rd(f, magic, 8) || std::string(magic, 8) != "GENN0001") return "not a GeoEdge model file";
        if (!rd(f, &n, 1) || n < 1 || n > kMaxLayers) return "bad layer count";
        // Read into a scratch copy, so a file that fails halfway leaves this object exactly as it was.
        std::array<Layer, kMaxLayers> scratch{};
        for (int l = 0; l < n; ++l) {
            Layer& L = scratch[static_cast<std::size_t>(l)];
            std::int32_t h[5];
            if (!rd(f, h, 5)) return "truncated model";
            L.cin = h[0], L.cout = h[1], L.k = h[2], L.dil = h[3], L.relu = h[4] != 0;
            if (L.cin < 1 || L.cin > kMaxCh || L.cout < 1 || L.cout > kMaxCh || L.k < 1 || L.k > kMaxK || L.k % 2 == 0 ||
                L.dil < 1 || static_cast<long long>(L.dil) * (L.k / 2) > kPad)  // 64-bit: dil comes from the file and may be huge
                return "layer shape outside what this build supports";
            if (l == 0 && L.cin > kMaxInputCh) return "first layer takes more input channels than a detector can supply";
            const std::size_t nw = static_cast<std::size_t>(L.cin * L.cout * L.k);
            float s[2];
            if (!rd(f, L.w.data(), nw) || !rd(f, L.b.data(), static_cast<std::size_t>(L.cout)) || !rd(f, s, 2)) return "truncated model";
            L.w_scale = s[0], L.in_scale = s[1];
            for (int i = 0; i < L.cout; ++i)
                if (!std::isfinite(L.b[static_cast<std::size_t>(i)])) return "non-finite bias";
            if (!(L.w_scale > 0.f) || !(L.in_scale > 0.f) || !std::isfinite(L.w_scale) || !std::isfinite(L.in_scale)) return "bad scale";
            for (std::size_t i = 0; i < nw; ++i) {
                if (!std::isfinite(L.w[i])) return "non-finite weight";
                L.wq[i] = quantize(L.w[i], L.w_scale);
            }
            if (l > 0 && L.cin != scratch[static_cast<std::size_t>(l) - 1].cout) return "layer widths do not chain";
        }
        if (scratch[static_cast<std::size_t>(n) - 1].cout != 1) return "last layer must have one output";
        layers_ = scratch;
        count_ = n;
        return {};
    }

    std::array<Layer, kMaxLayers> layers_{};
    int count_ = 0;
};

enum class NnInput { Curvature, Strain };

// Runs the network on each frame and pools its per-segment damage probability over time.
template <int N>
class LearnedDetector {
public:
    LearnedDetector(const SegNet<N>& net, NnInput kind, bool int8, double forgetting = 0.95)
        : net_(net), kind_(kind), int8_(int8), lambda_(static_cast<float>(forgetting)) {}

    void reset() {
        pool_ = {};
        weight_ = 0.f;
    }

    void update_curvature(const std::array<Vec3, N>& kappa) {
        for (int i = 0; i < N; ++i) {
            const Vec3& v = kappa[static_cast<std::size_t>(i)];
            x_[static_cast<std::size_t>(i)] = static_cast<float>(v.x) / kKappaScale;
            x_[static_cast<std::size_t>(N + i)] = static_cast<float>(v.y) / kKappaScale;
            x_[static_cast<std::size_t>(2 * N + i)] = static_cast<float>(v.z) / kKappaScale;
        }
        finish();
    }

    void update_strain(const std::array<Strain4, N>& eps) {
        for (int i = 0; i < N; ++i)
            for (int c = 0; c < kFibers; ++c)
                x_[static_cast<std::size_t>(c * N + i)] = static_cast<float>(eps[static_cast<std::size_t>(i)][static_cast<std::size_t>(c)]) / kStrainScale;
        finish();
    }

    // Largest smoothed pooled probability, ignoring the last three segments (as in ml/common.py).
    float score() const {
        float best = 0.f;
        for (int i = 0; i < N - 3; ++i) {
            float s = 0.f;
            for (int j = -2; j <= 2; ++j) {
                const int k = i + j;
                if (k >= 0 && k < N) s += pooled(k);
            }
            best = std::max(best, s / 5.f);
        }
        return best;
    }

    float probability(int k) const { return pooled(k); }

private:
    float pooled(int k) const { return weight_ > 0.f ? pool_[static_cast<std::size_t>(k)] / weight_ : 0.f; }

    void finish() {
        if (!net_.loaded()) return;  // no model: score stays 0 (indexing by input_channels() - 1 would be -1)
        const int cin = net_.input_channels();
        for (int i = 0; i < N; ++i) x_[static_cast<std::size_t>((cin - 1) * N + i)] = (static_cast<float>(i) + 0.5f) / N;
        std::array<float, N> logit{};
        if (int8_)
            net_.forward_int8(x_.data(), logit.data());
        else
            net_.forward(x_.data(), logit.data());
        weight_ = lambda_ * weight_ + 1.f;
        for (int i = 0; i < N; ++i)
            pool_[static_cast<std::size_t>(i)] =
                lambda_ * pool_[static_cast<std::size_t>(i)] + 1.f / (1.f + std::exp(-logit[static_cast<std::size_t>(i)]));
    }

    const SegNet<N>& net_;
    NnInput kind_;
    bool int8_;
    float lambda_;
    std::array<float, SegNet<N>::kMaxInputCh * N> x_{};
    std::array<float, N> pool_{};
    float weight_ = 0.f;
};

}  // namespace geoedge
