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

package telemetry

import (
	"net/http"

	"go.opentelemetry.io/contrib/instrumentation/google.golang.org/grpc/otelgrpc"
	"go.opentelemetry.io/contrib/instrumentation/net/http/otelhttp"
	"go.opentelemetry.io/otel"
	otelmetric "go.opentelemetry.io/otel/metric"
	"google.golang.org/grpc"
	"google.golang.org/grpc/stats"
	grpcotel "google.golang.org/grpc/stats/opentelemetry"
)

// pathSpanNameFormatter names HTTP spans after the request path, which is what
// ochttp used to do. Without it otelhttp gives every request the same static
// name, such as "HTTP GET".
func pathSpanNameFormatter(_ string, r *http.Request) string {
	if r == nil || r.URL == nil || r.URL.Path == "" {
		return "/"
	}
	return r.URL.Path
}

// NewOtelGRPCServerOptions returns a list of grpc.ServerOption configuring a gRPC
// StatsHandler for OpenTelemetry tracing and metrics.
func NewOtelGRPCServerOptions(opts ...otelgrpc.Option) []grpc.ServerOption {
	defaults := []otelgrpc.Option{otelgrpc.WithPropagators(GRPCPropagator)}
	return []grpc.ServerOption{
		grpc.StatsHandler(otelgrpc.NewServerHandler(append(defaults, opts...)...)),
		newGRPCServerMessageSizeOption(otel.GetMeterProvider()),
	}
}

// newGRPCServerMessageSizeOption returns a grpc.ServerOption recording the
// message bytes sent and received per server call with mp.
func newGRPCServerMessageSizeOption(mp otelmetric.MeterProvider) grpc.ServerOption {
	return grpcotel.ServerOption(grpcotel.Options{
		MetricsOptions: grpcotel.MetricsOptions{
			MeterProvider: mp,
			Metrics: stats.NewMetricSet(
				grpcotel.ServerCallSentCompressedTotalMessageSizeMetricName,
				grpcotel.ServerCallRcvdCompressedTotalMessageSizeMetricName,
			),
		},
	})
}

// NewOtelGRPCClientOptions returns a list of grpc.DialOption configuring a gRPC
// StatsHandler for OpenTelemetry tracing.
func NewOtelGRPCClientOptions(opts ...otelgrpc.Option) []grpc.DialOption {
	defaults := []otelgrpc.Option{otelgrpc.WithPropagators(GRPCPropagator)}
	return []grpc.DialOption{
		grpc.WithStatsHandler(otelgrpc.NewClientHandler(append(defaults, opts...)...)),
		newGRPCClientMessageSizeOption(otel.GetMeterProvider()),
	}
}

// newGRPCClientMessageSizeOption returns a grpc.DialOption recording the
// message bytes sent and received per client call attempt with mp.
func newGRPCClientMessageSizeOption(mp otelmetric.MeterProvider) grpc.DialOption {
	return grpcotel.DialOption(grpcotel.Options{
		MetricsOptions: grpcotel.MetricsOptions{
			MeterProvider: mp,
			Metrics: stats.NewMetricSet(
				grpcotel.ClientAttemptSentCompressedTotalMessageSizeMetricName,
				grpcotel.ClientAttemptRcvdCompressedTotalMessageSizeMetricName,
			),
		},
	})
}

// NewOtelHTTPHandler wraps handler with OpenTelemetry server instrumentation.
func NewOtelHTTPHandler(handler http.Handler, opts ...otelhttp.Option) http.Handler {
	defaults := []otelhttp.Option{
		otelhttp.WithPropagators(HTTPPropagator),
		otelhttp.WithSpanNameFormatter(pathSpanNameFormatter),
	}
	return otelhttp.NewHandler(
		handler,
		"", // Unused: the span name formatter above takes precedence.
		append(defaults, opts...)...,
	)
}

// NewOtelHTTPTransport wraps base with OpenTelemetry client instrumentation.
//
// If base is nil, http.DefaultTransport is used.
func NewOtelHTTPTransport(base http.RoundTripper, opts ...otelhttp.Option) http.RoundTripper {
	defaults := []otelhttp.Option{
		otelhttp.WithPropagators(HTTPPropagator),
		otelhttp.WithSpanNameFormatter(pathSpanNameFormatter),
	}
	return otelhttp.NewTransport(base, append(defaults, opts...)...)
}
