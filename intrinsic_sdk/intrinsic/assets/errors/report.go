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

// Package report provides a mechanism to collect validation errors and classify them by severity
// as warnings, errors, or fatal errors.
package report

import (
	"errors"
	"fmt"

	"intrinsic/util/status/extstatus"

	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/status"
	"google.golang.org/protobuf/proto"
	"google.golang.org/protobuf/reflect/protoreflect"
	"google.golang.org/protobuf/types/known/anypb"

	spb "google.golang.org/genproto/googleapis/rpc/status"

	espb "intrinsic/util/status/extended_status_go_proto"
)

// Severity classifies an error added to a [Report], and determines how [Report.Add] handles it.
type Severity int32

const (
	// Warning is the severity of an error that does not fail the validation.
	Warning Severity = iota
	// Error is the severity of an error that fails the validation.
	Error
	// Fatal is the severity of an error that fails the validation and stops it.
	// [Report.Add] returns errors with this severity.
	Fatal
)

const (
	// ComponentName is the name that will be used as the component name for ExtendedStatus
	// errors unless overridden. This is arbitrarily chosen, and deviates from the official
	// guidelines that specifies providing a component name following an ID format
	// (e.g. <package>.<name>), since the component is not specific to any Asset.
	ComponentName = "assets_errors"
	// StatusCode is the status code that will be used for ExtendedStatus errors unless
	// overridden.
	StatusCode = 2000
)

// SeverityRule decides the [Severity] of an error.
type SeverityRule func(error) Severity

// allFatal is the default [SeverityRule]: every error has the [Fatal] severity.
func allFatal(error) Severity { return Fatal }

// AllErrors is a [SeverityRule] under which every error has the [Error] severity.
func AllErrors(error) Severity { return Error }

// AllWarnings is a [SeverityRule] under which every error has the [Warning] severity.
func AllWarnings(error) Severity { return Warning }

// ExtendedStatusConverter is implemented by error types that can define their own ExtendedStatus representation.
//
// When a Report is converted to an ExtendedStatus (via ToExtendedStatus), any errors implementing
// this interface will be converted using their custom implementation. This allows custom error types to
// preserve specific error codes, components, or contexts instead of falling back to the default
// component name, status code, and generic error message.
type ExtendedStatusConverter interface {
	// ToExtendedStatus converts the error to a customized ExtendedStatus representation.
	ToExtendedStatus() *extstatus.ExtendedStatus
}

// StatusConverter is implemented by error types that can define their own gRPC status
// representation.
//
// When a Report is converted to a gRPC status (via ToStatus), any error implementing this
// interface, is converted using its custom implementation instead of the default conversion.
type StatusConverter interface {
	// ToStatus converts the error to a gRPC status. [Report.ToStatus] uses its code and details;
	// the message is not used, so put anything clients need into a detail. Returning nil or an OK
	// status selects the default conversion, because an OK status would turn the combined status
	// into a success.
	ToStatus() *status.Status
}

// Report records the errors of a validation by [Severity], according to its [SeverityRule].
//
// Errors with the [Warning] or [Error] severity are accumulated in the report when they are added,
// while errors with the [Fatal] severity are returned to the caller. The caller can then inspect
// the report afterwards to check for warnings and errors.
type Report struct {
	rule     SeverityRule
	warnings []error
	errors   []error
}

// Option is a functional option to configure the [Report].
type Option func(*Report)

// WithSeverityRule sets the [SeverityRule] that decides the [Severity] of each error. By default,
// every error has the [Fatal] severity.
//
// Usage example:
//
//	r := report.New(report.WithSeverityRule(func(err error) report.Severity {
//		if errors.Is(err, ErrSentinel) {
//			return report.Warning
//		}
//		return report.Fatal
//	}))
func WithSeverityRule(rule SeverityRule) Option {
	return func(r *Report) { r.rule = rule }
}

// New creates a new [Report] with the provided options.
func New(opts ...Option) *Report {
	r := &Report{rule: allFatal}
	for _, opt := range opts {
		opt(r)
	}
	return r
}

// Add records an error with the [Severity] the [SeverityRule] gives it. A nil error is ignored. If
// the rule says the error is [Fatal], it is not recorded but returned, and the validation must
// return it.
func (r *Report) Add(e error) error {
	if e == nil {
		return nil
	}
	// Default to allFatal if no rule is set, e.g. for a zero-value Report.
	rule := r.rule
	if rule == nil {
		rule = allFatal
	}
	switch rule(e) {
	case Error:
		r.errors = append(r.errors, e)
	case Warning:
		r.warnings = append(r.warnings, e)
	default:
		return e
	}
	return nil
}

// Warnings returns the slice of all collected warning errors.
func (r *Report) Warnings() []error {
	return r.warnings
}

// Errors returns the slice of all errors recorded with the [Error] severity.
func (r *Report) Errors() []error {
	return r.errors
}

