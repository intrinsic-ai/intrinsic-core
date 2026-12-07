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

#ifndef INTRINSIC_STATS_OPENCENSUS_INTERNAL_H_
#define INTRINSIC_STATS_OPENCENSUS_INTERNAL_H_

#include <memory>
#include <string>
#include <string_view>

#include "absl/flags/declare.h"
#include "absl/status/status.h"
#include "opentelemetry/common/key_value_iterable.h"
#include "opentelemetry/sdk/trace/sampler.h"
#include "opentelemetry/trace/span_context.h"
#include "opentelemetry/trace/span_context_kv_iterable.h"
#include "opentelemetry/trace/span_metadata.h"
#include "opentelemetry/trace/trace_id.h"

// Exposed for testing.
ABSL_DECLARE_FLAG(int, opencensus_metrics_port);

namespace intrinsic {
namespace internal {

class InPlaceSampler : public opentelemetry::sdk::trace::Sampler {
 public:
  explicit InPlaceSampler(
      std::shared_ptr<opentelemetry::sdk::trace::Sampler> default_sampler);

  opentelemetry::sdk::trace::SamplingResult ShouldSample(
      const opentelemetry::trace::SpanContext& parent_context,
      opentelemetry::trace::TraceId trace_id, std::string_view name,
      opentelemetry::trace::SpanKind span_kind,
      const opentelemetry::common::KeyValueIterable& attributes,
      const opentelemetry::trace::SpanContextKeyValueIterable& links) noexcept
      override;

  std::string_view GetDescription() const noexcept override;

 private:
  const std::shared_ptr<opentelemetry::sdk::trace::Sampler> default_sampler_;
  const std::string description_;
};

// Registers the global gRPC OpenTelemetry plugin using the currently installed
// global TracerProvider and MeterProvider and Intrinsic's composite trace
// context propagator (grpc-trace-bin + W3C TraceContext).
absl::Status RegisterGrpcOpenTelemetryPlugin();

}  // namespace internal
}  // namespace intrinsic

#endif  // INTRINSIC_STATS_OPENCENSUS_INTERNAL_H_
