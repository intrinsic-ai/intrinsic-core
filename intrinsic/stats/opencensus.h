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

#ifndef INTRINSIC_STATS_OPENCENSUS_H_
#define INTRINSIC_STATS_OPENCENSUS_H_

#include "absl/strings/string_view.h"
#include "grpcpp/support/interceptor.h"
#include "grpcpp/support/server_interceptor.h"

namespace intrinsic {

// Initializes OpenTelemetry metrics and gRPC tracing for a C++ binary.
//
// Note: The "OpenCensus" naming in this file, its classes, and its flags is
// deprecated; this library uses OpenTelemetry under the hood and will be
// renamed in a follow-up.
//
// Metrics are exposed via an HTTP endpoint scraped by Prometheus (configured
// via a ServiceMonitor/VMServiceScrape in the deployment YAML). Traces are
// pushed to the OpenTelemetry Collector.
//
// If your program uses gRPC, standard OpenTelemetry metrics are provided
// out-of-the-box (call duration, message sizes, attempt counts, etc.). See
// https://grpc.io/docs/guides/opentelemetry-metrics/ for the full list.
//
// For documentation on defining custom metrics see
// https://opentelemetry.io/docs/languages/cpp/instrumentation/ and
// intrinsic/stats/metrics_utils.h (`stats::GetMeter()`,
// `stats::RegisterHistogramView()`).
//
// Sample Usage:
//
//   int main(int argc, char** argv) {
//     InitIntrinsic(argv[0], argc, argv);
//     intrinsic::OpenCensusPlugin open_census(/*service_name=*/"my_service");
//
//     ... Define custom metrics and traces ...
//   }
//
// Then run the binary with --opencensus_metrics_port=9090 and
// --opencensus_tracing=true. To get Prometheus to start scraping the metrics
// you will also need to add a ServiceMonitor and corresponding Service to your
// deployment's YAML file.
class OpenCensusPlugin {
 public:
  explicit OpenCensusPlugin(absl::string_view service_name);

  // Disable copy and move to prevent multiple destructor calls.
  OpenCensusPlugin(const OpenCensusPlugin&) = delete;
  OpenCensusPlugin& operator=(const OpenCensusPlugin&) = delete;

  // Waits for all traces to be uploaded.
  ~OpenCensusPlugin();
};

// An interceptor factory that creates a metric that can be used to detect the
// first RPC with a given status, unlike gRPC's built-in metrics. The metric,
// intrinsic/stats/rpc_count, is tagged with the RPC method name and the gRPC
// status.
//
// The factory should be passed to the gRPC ServerBuilder's
// http://cs/symbol:SetInterceptorCreators.
class OpenCensusInterceptorFactory
    : public ::grpc::experimental::ServerInterceptorFactoryInterface {
 public:
  explicit OpenCensusInterceptorFactory(absl::string_view service_full_name);

  ::grpc::experimental::Interceptor* CreateServerInterceptor(
      ::grpc::experimental::ServerRpcInfo* info) override;
};

}  // namespace intrinsic

#endif  // INTRINSIC_STATS_OPENCENSUS_H_