// ReportExtendedStatusOption is a functional option to configure the ExtendedStatus generation for Report.
type ReportExtendedStatusOption func(*reportExtendedStatusOpts)

type reportExtendedStatusOpts struct {
	code        uint32
	component   string
	grpcCode    *codes.Code
	titlePrefix string
}

// WithCode sets the status code for the ExtendedStatus.
func WithCode(code uint32) ReportExtendedStatusOption {
	return func(opts *reportExtendedStatusOpts) {
		opts.code = code
	}
}

// WithComponentName sets the component name for the ExtendedStatus.
func WithComponentName(name string) ReportExtendedStatusOption {
	return func(opts *reportExtendedStatusOpts) {
		opts.component = name
	}
}

// WithTitlePrefix sets a custom prefix for the title of the returned ExtendedStatus.
func WithTitlePrefix(prefix string) ReportExtendedStatusOption {
	return func(opts *reportExtendedStatusOpts) {
		opts.titlePrefix = prefix
	}
}

// WithGrpcCode sets the gRPC code used when the returned ExtendedStatus is converted to a gRPC
// status, e.g. via [extstatus.ExtendedStatus.Err]. If not set, the [extstatus.New] default is used.
func WithGrpcCode(code codes.Code) ReportExtendedStatusOption {
	return func(opts *reportExtendedStatusOpts) {
		opts.grpcCode = &code
	}
}

// ToExtendedStatus converts the recorded errors in the report to a combined
// [extstatus.ExtendedStatus], where each error is included as a context in the returned
// ExtendedStatus.
//
// If [Report.Errors] is non-empty, only those errors are included and warnings are omitted.
// Otherwise, [Report.Warnings] are included. It returns nil if both are empty.
//
// For each error, it determines its ExtendedStatus representation by checking:
//   - If the error has an associated ExtendedStatus (e.g., created via [extstatus.NewError]), it
//     extracts the status directly using [extstatus.FromError]. Wrapped errors are not unwrapped,
//     so a wrapped ExtendedStatus error falls back to the default conversion below.
//   - If the error implements [ExtendedStatusConverter], it delegates conversion to the custom
//     implementation.
//   - Otherwise, it falls back to creating a default ExtendedStatus using the default component
//     name, default status code, and the error's string message as the title.
//
// The returned ExtendedStatus takes the highest ExtendedStatus severity among the included errors.
func (r *Report) ToExtendedStatus(opts ...ReportExtendedStatusOption) *extstatus.ExtendedStatus {
	if r == nil {
		return nil
	}
	if len(r.errors) > 0 {
		return extendedStatus(r.errors, opts)
	}
	return extendedStatus(r.warnings, opts)
}

// extendedStatus converts errs to a combined [extstatus.ExtendedStatus], where each error is
// included as a context. It returns nil if errs is empty.
func extendedStatus(errs []error, opts []ReportExtendedStatusOption) *extstatus.ExtendedStatus {
	if len(errs) == 0 {
		return nil
	}
	o := &reportExtendedStatusOpts{
		component: ComponentName,
		code:      StatusCode,
	}
	for _, opt := range opts {
		opt(o)
	}
	contexts := make([]*extstatus.ExtendedStatus, 0, len(errs))
	severity := espb.ExtendedStatus_DEFAULT
	for _, err := range errs {
		var es *extstatus.ExtendedStatus
		if e, ok := extstatus.FromError(err); ok {
			es = e
		} else if converter, ok := err.(ExtendedStatusConverter); ok {
			es = converter.ToExtendedStatus()
		} else {
			es = extstatus.New(ComponentName,
				uint32(StatusCode),
				extstatus.WithTitle(err.Error()),
			)
		}
		contexts = append(contexts, es)

		// Keep track of the highest severity among all errors.
		if s := es.Proto().GetSeverity(); s > severity {
			severity = s
		}
	}
	title := fmt.Sprintf("%d error(s) found", len(contexts))
	if o.titlePrefix != "" {
		title = o.titlePrefix + ": " + title
	}
	esOpts := []extstatus.NewOption{
		extstatus.WithSeverity(severity),
		extstatus.WithTitle(title),
		extstatus.WithContexts(contexts),
	}
	if o.grpcCode != nil {
		esOpts = append(esOpts, extstatus.WithGrpcCode(*o.grpcCode))
	}
	return extstatus.New(o.component, uint32(o.code), esOpts...)
}

// StatusOption is a functional option to configure the gRPC status generation for Report.
type StatusOption func(*reportStatusOpts)

type reportStatusOpts struct {
	message string
}

// WithStatusMessage sets the status message. Defaults to "<n> error(s) found".
func WithStatusMessage(msg string) StatusOption {
	return func(o *reportStatusOpts) { o.message = msg }
}

