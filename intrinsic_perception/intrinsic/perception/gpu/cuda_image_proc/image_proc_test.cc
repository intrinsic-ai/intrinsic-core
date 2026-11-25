// Copyright 2026 Intrinsic Innovation LLC
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     https://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

// Differential tests of the pixelwise, resize, smoothing, and pyramid GPU
// kernels against exact host references of their documented semantics.
// Backend-neutral: the GPU path is whatever --//bazel:gpu_backend selected, so
// the same binary validates the CUDA build (via SCALE on AMD) and the HIP port.
// Inputs are deterministic synthetic images; sizes cover odd dimensions and
// the kernels' block boundaries (32 for pixelwise/resize, 12 for smoothing).

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <ostream>
#include <type_traits>
#include <vector>

#include "absl/status/statusor.h"
#include "gtest/gtest.h"
#include "intrinsic/perception/core/dimensions.h"
#include "intrinsic/perception/core/image.h"
#include "intrinsic/perception/core/image_traits.h"
#include "intrinsic/perception/gpu/cuda_image_proc/border_extrapolation.h"
#include "intrinsic/perception/gpu/cuda_image_proc/pixelwise.h"
#include "intrinsic/perception/gpu/cuda_image_proc/pyramid.h"
#include "intrinsic/perception/gpu/cuda_image_proc/resize.h"
#include "intrinsic/perception/gpu/cuda_image_proc/smooth.h"
#include "intrinsic/perception/gpu/cuda_utils/cuda_image.h"
#include "intrinsic/perception/gpu/cuda_utils/cuda_image_utils.h"
#include "intrinsic/perception/gpu/cuda_utils/cuda_utils.h"

