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

package logs

import (
	"bufio"
	"context"
	"errors"
	"fmt"
	"io"
	"net/http"
	"net/http/httputil"
	"net/url"
	"os"
	"path"
	"reflect"
	"strconv"
	"strings"
	"sync"
	"time"

	"intrinsic/skills/tools/skill/cmd/dialerutil"
	"intrinsic/skills/tools/skill/cmd/solutionutil"
	"intrinsic/tools/inctl/auth/auth"

	backoff "github.com/cenkalti/backoff/v4"
)

const (
	paramSkillID    = "skillID"
	paramResourceID = "resourceName"
	paramFollow     = "follow"
	paramTimestamps = "timestamps"
	paramTailLines  = "tailLines"
	paramSinceSec   = "sinceSeconds"

	headerRetryAfter = "Retry-After"
)

// TODO: For now this is mostly copy of skill logs, but there is an idea here for future. b/335768409

const (
	localhostURL                 = "localhost:17080"
	defaultResponseHeaderTimeout = 15 * time.Second
)

var (
	verboseDebug           = false
	verboseOut   io.Writer = os.Stderr
	httpClient             = newHTTPClient(defaultResponseHeaderTimeout)
	stdoutMutex            = &sync.Mutex{}
)

// newHTTPClient returns an HTTP client that bounds response-header latency
// without terminating long-lived follow log streams after a fixed body timeout.
func newHTTPClient(headerTimeout time.Duration) *http.Client {
	transport, ok := http.DefaultTransport.(*http.Transport)
	if !ok {
		return &http.Client{}
	}
	cloned := transport.Clone()
	cloned.ResponseHeaderTimeout = headerTimeout
	return &http.Client{Transport: cloned}
}

type endpoint struct {
	url           *url.URL
	authToken     *auth.ProjectToken
	xsrfTokenFunc func(ctx context.Context, params *cmdParams) (string, error)
}

func getClusterName(ctx context.Context, params *cmdParams) (string, error) {
	serverAddr := fmt.Sprintf("dns:///www.endpoints.%s.cloud.goog:443", params.projectName)
	ctx, conn, err := dialerutil.DialConnectionCtx(ctx, dialerutil.DialInfoParams{
		Address:  serverAddr,
		CredName: params.projectName,
		CredOrg:  params.org,
	})
	if err != nil {
		return "", fmt.Errorf("could not create connection: %v", err)
	}
	defer conn.Close()

	cluster, err := solutionutil.GetClusterNameFromSolutionOrDefault(
		ctx,
		conn,
		params.solution,
		params.context,
	)
	if err != nil {
		return "", fmt.Errorf("could not resolve solution to cluster: %s", err)
	}
	return cluster, nil
}

// createEndpoint creates an endpoint for fetching logs. The endpoint contains the URL, XSRF token,
// and auth token required to fetch logs. The endpoint is different depending on whether the user
// is fetching logs from a local minikube route, a local onprem cluster via local IP route, or workcells/VMs via a cloud route.
func createEndpoint(ctx context.Context, params *cmdParams) (*endpoint, error) {
	var xsrfTokenURL *url.URL
	var authToken *auth.ProjectToken
	var localAddress string
	var clusterName string

	if params.context == "minikube" { // minikube local route
		localAddress = localhostURL
	} else if params.onpremAddress != "" { // onprem local route
		localAddress = params.onpremAddress
	} else { // cloud route
		var err error
		if params.context != "" { // if context is set, use it as the cluster name
			clusterName = params.context
		} else {
			clusterName, err = getClusterName(ctx, params)
			if err != nil {
				return nil, fmt.Errorf("could not resolve solution to cluster: %w", err)
			}
		}
	}

	if localAddress == "" {
		xsrfTokenURL = &url.URL{
			Host:   fmt.Sprintf("www.endpoints.%s.cloud.goog", params.projectName),
			Path:   fmt.Sprintf("frontend/client/%s/api/token", clusterName),
			Scheme: "https",
		}
		var err error
		authToken, err = getAuthToken(params.projectName)
		if err != nil {
			return nil, err
		}
	} else {
		xsrfTokenURL = &url.URL{
			Host:   localAddress,
			Path:   "frontend/api/token",
			Scheme: "http",
		}
	}

	var logsURL *url.URL
	if localAddress != "" {
		logsURL = &url.URL{
			Host:   localAddress,
			Path:   "frontend/api/consoleLogs",
			Scheme: "http",
		}
	} else {
		logsURL = &url.URL{
			Host:   fmt.Sprintf("www.endpoints.%s.cloud.goog", params.projectName),
			Path:   fmt.Sprintf("frontend/client/%s/api/consoleLogs", clusterName),
			Scheme: "https",
		}
	}

	return &endpoint{
		url:       logsURL,
		authToken: authToken,
		xsrfTokenFunc: func(ctx context.Context, params *cmdParams) (string, error) {
			tokenCtx, cancel := context.WithTimeout(ctx, defaultResponseHeaderTimeout)
			defer cancel()
			return callEndpoint(tokenCtx, http.MethodGet, xsrfTokenURL, authToken, nil, nil,
				func(_ context.Context, body io.Reader) (string, error) {
					token, err := io.ReadAll(body)
					return string(token), err
				})
		},
	}, nil
}