// ToStatus converts the recorded errors in the report to a combined gRPC status that carries the
// details of each error's status.
//
// If [Report.Errors] is non-empty, only those errors are included and warnings are omitted.
// Otherwise, [Report.Warnings] are included. It returns nil if both are empty.
//
// For each error, it determines its status representation by checking:
//   - If the error implements [StatusConverter], it delegates conversion to the custom implementation.
//   - Otherwise (including when the converter returns nil or an OK status), it falls back to an
//     Unknown status with no details; the error's message is omitted, so implement
//     [StatusConverter] to include a specific code or details.
//
// The returned status has the code of the included statuses if they all share one, and Unknown
// otherwise. Its details are the details of the included statuses, with details of the same type
// merged into the first one with [proto.Merge], because AIP-193 allows each type at most once per
// status. For example, two errors whose statuses carry
//
//	BadRequest{field_violations: [{field: "a"}]}, ErrorInfo{reason: "R1", metadata: {k1: "v1"}}
//	BadRequest{field_violations: [{field: "b"}]}, ErrorInfo{reason: "R2", metadata: {k2: "v2"}}
//
// produce a status that carries
//
//	BadRequest{field_violations: [{field: "a"}, {field: "b"}]}
//	ErrorInfo{reason: "R2", metadata: {k1: "v1", k2: "v2"}}
//
// Lists are concatenated, map entries are combined with later values winning for the same key,
// and singular fields that are set, such as reason, take the later value. Detail types that are
// not linked into the binary cannot be merged and are kept as they are. Like
// [Report.ToExtendedStatus], it presents warnings when there are no errors, so check
// [Report.Errors] before returning the status as an RPC error.
func (r *Report) ToStatus(opts ...StatusOption) *status.Status {
	if r == nil {
		return nil
	}
	if len(r.errors) > 0 {
		return combinedStatus(r.errors, opts)
	}
	return combinedStatus(r.warnings, opts)
}

// combinedStatus converts errs to one gRPC status that carries the details of each error's status.
// It returns nil if errs is empty.
func combinedStatus(errs []error, opts []StatusOption) *status.Status {
	if len(errs) == 0 {
		return nil
	}
	o := reportStatusOpts{message: fmt.Sprintf("%d error(s) found", len(errs))}
	for _, opt := range opts {
		opt(&o)
	}
	var details []*anypb.Any
	var code codes.Code
	for i, err := range errs {
		var st *status.Status
		var c StatusConverter
		if errors.As(err, &c) {
			st = c.ToStatus()
		}
		// Default to Unknown with no details so plain errors and nil/OK converter results are
		// neither reported as client errors nor turned into OK.
		if st == nil || st.Code() == codes.OK {
			st = status.New(codes.Unknown, "")
		}
		// Keep the shared code when every included error agrees; otherwise fall back to Unknown
		// because one status cannot carry distinct codes.
		switch {
		case i == 0:
			code = st.Code()
		case st.Code() != code:
			code = codes.Unknown
		}
		details = append(details, st.Proto().GetDetails()...)
	}
	return status.FromProto(&spb.Status{Code: int32(code), Message: o.message, Details: mergeDetails(details)})
}

// mergeDetails merges details of the same message type into the first detail of that type, keeping
// the order in which types first appear, because AIP-193 allows each detail type at most once per
// status. Details whose type is not linked into the binary cannot be merged and are kept as they
// are.
func mergeDetails(details []*anypb.Any) []*anypb.Any {
	merged := make([]*anypb.Any, 0, len(details))
	firsts := make(map[protoreflect.FullName]proto.Message)
	index := make(map[protoreflect.FullName]int)
	repack := make(map[protoreflect.FullName]bool)
	for _, d := range details {
		m, err := d.UnmarshalNew()
		if err != nil {
			merged = append(merged, d)
			continue
		}
		name := d.MessageName()
		if first, ok := firsts[name]; ok {
			mergeDetail(first, m)
			repack[name] = true
			continue
		}
		firsts[name] = m
		index[name] = len(merged)
		merged = append(merged, d)
	}
	for name := range repack {
		if a, err := anypb.New(firsts[name]); err == nil {
			merged[index[name]] = a
		}
	}
	return merged
}

// mergeDetail merges src into dst. Populated singular message fields in src replace dst's fields
// wholesale instead of merging subfields recursively, so e.g. a later RetryDelay or Timestamp does
// not retain stale subfields from an earlier error. All other fields follow [proto.Merge].
func mergeDetail(dst, src proto.Message) {
	dstMsg := dst.ProtoReflect()
	src.ProtoReflect().Range(func(fd protoreflect.FieldDescriptor, _ protoreflect.Value) bool {
		if !fd.IsList() && !fd.IsMap() && fd.Message() != nil {
			dstMsg.Clear(fd)
		}
		return true
	})
	proto.Merge(dst, src)
}
