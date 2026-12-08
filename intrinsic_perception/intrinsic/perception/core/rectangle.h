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

#ifndef INTRINSIC_PERCEPTION_CORE_RECTANGLE_H_
#define INTRINSIC_PERCEPTION_CORE_RECTANGLE_H_

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <istream>
#include <limits>
#include <ostream>
#include <sstream>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "absl/base/attributes.h"
#include "absl/log/absl_check.h"
#include "intrinsic/perception/core/coordinate.h"
#include "intrinsic/perception/core/dimensions.h"
#include "intrinsic/perception/core/eigen_types.h"

namespace intrinsic {
namespace perception {

// Region of interest within an image. Specified by a point and a
// dimension. The point itself is included in the region of interest.
// The point made up by the origin point and the shape is not included
// in the region of interest.
struct Rectangle {
  Rectangle() : origin(0, 0), dimensions(0, 0) {}
  Rectangle(int32_t col, int32_t row, int32_t width, int32_t height)
      : origin(col, row), dimensions(width, height) {}

  // Constructs a rectangle from two extremal points (top-left and bottom-right)
  // which are both included in the resulting rectangle.
  Rectangle(const Coordinate& top_left, const Coordinate& bottom_right)
      : origin(top_left),
        dimensions(bottom_right.col - top_left.col + 1,
                   bottom_right.row - top_left.row + 1) {
    ABSL_CHECK(top_left.col <= bottom_right.col)
        << "Wrong input coordinates. The top left col " << top_left.col << " < "
        << bottom_right.col << ".";
    ABSL_CHECK(top_left.row <= bottom_right.row)
        << "Wrong input coordinates. The top left row " << top_left.row << " < "
        << bottom_right.row << ".";
  }

  // Constructs a rectangle at the given position of the specified size.
  Rectangle(const Coordinate& origin, const Dimensions& dimensions)
      : origin(origin), dimensions(dimensions) {}

  // Constructs a rectangle located at the origin with the user specified size.
  explicit Rectangle(const Dimensions& dimensions)
      : origin(0, 0), dimensions(dimensions) {}

  [[nodiscard]] ABSL_DEPRECATED("Use origin or ColBegin()/RowBegin() instead.")
      Coordinate TopLeft() const {
    return origin;
  }

  // Returns the inclusive bottom-right coordinate.
  [[nodiscard]] ABSL_DEPRECATED(
      "Use ColEnd()/RowEnd() (half-open int64_t bounds) instead; "
      "BottomRight() uses inclusive int32_t arithmetic and can overflow.")
      Coordinate BottomRight() const {
    return {origin.col + dimensions.cols - 1, origin.row + dimensions.rows - 1};
  }

  // Half-open 64-bit bounds [ColBegin, ColEnd) x [RowBegin, RowEnd).
  // Prefer these over BottomRight(), which computes inclusive 32-bit
  // coordinates and can overflow int32_t when `origin + dimensions >
  // INT32_MAX`.
  [[nodiscard]] int64_t ColBegin() const { return origin.col; }
  [[nodiscard]] int64_t RowBegin() const { return origin.row; }
  [[nodiscard]] int64_t ColEnd() const {
    return static_cast<int64_t>(origin.col) + dimensions.cols;
  }
  [[nodiscard]] int64_t RowEnd() const {
    return static_cast<int64_t>(origin.row) + dimensions.rows;
  }

  // Returns true, if the rectangle is empty.
  bool Empty() const { return dimensions.cols == 0 || dimensions.rows == 0; }

  // Returns the area of an rectangle.
  int32_t area() const { return dimensions.cols * dimensions.rows; }

  static Rectangle Invalid() { return Rectangle(); }

  // Returns true if either of the rectangle's dimensions is non-positive.
  // TODO(hinterst): Why is this func static and not a free function?
  static bool IsInvalid(const Rectangle& r) {
    return r.dimensions.cols <= 0 || r.dimensions.rows <= 0;
  }