type bodyReader = func(context.Context, io.Reader) (string, error)

type resourceType int

const (
	maxConnectionRetries = 1024 // this is humongous number, but reasonable upper bound in case things go VERY wrong.

	rtService resourceType = iota
	rtSkill
	rtAsset
)

type cmdParams struct {
	resourceType  resourceType
	resourceID    string
	follow        bool
	timestamps    bool
	tailLines     int
	projectName   string
	sinceSeconds  string
	onpremAddress string
	context       string
	solution      string
	org           string
	prefixID      bool
	prefixType    bool
}

func buildPrefix(params *cmdParams) string {
	if !params.prefixType && !params.prefixID {
		return ""
	}
	var parts []string
	if params.prefixType {
		switch params.resourceType {
		case rtSkill:
			parts = append(parts, "Skill")
		case rtService:
			parts = append(parts, "Service")
		case rtAsset:
			parts = append(parts, "Asset")
		}
	}
	if params.prefixID {
		parts = append(parts, params.resourceID)
	}

	return fmt.Sprintf("[%s] ", strings.Join(parts, ": "))
}

const healthyStreamResetThreshold = 5 * time.Second

func newLogBackOff() *backoff.ExponentialBackOff {
	b := backoff.NewExponentialBackOff()
	// Give up if consecutive failed reconnect attempts exceed 10 minutes.
	b.MaxElapsedTime = 10 * time.Minute
	return b
}

// classifyErr translates stream and setup errors once the parent context ends.
// Cancellation (Ctrl-C or a failed sibling target in errgroup) returns nil so
// interactive shutdown exits cleanly without masking a sibling's error; parent
// deadlines (and any other context error) propagate to runLogsCmd.
func classifyErr(ctx context.Context, msg string, err error) error {
	if ctxErr := ctx.Err(); ctxErr != nil {
		if errors.Is(ctxErr, context.Canceled) {
			return nil
		}
		return ctxErr
	}
	if msg == "" {
		return err
	}
	return fmt.Errorf("%s: %w", msg, err)
}

func buildConsoleLogsURL(base *url.URL, params *cmdParams) (*url.URL, error) {
	consoleLogsURL := *base
	consoleLogsURL.Path = path.Join(consoleLogsURL.EscapedPath(), "consoleLogs")
	consoleLogsQuery := setResourceID(params.resourceType, params.resourceID)
	if params.follow {
		consoleLogsQuery.Set(paramFollow, fmt.Sprintf("%t", params.follow))
	} else {
		consoleLogsQuery.Set(paramTailLines, fmt.Sprintf("%d", params.tailLines))
	}
	consoleLogsQuery.Set(paramTimestamps, fmt.Sprintf("%t", params.timestamps))

	if d, ok, err := parseSinceSeconds(params.sinceSeconds); ok && err == nil {
		// nit: our now is different from server now (at the time of processing),
		// so we can get drift of a second give or take
		// this is not generally problematic for this kind of logs.
		// To avoid this in the future, server should accept full timestamp, not duration
		sinceSeconds := fmt.Sprintf("%d", int64(d.Truncate(time.Second).Seconds()))
		consoleLogsQuery.Set(paramSinceSec, sinceSeconds)
	} else if err != nil {
		return nil, fmt.Errorf("cannot parse parameter --%s: %w", keySinceSec, err)
	}

	consoleLogsURL.RawQuery = consoleLogsQuery.Encode()
	return &consoleLogsURL, nil
}

