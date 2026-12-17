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

#ifndef INTRINSIC_MATH_SIGNALS_PLANCK_TAPER_WINDOW_H_
#define INTRINSIC_MATH_SIGNALS_PLANCK_TAPER_WINDOW_H_

#include <cmath>

namespace intrinsic {

// The "Planck-taper" function is a window function which is exactly
// zero outside of a compact region defined by its 'width', exactly one over an
// interval within that region, and varies smoothly and monotonically between
// those limits. The amount of tapering is controlled by the non-negative
// parameter 'eps', with smaller values giving sharper transitions.
// It used as a window function in signal processing. For any
// input parameter 'x' it returns a double between zero and one. See also
// https://en.wikipedia.org/wiki/Window_function#Planck-taper_window
double EvaluatePlanckTaperWindow(double x, double eps, double width);

}  // namespace intrinsic

#endif  // INTRINSIC_MATH_SIGNALS_PLANCK_TAPER_WINDOW_H_
