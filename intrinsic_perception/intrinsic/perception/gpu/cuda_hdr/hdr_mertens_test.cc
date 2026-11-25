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

// Differential test of the GPU Mertens exposure fusion against the OpenCV CPU
// implementation in hdr_utils. Backend-neutral: the GPU path is whatever
// --//bazel:gpu_backend selected (CUDA, or HIP via hipify at build time), so
// the same binary validates both. Inputs are deterministic synthetic exposure
// stacks; no image files are needed.

#include "intrinsic/perception/gpu/cuda_hdr/hdr_mertens.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "absl/status/statusor.h"
#include "gtest/gtest.h"
#include "intrinsic/perception/core/hdr_utils.h"
#include "intrinsic/perception/core/image.h"
#include "intrinsic/perception/core/image_traits.h"
#include "intrinsic/perception/gpu/cuda_utils/cuda_utils.h"

namespace intrinsic::perception {
namespace {

// Initial tolerances; calibrated against the CUDA (SCALE) build in Phase 1.
constexpr double kMaxAbsErrorLsb = 16.0;
constexpr double kMeanAbsErrorLsb = 2.0;

// Scene radiance in [0, 1]: a radial falloff with a fine checkerboard texture,
// so that every exposure has both saturated and underexposed regions.
float Radiance(int col, int row, int cols, int rows) {
  const float cx = 0.5f * cols, cy = 0.5f * rows;
  const float r = std::hypot((col - cx) / cx, (row - cy) / cy);
  const float checker = ((col / 7 + row / 7) % 2 == 0) ? 0.08f : -0.08f;
  return std::clamp(1.2f - r + checker, 0.0f, 1.0f);
}

template <typename ImageTraits>
Image<ImageTraits> Exposure(int cols, int rows, float gain) {
  using Scalar = typename ImageTraits::ScalarType;
  Image<ImageTraits> image(cols, rows);
  for (int row = 0; row < rows; ++row) {
    for (int col = 0; col < cols; ++col) {
      const float v =
          std::clamp(Radiance(col, row, cols, rows) * gain, 0.f, 1.f);
      if constexpr (ImageTraits::kNumChannels == 1) {
        image(col, row) = static_cast<Scalar>(std::lround(v * 255.0f));
      } else {
        // Mildly colored scene: per-channel gains keep saturation non-zero.
        image(col, row)[0] = static_cast<Scalar>(std::lround(v * 255.0f));
        image(col, row)[1] =
            static_cast<Scalar>(std::lround(v * 0.8f * 255.0f));
        image(col, row)[2] =
            static_cast<Scalar>(std::lround(v * 0.6f * 255.0f));
      }
    }
  }
  return image;
}

struct Metrics {
  double max_abs = 0.0;
  double mean_abs = 0.0;
};

template <typename ImageTraits>
Metrics Compare(const Image<ImageTraits>& a, const Image<ImageTraits>& b) {
  Metrics m;
  double sum = 0.0;
  int64_t n = 0;
  for (int row = 0; row < a.rows(); ++row) {
    for (int col = 0; col < a.cols(); ++col) {
      for (int c = 0; c < ImageTraits::kNumChannels; ++c) {
        double va, vb;
        if constexpr (ImageTraits::kNumChannels == 1) {
          va = a(col, row);
          vb = b(col, row);
        } else {
          va = a(col, row)[c];
          vb = b(col, row)[c];
        }
        const double d = std::abs(va - vb);
        m.max_abs = std::max(m.max_abs, d);
        sum += d;
        ++n;
      }
    }
  }
  m.mean_abs = n ? sum / n : 0.0;
  return m;
}

template <typename ImageTraits>
void RunDifferential(const char* name, int cols, int rows) {
  if (!GpuIsAvailable()) GTEST_SKIP() << "no GPU available";

  const std::vector<Image<ImageTraits>> exposures = {
      Exposure<ImageTraits>(cols, rows, 0.5f),
      Exposure<ImageTraits>(cols, rows, 1.0f),
      Exposure<ImageTraits>(cols, rows, 2.0f),
  };
  std::vector<const Image<ImageTraits>*> ldr;
  for (const auto& e : exposures) ldr.push_back(&e);

  // Same parameters hdr_utils::LdrToHdr uses on the GPU path.
  const HdrMertensParams params = {.contrast_exponent = 1.0f,
                                   .saturation_exponent = 1.0f,
                                   .well_exposedness_exponent = 1.0f};

  absl::StatusOr<Image<ImageTraits>> cpu = ComputeHdrMertensCpu(ldr);
  ASSERT_TRUE(cpu.ok()) << cpu.status();

  // Warm-up, then timed runs. The GPU functions synchronise internally, so
  // wall-clock time is what the camera service pays per call.
  absl::StatusOr<Image<ImageTraits>> gpu =
      ComputeHdrMertens(ldr, params, /*use_float_precision=*/true);
  ASSERT_TRUE(gpu.ok()) << gpu.status();
  constexpr int kRuns = 5;
  const auto t0 = std::chrono::steady_clock::now();
  for (int i = 0; i < kRuns; ++i) {
    gpu = ComputeHdrMertens(ldr, params, /*use_float_precision=*/true);
    ASSERT_TRUE(gpu.ok()) << gpu.status();
  }
  const double ms = std::chrono::duration<double, std::milli>(
                        std::chrono::steady_clock::now() - t0)
                        .count() /
                    kRuns;

  const Metrics m = Compare(*gpu, *cpu);
  // One machine-readable line per case for the HIP-versus-CUDA comparison.
  std::printf(
      "HDR_METRICS {\"case\":\"%s\",\"cols\":%d,\"rows\":%d,"
      "\"max_abs\":%.3f,\"mean_abs\":%.4f,\"gpu_ms\":%.3f,"
      "\"megapixels_per_s\":%.1f}\n",
      name, cols, rows, m.max_abs, m.mean_abs, ms, cols * rows / ms / 1e3);
  EXPECT_LE(m.max_abs, kMaxAbsErrorLsb) << name;
  EXPECT_LE(m.mean_abs, kMeanAbsErrorLsb) << name;
}

TEST(HdrMertensDifferential, Gray8uVga) {
  RunDifferential<Gray8u>("gray8u_640x480", 640, 480);
}

TEST(HdrMertensDifferential, Rgb8uVga) {
  RunDifferential<Rgb8u>("rgb8u_640x480", 640, 480);
}

TEST(HdrMertensDifferential, Rgb8uOddSize) {
  RunDifferential<Rgb8u>("rgb8u_17x13", 17, 13);
}

TEST(HdrMertensDifferential, Rgb8uFullHd) {
  RunDifferential<Rgb8u>("rgb8u_1920x1200", 1920, 1200);
}

}  // namespace
}  // namespace intrinsic::perception