namespace intrinsic::perception {
namespace {

// Scalar-or-vector pixel access.
template <typename ImageTraits>
typename ImageTraits::ScalarType At(const Image<ImageTraits>& image, int col,
                                    int row, int c) {
  if constexpr (std::is_arithmetic_v<typename ImageTraits::PixelType>) {
    return image(col, row);
  } else {
    return image(col, row)[c];
  }
}

template <typename ImageTraits>
void Set(Image<ImageTraits>& image, int col, int row, int c,
         typename ImageTraits::ScalarType v) {
  if constexpr (std::is_arithmetic_v<typename ImageTraits::PixelType>) {
    image(col, row) = v;
  } else {
    image(col, row)[c] = v;
  }
}

// Deterministic synthetic content: gradient plus checkerboard plus a
// pseudo-random term, scaled to the trait's range.
template <typename ImageTraits>
Image<ImageTraits> Synthetic(int cols, int rows, uint32_t seed = 1) {
  using Scalar = typename ImageTraits::ScalarType;
  Image<ImageTraits> image(cols, rows);
  uint32_t state = seed;
  for (int row = 0; row < rows; ++row) {
    for (int col = 0; col < cols; ++col) {
      for (int c = 0; c < ImageTraits::kNumChannels; ++c) {
        state = state * 1664525u + 1013904223u;
        const float noise = (state >> 8) / 16777216.0f;  // [0, 1)
        const float grad = (col + 2.0f * row) / (cols + 2.0f * rows);
        const float checker = ((col / 7 + row / 5) % 2) ? 0.15f : -0.15f;
        const float v = std::clamp(
            0.5f * grad + 0.35f * noise + checker + 0.1f * c, 0.0f, 1.0f);
        if constexpr (std::is_floating_point_v<Scalar>) {
          Set(image, col, row, c, v);
        } else {
          Set(image, col, row, c, static_cast<Scalar>(std::lround(v * 255.0f)));
        }
      }
    }
  }
  return image;
}

struct Metrics {
  double max_abs = 0.0;
  double mean_abs = 0.0;
  // Location and values of the largest difference, for diagnostics.
  int at_col = -1, at_row = -1, at_channel = -1;
  double value_a = 0.0, value_b = 0.0;
};

std::ostream& operator<<(std::ostream& os, const Metrics& m) {
  return os << "max_abs=" << m.max_abs << " mean_abs=" << m.mean_abs << " at ("
            << m.at_col << "," << m.at_row << ")[" << m.at_channel
            << "] gpu=" << m.value_a << " ref=" << m.value_b;
}

template <typename ImageTraits>
Metrics Compare(const Image<ImageTraits>& a, const Image<ImageTraits>& b) {
  EXPECT_EQ(a.cols(), b.cols());
  EXPECT_EQ(a.rows(), b.rows());
  Metrics m;
  double sum = 0.0;
  int64_t n = 0;
  for (int row = 0; row < a.rows(); ++row) {
    for (int col = 0; col < a.cols(); ++col) {
      for (int c = 0; c < ImageTraits::kNumChannels; ++c) {
        const double va = At(a, col, row, c), vb = At(b, col, row, c);
        const double d = std::abs(va - vb);
        if (d > m.max_abs) {
          m.max_abs = d;
          m.at_col = col, m.at_row = row, m.at_channel = c;
          m.value_a = va, m.value_b = vb;
        }
        sum += d;
        ++n;
      }
    }
  }
  m.mean_abs = n ? sum / n : 0.0;
  return m;
}

// Runs `fn` once for warm-up and `runs` times timed; returns ms per call.
template <typename Fn>
double TimeMs(Fn fn, int runs = 5) {
  fn();
  const auto t0 = std::chrono::steady_clock::now();
  for (int i = 0; i < runs; ++i) fn();
  return std::chrono::duration<double, std::milli>(
             std::chrono::steady_clock::now() - t0)
             .count() /
         runs;
}

void Report(const char* kernel, const char* dtype, int cols, int rows,
            const Metrics& m, double ms) {
  std::printf(
      "KERNEL_METRICS {\"kernel\":\"%s\",\"dtype\":\"%s\",\"cols\":%d,"
      "\"rows\":%d,\"max_abs\":%.6g,\"mean_abs\":%.6g,\"gpu_ms\":%.3f}\n",
      kernel, dtype, cols, rows, m.max_abs, m.mean_abs, ms);
}

// ---- Host references of the kernels' documented semantics -----------------

// Border index as in GetExtrapolatedPixelIndex; -1 means constant zero.
int BorderIndex(int i, int size, BorderType border) {
  if (i >= 0 && i < size) return i;
  if (border == BorderType::kBorderReflect101) {
    if (size == 1) return 0;
    do {
      i = (i < 0) ? -i : size - 1 - (i - size) - 1;
    } while (i < 0 || i >= size);
    return i;
  }
  return -1;
}

constexpr float kGauss[5] = {0.0625f, 0.25f, 0.375f, 0.25f, 0.0625f};

// Separable 5x5 Gaussian in float, rows then columns, times `scale`;
// integral outputs clamp then truncate, as the kernels do.
template <typename ImageTraits>
Image<ImageTraits> RefSmooth(const Image<ImageTraits>& in, BorderType border,
                             float scale) {
  using Scalar = typename ImageTraits::ScalarType;
  const int cols = in.cols(), rows = in.rows();
  constexpr int kC = ImageTraits::kNumChannels;
  std::vector<float> tmp(static_cast<size_t>(cols) * rows * kC, 0.0f);
  for (int row = 0; row < rows; ++row) {
    for (int col = 0; col < cols; ++col) {
      for (int c = 0; c < kC; ++c) {
        float sum = 0.0f;
        for (int j = 0; j < 5; ++j) {
          const int sc = BorderIndex(col - 2 + j, cols, border);
          if (sc >= 0)
            sum += kGauss[j] * static_cast<float>(At(in, sc, row, c));
        }
        tmp[(static_cast<size_t>(row) * cols + col) * kC + c] = sum;
      }
    }
  }
  Image<ImageTraits> out(cols, rows);
  for (int row = 0; row < rows; ++row) {
    for (int col = 0; col < cols; ++col) {
      for (int c = 0; c < kC; ++c) {
        float sum = 0.0f;
        for (int j = 0; j < 5; ++j) {
          const int sr = BorderIndex(row - 2 + j, rows, border);
          if (sr >= 0)
            sum += kGauss[j] *
                   tmp[(static_cast<size_t>(sr) * cols + col) * kC + c];
        }
        // The plain kernel casts without clamping; inputs are chosen so
        // integral results stay in range.
        Set(out, col, row, c, static_cast<Scalar>(scale * sum));
      }
    }
  }
  return out;
}

template <typename ImageTraits>
Image<ImageTraits> RefDownsample2x2(const Image<ImageTraits>& in) {
  Image<ImageTraits> out((in.cols() + 1) / 2, (in.rows() + 1) / 2);
  for (int row = 0; row < out.rows(); ++row)
    for (int col = 0; col < out.cols(); ++col)
      for (int c = 0; c < ImageTraits::kNumChannels; ++c)
        Set(out, col, row, c, At(in, 2 * col, 2 * row, c));
  return out;
}

template <typename ImageTraits>
Image<ImageTraits> RefUpsample2x2(const Image<ImageTraits>& in, Dimensions up) {
  Image<ImageTraits> out(up.cols, up.rows);
  for (int row = 0; row < up.rows; ++row)
    for (int col = 0; col < up.cols; ++col)
      for (int c = 0; c < ImageTraits::kNumChannels; ++c) {
        const bool even = (col % 2 == 0) && (row % 2 == 0);
        const bool inside = col / 2 < in.cols() && row / 2 < in.rows();
        Set(out, col, row, c,
            (even && inside) ? At(in, col / 2, row / 2, c)
                             : typename ImageTraits::ScalarType(0));
      }
  return out;
}

// ---- Helpers around the GPU API ------------------------------------------

template <typename ImageTraits>
Image<ImageTraits> Download(absl::StatusOr<CudaImage<ImageTraits>> result) {
  EXPECT_TRUE(result.ok()) << result.status();
  absl::StatusOr<Image<ImageTraits>> host = FromCudaImage(*result);
  EXPECT_TRUE(host.ok()) << host.status();
  return *host;
}

template <typename ImageTraits>
CudaImage<ImageTraits> Upload(const Image<ImageTraits>& image) {
  absl::StatusOr<CudaImage<ImageTraits>> gpu = ToCudaImage(image);
  EXPECT_TRUE(gpu.ok()) << gpu.status();
  return std::move(*gpu);
}

constexpr double kFloatTol = 1e-4;  // separable float sums, summation order
const std::vector<Dimensions> kSizes = {
    {2, 2}, {17, 13}, {32, 32}, {33, 31}, {640, 480}};

// ---- Tests -----------------------------------------------------------------

class GpuKernels : public ::testing::Test {
 protected:
  void SetUp() override {
    if (!GpuIsAvailable()) GTEST_SKIP() << "no GPU available";
  }
};

TEST_F(GpuKernels, CastRoundClampAddSubtract) {
  for (const Dimensions& d : kSizes) {
    const Image<Gray8u> g8 = Synthetic<Gray8u>(d.cols, d.rows);
    const Image<Gray8u> g8b = Synthetic<Gray8u>(d.cols, d.rows, 7);
    // Cast uint8 -> float is exact.
    Image<Generic32f> f = Download(Cast<Generic32f>(Upload(g8)));
    Image<Generic32f> ref_f(d.cols, d.rows);
    for (int r = 0; r < d.rows; ++r)
      for (int c = 0; c < d.cols; ++c)
        Set(ref_f, c, r, 0, float(At(g8, c, r, 0)));
    EXPECT_EQ(Compare(f, ref_f).max_abs, 0.0) << d.cols << "x" << d.rows;
    // Clamp in place.
    CudaImage<Generic32f> fc = Upload(ref_f);
    ASSERT_TRUE(Clamp(fc, 40.0f, 200.0f).ok());
    Image<Generic32f> clamped =
        Download(absl::StatusOr<CudaImage<Generic32f>>(std::move(fc)));
    for (int r = 0; r < d.rows; ++r)
      for (int c = 0; c < d.cols; ++c)
        ASSERT_EQ(At(clamped, c, r, 0),
                  std::clamp(float(At(g8, c, r, 0)), 40.0f, 200.0f));
    // RoundThenCast float -> uint8 after a half-integer offset.
    Image<Generic32f> half(d.cols, d.rows);
    for (int r = 0; r < d.rows; ++r)
      for (int c = 0; c < d.cols; ++c)
        Set(half, c, r, 0, std::min(254.4f, At(g8, c, r, 0) + 0.4f));
    Image<Gray8u> rounded = Download(RoundThenCast<Gray8u>(Upload(half)));
    for (int r = 0; r < d.rows; ++r)
      for (int c = 0; c < d.cols; ++c)
        ASSERT_EQ(At(rounded, c, r, 0),
                  static_cast<uint8_t>(std::round(At(half, c, r, 0))));
    // Add (float) and Subtract (uint8 -> int16) are exact.
    Image<Generic32f> sum =
        Download(Add<Generic32f>(Upload(ref_f), Upload(ref_f)));
    for (int r = 0; r < d.rows; ++r)
      for (int c = 0; c < d.cols; ++c)
        ASSERT_EQ(At(sum, c, r, 0), 2.0f * At(ref_f, c, r, 0));
    Image<Generic16i> diff =
        Download(Subtract<Generic16i>(Upload(g8), Upload(g8b)));
    for (int r = 0; r < d.rows; ++r)
      for (int c = 0; c < d.cols; ++c)
        ASSERT_EQ(At(diff, c, r, 0),
                  int16_t(int(At(g8, c, r, 0)) - int(At(g8b, c, r, 0))));
  }
}

template <typename ImageTraits>
void ResizeCase(const char* dtype) {
  for (const Dimensions& d : kSizes) {
    const Image<ImageTraits> in = Synthetic<ImageTraits>(d.cols, d.rows);
    const CudaImage<ImageTraits> gpu_in = Upload(in);
    const Metrics down =
        Compare(Download(Downsample2x2(gpu_in)), RefDownsample2x2(in));
    EXPECT_EQ(down.max_abs, 0.0)
        << "Downsample2x2 " << dtype << " " << d.cols << "x" << d.rows;
    const Dimensions up(2 * d.cols, 2 * d.rows);
    const Metrics upm =
        Compare(Download(Upsample2x2(gpu_in, up)), RefUpsample2x2(in, up));
    EXPECT_EQ(upm.max_abs, 0.0)
        << "Upsample2x2 " << dtype << " " << d.cols << "x" << d.rows;
    if (d.cols == 640) {
      Report("Downsample2x2", dtype, d.cols, d.rows, down,
             TimeMs([&] { Downsample2x2(gpu_in).IgnoreError(); }));
      Report("Upsample2x2", dtype, d.cols, d.rows, upm,
             TimeMs([&] { Upsample2x2(gpu_in, up).IgnoreError(); }));
    }
  }
}

TEST_F(GpuKernels, ResizeGray8u) { ResizeCase<Gray8u>("gray8u"); }
TEST_F(GpuKernels, ResizeRgb8u) { ResizeCase<Rgb8u>("rgb8u"); }
TEST_F(GpuKernels, ResizeGray32f) { ResizeCase<Gray32f>("gray32f"); }

// The plain smoothing kernel casts `sum_weight * sum` to the scalar type
// without clamping; for integral images the x4 scale is therefore only
// defined on zero-interleaved (2x2 upsampled) input, its documented use.
template <typename ImageTraits>
Image<ImageTraits> SmoothInput(const Dimensions& d, float scale) {
  if constexpr (std::is_integral_v<typename ImageTraits::ScalarType>) {
    if (scale > 1.0f) {
      return RefUpsample2x2(
          Synthetic<ImageTraits>((d.cols + 1) / 2, (d.rows + 1) / 2), d);
    }
  }
  return Synthetic<ImageTraits>(d.cols, d.rows);
}

template <typename ImageTraits>
void SmoothCase(const char* dtype, double tol) {
  for (const Dimensions& d : kSizes) {
    for (BorderType border :
         {BorderType::kBorderConstantZero, BorderType::kBorderReflect101}) {
      for (float scale : {1.0f, 4.0f}) {
        const Image<ImageTraits> in = SmoothInput<ImageTraits>(d, scale);
        const CudaImage<ImageTraits> gpu_in = Upload(in);
        const Metrics m =
            Compare(Download(SmoothImageWithGaussian5x5(gpu_in, border, scale)),
                    RefSmooth(in, border, scale));
        EXPECT_LE(m.max_abs, tol)
            << "Smooth5x5 " << dtype << " " << d.cols << "x" << d.rows
            << " border=" << int(border) << " scale=" << scale << " " << m;
        if (d.cols == 640 && scale == 1.0f &&
            border == BorderType::kBorderReflect101) {
          Report(
              "SmoothGaussian5x5", dtype, d.cols, d.rows, m, TimeMs([&] {
                SmoothImageWithGaussian5x5(gpu_in, border, scale).IgnoreError();
              }));
        }
      }
    }
  }
}

TEST_F(GpuKernels, SmoothGray8u) { SmoothCase<Gray8u>("gray8u", 1.0); }
TEST_F(GpuKernels, SmoothRgb8u) { SmoothCase<Rgb8u>("rgb8u", 1.0); }
TEST_F(GpuKernels, SmoothGray32f) { SmoothCase<Gray32f>("gray32f", kFloatTol); }

// Fused pyramid steps must equal the composition of the separate kernels.
template <typename ImageTraits>
void PyramidCase(const char* dtype, double tol) {
  for (const Dimensions& d : kSizes) {
    if (d.cols < 2 || d.rows < 2) continue;
    const Image<ImageTraits> in = Synthetic<ImageTraits>(d.cols, d.rows);
    const CudaImage<ImageTraits> gpu_in = Upload(in);
    const BorderType border = BorderType::kBorderReflect101;
    const Image<ImageTraits> fused_down = Download(PyrDown(gpu_in, border));
    const Image<ImageTraits> ref_down =
        RefDownsample2x2(RefSmooth(in, border, 1.0f));
    const Metrics md = Compare(fused_down, ref_down);
    EXPECT_LE(md.max_abs, tol)
        << "PyrDown " << dtype << " " << d.cols << "x" << d.rows;
    const Dimensions up(2 * fused_down.cols(), 2 * fused_down.rows());
    const Image<ImageTraits> fused_up =
        Download(PyrUp(Upload(fused_down), up, border));
    const Image<ImageTraits> ref_up =
        RefSmooth(RefUpsample2x2(fused_down, up), border, 4.0f);
    const Metrics mu = Compare(fused_up, ref_up);
    EXPECT_LE(mu.max_abs, tol)
        << "PyrUp " << dtype << " " << d.cols << "x" << d.rows;
    if (d.cols == 640) {
      Report("PyrDown", dtype, d.cols, d.rows, md,
             TimeMs([&] { PyrDown(gpu_in, border).IgnoreError(); }));
      const CudaImage<ImageTraits> gpu_small = Upload(fused_down);
      Report("PyrUp", dtype, d.cols, d.rows, mu,
             TimeMs([&] { PyrUp(gpu_small, up, border).IgnoreError(); }));
    }
  }
}

TEST_F(GpuKernels, PyramidGray8u) { PyramidCase<Gray8u>("gray8u", 1.0); }
TEST_F(GpuKernels, PyramidRgb8u) { PyramidCase<Rgb8u>("rgb8u", 1.0); }
TEST_F(GpuKernels, PyramidGray32f) {
  PyramidCase<Gray32f>("gray32f", kFloatTol);
}

}  // namespace
}  // namespace intrinsic::perception