type logStreamer struct {
	ep               *endpoint
	consoleLogsURL   *url.URL
	params           *cmdParams
	w                io.Writer
	notify           backoff.Notify
	reconnectBackOff *backoff.ExponentialBackOff
}

func (s *logStreamer) fetchXSRFToken(ctx context.Context) (string, error) {
	var xsrfToken string
	xsrfBackOff := backoff.WithContext(newLogBackOff(), ctx)
	err := backoff.RetryNotify(func() error {
		token, err := s.ep.xsrfTokenFunc(ctx, s.params)
		if err != nil {
			if shouldTerminate(ctx, err) {
				return backoff.Permanent(err)
			}
			var tmr *tooManyRequestsErr
			if errors.As(err, &tmr) {
				// Forcibly honor Retry-After before exponential backoff resumes.
				timer := time.NewTimer(tmr.retryAfter)
				defer timer.Stop()
				select {
				case <-ctx.Done():
					return backoff.Permanent(ctx.Err())
				case <-timer.C:
					return tmr
				}
			}
			return err
		}
		xsrfToken = token
		return nil
	}, xsrfBackOff, s.notify)
	if err != nil {
		return "", err
	}
	return xsrfToken, nil
}

func (s *logStreamer) streamOnce(ctx context.Context, xsrfToken string) error {
	xsrfHeader := make(http.Header)
	xsrfHeader.Set("X-XSRF-TOKEN", xsrfToken)
	var connectedAt time.Time
	_, err := callEndpoint(ctx, http.MethodGet, s.consoleLogsURL, s.ep.authToken, xsrfHeader, nil,
		func(_ context.Context, body io.Reader) (string, error) {
			connectedAt = time.Now()
			prefix := buildPrefix(s.params)
			scanner := bufio.NewScanner(body)
			scanner.Buffer(make([]byte, 0, 64<<10), 16<<20)
			for scanner.Scan() {
				s.reconnectBackOff.Reset() // successfully read a line, reset exponential backoff
				stdoutMutex.Lock()
				fmt.Fprintf(s.w, "%s%s\n", prefix, scanner.Text())
				stdoutMutex.Unlock()
			}
			return "", scanner.Err()
		})
	// A healthy silent follow stream that stayed connected before dropping gets
	// a fresh reconnect budget rather than exhausting the 10-minute backoff.
	if !connectedAt.IsZero() && time.Since(connectedAt) >= healthyStreamResetThreshold {
		s.reconnectBackOff.Reset()
	}
	return err
}

func (s *logStreamer) waitForRetry(ctx context.Context, err error) error {
	nextWait := s.reconnectBackOff.NextBackOff()
	if nextWait == backoff.Stop {
		return fmt.Errorf("retry backoff exhausted for target %q: %w", s.params.resourceID, err)
	}
	var tmr *tooManyRequestsErr
	if errors.As(err, &tmr) && tmr.retryAfter > nextWait {
		nextWait = tmr.retryAfter
	}
	s.notify(err, nextWait)
	timer := time.NewTimer(nextWait)
	defer timer.Stop()
	select {
	case <-timer.C:
		return nil
	case <-ctx.Done():
		return ctx.Err()
	}
}

func readLogsFromSolution(ctx context.Context, params *cmdParams, w io.Writer) error {
	ep, err := createEndpoint(ctx, params)
	if err != nil {
		return classifyErr(ctx, "", err)
	}
	consoleLogsURL, err := buildConsoleLogsURL(ep.url, params)
	if err != nil {
		return err
	}

	streamer := &logStreamer{
		ep:               ep,
		consoleLogsURL:   consoleLogsURL,
		params:           params,
		w:                w,
		notify:           clientNotify(w),
		reconnectBackOff: newLogBackOff(),
	}
	var lastErr error
	for reconnectCount := 0; ctx.Err() == nil && reconnectCount < maxConnectionRetries; reconnectCount++ {
		xsrfToken, err := streamer.fetchXSRFToken(ctx)
		if err != nil {
			return classifyErr(ctx, "cannot obtain XSRF token", err)
		}
		if reconnectCount == 0 {
			streamer.reconnectBackOff.Reset()
		}

		err = streamer.streamOnce(ctx, xsrfToken)
		if err == nil {
			return nil // We are done here, we received EOF from server.
		}
		lastErr = err
		if shouldTerminate(ctx, err) {
			return classifyErr(ctx, fmt.Sprintf("terminal error for target %q", params.resourceID), err)
		}
		if waitErr := streamer.waitForRetry(ctx, err); waitErr != nil {
			return classifyErr(ctx, "", waitErr)
		}
	}
	return classifyErr(ctx, fmt.Sprintf("max connection retries exceeded for target %q", params.resourceID), lastErr)
}