  // Returns true, if both of the rectangle's dimensions are positive.
  // TODO(hinterst): Why is this func static and not a free function?
  static bool IsValid(const Rectangle& r) { return !IsInvalid(r); }

  // origin of region of interest
  Coordinate origin;
  // shape of region of interests
  Dimensions dimensions;
};

inline bool operator==(const Rectangle& lhs, const Rectangle& rhs) {
  return lhs.origin == rhs.origin && lhs.dimensions == rhs.dimensions;
}

inline bool operator!=(const Rectangle& lhs, const Rectangle& rhs) {
  return !(lhs == rhs);
}

// Returns the minimal rectangle which contains all passed floating point
// pixels. If an empty range is passed, the returned rectangle is empty.
template <int Options>
Rectangle CreateBoundingRectangle(
    const std::vector<Eigen::Matrix<float, 2, 1, Options>>& float_pixels) {
  if (float_pixels.empty()) return {};
  Vector2f min = float_pixels.front();
  Vector2f max = float_pixels.front();
  for (size_t i = 1; i < float_pixels.size(); ++i) {
    min = min.cwiseMin(float_pixels[i]);
    max = max.cwiseMax(float_pixels[i]);
  }
  const Coordinate mini(std::floor(min[0]), std::floor(min[1]));
  const Coordinate maxi(std::ceil(max[0]), std::ceil(max[1]));
  return Rectangle{mini, maxi};
}

template <int Options>
Rectangle CreateBoundingRectangle(
    const std::initializer_list<Eigen::Matrix<float, 2, 1, Options>>&
        float_pixels) {
  auto float_pixel_iter = float_pixels.begin();
  Vector2f min = *float_pixel_iter;
  Vector2f max = *float_pixel_iter;
  for (++float_pixel_iter; float_pixel_iter != float_pixels.end();
       ++float_pixel_iter) {
    min = min.cwiseMin(*float_pixel_iter);
    max = max.cwiseMax(*float_pixel_iter);
  }
  const Coordinate mini(std::floor(min[0]), std::floor(min[1]));
  const Coordinate maxi(std::ceil(max[0]), std::ceil(max[1]));
  return Rectangle{mini, maxi};
}

// Checks if a point is inside the region of interest rectangle.
template <typename ColT, typename RowT>
[[nodiscard]] inline bool IsInBounds(const Rectangle& r, ColT col, RowT row) {
  static_assert(std::is_arithmetic_v<ColT> && std::is_arithmetic_v<RowT>,
                "col and row must be arithmetic types.");
  if (Rectangle::IsInvalid(r)) return false;
  const auto in_axis = [](auto val, int64_t begin, int64_t end) {
    if constexpr (std::is_floating_point_v<decltype(val)>) {
      return val >= begin && val < end;
    } else {
      return std::cmp_greater_equal(val, begin) && std::cmp_less(val, end);
    }
  };
  return in_axis(col, r.ColBegin(), r.ColEnd()) &&
         in_axis(row, r.RowBegin(), r.RowEnd());
}

// Checks if a point is inside the region of interest rectangle.
inline bool IsInBounds(const Rectangle& r, const Coordinate& point) {
  return IsInBounds(r, point.col, point.row);
}

// Checks if a point is inside the region of interest rectangle.
inline bool IsInBounds(const Rectangle& r, const Vector2f& point) {
  return IsInBounds(r, point[0], point[1]);
}

// Returns true, if the first rectangle contains the second.
inline bool Contains(const Rectangle& a, const Rectangle& b) {
  if (Rectangle::IsInvalid(a) || Rectangle::IsInvalid(b)) return false;
  return a.ColBegin() <= b.ColBegin() && b.ColEnd() <= a.ColEnd() &&
         a.RowBegin() <= b.RowBegin() && b.RowEnd() <= a.RowEnd();
}

template <typename T, int Options>
bool Contains(const Rectangle& r,
              const Eigen::Matrix<T, 2, 1, Options>& point) {
  return IsInBounds(r, point[0], point[1]);
}

// Returns true, if the two rectangles intersect.
inline bool Intersect(const Rectangle& a, const Rectangle& b) {
  if (Rectangle::IsInvalid(a) || Rectangle::IsInvalid(b)) return false;
  return a.ColBegin() < b.ColEnd() && b.ColBegin() < a.ColEnd() &&
         a.RowBegin() < b.RowEnd() && b.RowBegin() < a.RowEnd();
}

// Returns the union of the two rectangles.
inline Rectangle Union(const Rectangle& a, const Rectangle& b) {
  if (Rectangle::IsInvalid(a)) {
    if (Rectangle::IsInvalid(b)) return {};
    return b;
  }
  if (Rectangle::IsInvalid(b)) return a;
  const int64_t left = std::min(a.ColBegin(), b.ColBegin());
  const int64_t top = std::min(a.RowBegin(), b.RowBegin());
  const int64_t right = std::max(a.ColEnd(), b.ColEnd());
  const int64_t bottom = std::max(a.RowEnd(), b.RowEnd());
  const int64_t width = right - left;
  const int64_t height = bottom - top;
  ABSL_CHECK_LE(width,
                static_cast<int64_t>(std::numeric_limits<int32_t>::max()));
  ABSL_CHECK_LE(height,
                static_cast<int64_t>(std::numeric_limits<int32_t>::max()));
  return {static_cast<int32_t>(left), static_cast<int32_t>(top),
          static_cast<int32_t>(width), static_cast<int32_t>(height)};
}

// Returns the intersection of the two rectangles.
inline Rectangle Intersected(const Rectangle& a, const Rectangle& b) {
  if (!Intersect(a, b)) return {};
  const int64_t left = std::max(a.ColBegin(), b.ColBegin());
  const int64_t top = std::max(a.RowBegin(), b.RowBegin());
  const int64_t right = std::min(a.ColEnd(), b.ColEnd());
  const int64_t bottom = std::min(a.RowEnd(), b.RowEnd());
  return {static_cast<int32_t>(left), static_cast<int32_t>(top),
          static_cast<int32_t>(right - left),
          static_cast<int32_t>(bottom - top)};
}

// Returns the intersection over union of the two rectangles.
inline float IntersectionOverUnion(const Rectangle& a, const Rectangle& b) {
  const auto intersection_rectangle = Intersected(a, b);
  const float intersection_area = intersection_rectangle.area();
  if ((a.area() + b.area() - intersection_area) > 0.0f)
    return intersection_area / (a.area() + b.area() - intersection_area);
  else
    return 0.0f;
}

inline Rectangle Padding(const Rectangle& roi, int padding) {
  return Rectangle(roi.origin.col - padding, roi.origin.row - padding,
                   roi.dimensions.cols + padding * 2,
                   roi.dimensions.rows + padding * 2);
}

inline std::ostream& operator<<(std::ostream& os, const Rectangle& rect) {
  os << "(" << rect.origin.col << ", " << rect.origin.row << ", ";
  os << rect.dimensions.cols << ", " << rect.dimensions.rows << ")";
  return os;
}

inline std::istream& operator>>(std::istream& is, Rectangle& rect) {
  char ch;
  std::string line;
  std::getline(is, line, ')');
  ABSL_CHECK(!is.fail() && !is.eof() && !is.bad())
      << "Could not properly read a rectangle from istream.";
  std::stringstream linestream;
  linestream << line;
  linestream >> ch >> rect.origin.col >> ch >> rect.origin.row >> ch >>
      rect.dimensions.cols >> ch >> rect.dimensions.rows;
  return is;
}

}  // namespace perception
}  // namespace intrinsic

#endif  // INTRINSIC_PERCEPTION_CORE_RECTANGLE_H_