func shouldTerminate(ctx context.Context, err error) bool {
	if ctx.Err() != nil {
		return true
	}
	var tmr *tooManyRequestsErr
	if errors.As(err, &tmr) {
		return false
	}
	var se *statusErr
	if errors.As(err, &se) {
		// we are going to terminate if we get status below 500.
		// Status 500+ indicates that we could have some issue in relay, thus we retry
		return se.httpCode < 500 || se.httpCode == http.StatusNotImplemented
	}

	if errors.Is(err, context.Canceled) || errors.Is(err, io.EOF) {
		return true
	}

	// Only treat DeadlineExceeded as terminal when the parent command context
	// expired; per-attempt timeouts (e.g. XSRF fetch) remain retryable.
	if errors.Is(err, context.DeadlineExceeded) {
		return false
	}

	if err != nil {
		if verboseDebug {
			fmt.Fprintf(verboseOut, "Type: %v; err: %s\n", reflect.TypeOf(err), err)
		}

		// Check if the error is a "resource not found" error.
		if strings.Contains(err.Error(), "resource not found") {
			return true
		}
	}

	return false
}

func setResourceID(resType resourceType, id string) url.Values {
	result := make(url.Values)
	switch resType {
	case rtSkill:
		result.Add(paramSkillID, id)
	case rtService:
		result.Add(paramResourceID, id)
	case rtAsset:
	default:
	}
	return result
}

// callEndpoint calls given endpoint URL and handles all edge cases. If response is 200 OK
// and response body processing function (bodyFx) is present, response body is passed
// for processing. Otherwise, "", nil is return value.
func callEndpoint(ctx context.Context, method string, endpoint *url.URL, authToken *auth.ProjectToken, headers http.Header, payload io.Reader, bodyFx bodyReader) (string, error) {
	if verboseDebug {
		fmt.Fprintf(verboseOut, "URL: '%s'\n", endpoint)
	}

	req, err := http.NewRequestWithContext(ctx, method, endpoint.String(), payload)
	if err != nil {
		return "", fmt.Errorf("could not create request: %w", err)
	}
	if len(headers) > 0 {
		req.Header = headers.Clone()
	}

	if authToken != nil {
		req, err = authToken.HTTPAuthorization(req)
		if err != nil {
			return "", fmt.Errorf("cannot obtain credentials: %w", err)
		}
	}

	printRequest(req)
	response, err := httpClient.Do(req)
	if err != nil {
		return "", fmt.Errorf("request to target failed: %w", err)
	}
	defer response.Body.Close()
	if response.StatusCode != http.StatusOK {
		printResponse(response)
		content, _ := io.ReadAll(response.Body)
		if response.StatusCode == http.StatusTooManyRequests {
			return "", retryAfter(response, string(content))
		}
		if response.StatusCode == http.StatusNotFound {
			return "", fmt.Errorf("resource not found: %s. Check if the target exists in your solution", endpoint.String())
		}
		return "", &statusErr{httpCode: response.StatusCode, extra: string(content)}
	}
	if bodyFx != nil {
		return bodyFx(ctx, response.Body)
	}

	// empty body consumer is valid
	return "", nil
}

// Prints request headers and body (if present) into std_err.
func printRequest(req *http.Request) {
	if !verboseDebug || req == nil {
		return
	}
	if out, err := httputil.DumpRequest(req, true); err == nil {
		fmt.Fprintln(verboseOut, "-- REQUEST ------------------------------------------")
		fmt.Fprintln(verboseOut, string(out))
		fmt.Fprintln(verboseOut, "-----------------------------------------------------")
	} else {
		fmt.Fprintf(verboseOut, "cannot print request: %s\n", err)
	}
}

// Prints response headers and body (if present) into std_err.
func printResponse(res *http.Response) {
	if !verboseDebug || res == nil {
		return
	}
	if out, err := httputil.DumpResponse(res, true); err == nil {
		fmt.Fprintln(verboseOut, "-- RESPONSE -----------------------------------------")
		fmt.Fprintln(verboseOut, string(out))
		fmt.Fprintln(verboseOut, "-----------------------------------------------------")
	} else {
		fmt.Fprintf(verboseOut, "cannot print response: %s\n", err)
	}
}

// parseSinceSeconds implements manual handling of duration parsing in order to allow
// user to specify relative duration or use RFC3339 datum format.
func parseSinceSeconds(since string) (time.Duration, bool, error) {
	if since == "" {
		return 0, false, nil
	}
	// let's try to parse duration, as that is more realistic
	if d, err := time.ParseDuration(since); err == nil {
		// duration accepts signed value, we ignore that as we cannot read logs from future
		if d < 0 {
			d = -d
		}
		return d, true, nil
	} else if verboseDebug {
		fmt.Fprintf(verboseOut, "failed to parse %s as duration (may not be an issue): %s", keySinceSec, err)
	}

	t, err := time.Parse(time.RFC3339, since)
	if err != nil {
		if verboseDebug {
			fmt.Fprintf(verboseOut, "failed to %s since as RFC-3339 time: %s", keySinceSec, err)
		}
		return 0, true, fmt.Errorf("cannot convert %s to duration", keySinceSec)

	}

	if t.After(time.Now()) {
		return 0, true, fmt.Errorf("time %s is in future, cannot proceed", keySinceSec)
	}
	return time.Now().Sub(t), true, nil
}

func getAuthToken(project string) (*auth.ProjectToken, error) {
	if project == "" {
		// No authorization required (e.g. local call in tests)
		return nil, nil
	}

	config, err := auth.NewStore().GetConfiguration(project)
	if err != nil {
		return nil, err
	}
	return config.GetDefaultCredentials()
}

type statusErr struct {
	httpCode int
	extra    string
}

func (s *statusErr) Error() string {
	return fmt.Sprintf("error reading from server: %s (%d) %s", http.StatusText(s.httpCode), s.httpCode, s.extra)
}

type tooManyRequestsErr struct {
	statusErr
	retryAfter time.Duration
}

func (tmr *tooManyRequestsErr) Error() string {
	return fmt.Sprintf("too many requests, retry in %dms", tmr.retryAfter.Milliseconds())
}

func retryAfter(response *http.Response, content string) error {
	retryAfterH := response.Header[headerRetryAfter]
	tmrErr := &tooManyRequestsErr{
		statusErr:  statusErr{httpCode: response.StatusCode, extra: content},
		retryAfter: 100 * time.Millisecond, // reasonable default
	}
	if len(retryAfterH) > 0 {
		// we don't care about errors really, so we are going to mostly ignore them.
		// this can have either time, or duration in seconds, let's try duration first
		atoi, err := strconv.Atoi(retryAfterH[0])
		if err == nil {
			tmrErr.retryAfter = time.Duration(atoi) * time.Second
		} else {
			// we fail to parse string as simple number, let's parse as time
			rat, err := http.ParseTime(retryAfterH[0])
			if err == nil {
				tmrErr.retryAfter = rat.Sub(time.Now())
			}
		}
	}
	return tmrErr
}

func clientNotify(w io.Writer) backoff.Notify {
	return func(err error, duration time.Duration) {
		var msg string
		if errors.Is(err, io.EOF) || errors.Is(err, io.ErrUnexpectedEOF) {
			msg = "Connection closed by server"
		} else if statusErr, ok := err.(*statusErr); ok && statusErr.httpCode >= 500 {
			msg = fmt.Sprintf("Server proxy error (%d)", statusErr.httpCode)
		} else if tErr, ok := err.(timeout); ok && tErr.Timeout() {
			msg = "Network timeout"
		} else {
			msg = "Connection lost"
		}

		fmt.Fprintf(os.Stderr, "[inctl] %s, retrying in %dms...\n", msg, duration.Milliseconds())
		if verboseDebug {
			fmt.Fprintf(verboseOut, "Details: %s\n", err)
		}
	}
}

type timeout interface {
	Timeout() bool
}
