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

package simoutfeedserver

import (
	"context"
	"testing"
	"time"

	"google.golang.org/grpc"
	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/status"

	vecpb "intrinsic/math/proto/vector3_go_proto"
	simoutfeedgrpcpb "intrinsic/simulation/gazebo/proto/outfeed_service_go_proto"
	simoutfeedpb "intrinsic/simulation/gazebo/proto/outfeed_service_go_proto"
	outfeedconfigpb "intrinsic/simulation/resources/outfeed_config_go_proto"
	outfeedpb "intrinsic/simulation/resources/outfeed_server_go_proto"
)

type fakeSimOutfeedService struct {
	count   int
	removed bool
	err     error
	lastReq *simoutfeedpb.ProcessOutfeedRequest
}

func trivialFakeSimOutfeed() *fakeSimOutfeedService {
	return &fakeSimOutfeedService{
		count: 0,
	}
}

func (so *fakeSimOutfeedService) ProcessOutfeed(ctx context.Context, request *simoutfeedpb.ProcessOutfeedRequest, opts ...grpc.CallOption) (*simoutfeedpb.ProcessOutfeedResponse, error) {
	so.lastReq = request
	if so.err != nil {
		return nil, so.err
	}
	if so.count == 0 {
		return &simoutfeedpb.ProcessOutfeedResponse{Removed: so.removed}, nil
	}

	so.count--
	return nil, status.Errorf(codes.Unavailable, "%d", so.count+1)
}

func TestCreate(t *testing.T) {
	tests := []struct {
		client            simoutfeedgrpcpb.OutfeedServiceClient
		outfeedConfig     *outfeedconfigpb.OutfeedConfiguration
		expectedErrorCode codes.Code
	}{
		{
			client:            nil,
			expectedErrorCode: codes.InvalidArgument,
		},
		{
			client:            trivialFakeSimOutfeed(),
			expectedErrorCode: codes.OK,
		},
	}

	for _, test := range tests {
		clientStr := "<client>"
		if test.client == nil {
			clientStr = "nil"
		}

		retryInterval := time.Since(time.UnixMicro(0))
		retryDuration := time.Since(time.UnixMicro(0))

		if _, err := Create(test.client, retryInterval, retryDuration); err != nil {
			if st, ok := status.FromError(err); !ok {
				t.Errorf("Received non-status error: %v", err)
			} else if st.Code() != test.expectedErrorCode {
				t.Errorf("Create(%s): '%q', want '%q'", clientStr, st.Code(), test.expectedErrorCode)
			}
		} else if test.expectedErrorCode != codes.OK {
			t.Errorf("Create(%s): OK, want '%q.", clientStr, test.expectedErrorCode)
		}
	}
}

func TestProcessOutfeed(t *testing.T) {
	tests := []struct {
		name                string
		numUnavailableCalls int
		retryInterval       time.Duration
		retryDuration       time.Duration
		expectedErrorCode   codes.Code
	}{
		{
			name:                "Simple process outfeed",
			numUnavailableCalls: 0,
			retryInterval:       time.Second,
			retryDuration:       5 * time.Second,
			expectedErrorCode:   codes.OK,
		},
		{
			name:                "Process outfeed returns unavailable",
			numUnavailableCalls: 5,
			retryInterval:       time.Second,
			retryDuration:       10 * time.Second,
			expectedErrorCode:   codes.OK,
		},
		{
			name:                "Process outfeed times out",
			numUnavailableCalls: 11,
			retryInterval:       time.Second,
			retryDuration:       10 * time.Second,
			expectedErrorCode:   codes.DeadlineExceeded,
		},
		{
			name:                "Process outfeed times out with longer backoff",
			numUnavailableCalls: 4,
			retryInterval:       3 * time.Second,
			retryDuration:       10 * time.Second,
			expectedErrorCode:   codes.DeadlineExceeded,
		},
	}

	for _, test := range tests {
		test := test
		t.Run(test.name, func(t *testing.T) {
			t.Parallel()
			simOutfeedServer, err := Create(
				&fakeSimOutfeedService{
					count: test.numUnavailableCalls,
				},
				test.retryInterval,
				test.retryDuration)
			if err != nil {
				t.Errorf("Unable to create simOutfeedServer: %v", err)
			}

			request := &outfeedpb.ProcessOutfeedRequest{
				Position: &vecpb.Vector3{X: 1.0, Y: 2.0, Z: 3.0},
			}
			if _, err := simOutfeedServer.ProcessOutfeed(context.Background(), request); err != nil {
				if st, ok := status.FromError(err); !ok {
					t.Errorf("Received non-status error: %v", err)
				} else if st.Code() != test.expectedErrorCode {
					t.Errorf("SpawnObject(%v): %q, want %q: %v", request, st.Code(), test.expectedErrorCode, st.Message())
				}
			} else if test.expectedErrorCode != codes.OK {
				t.Errorf("SpawnObject(%v): OK, want %q.", request, test.expectedErrorCode)
			}
		})
	}
}

func TestProcessOutfeedByName(t *testing.T) {
	tests := []struct {
		name              string
		request           *outfeedpb.ProcessOutfeedRequest
		simRemoved        bool
		simErr            error
		expectedErrorCode codes.Code
		expectedRemoved   bool
	}{
		{
			name: "Removes by object_name without position",
			request: &outfeedpb.ProcessOutfeedRequest{
				ObjectName: "my_object",
			},
			simRemoved:        true,
			expectedErrorCode: codes.OK,
			expectedRemoved:   true,
		},
		{
			name: "Forwards removed=false from noop sim client",
			request: &outfeedpb.ProcessOutfeedRequest{
				ObjectName: "my_object",
			},
			simRemoved:        false,
			expectedErrorCode: codes.OK,
			expectedRemoved:   false,
		},
		{
			name: "Forwards NotFound from simulator without retrying",
			request: &outfeedpb.ProcessOutfeedRequest{
				ObjectName: "missing_object",
			},
			simErr:            status.Error(codes.NotFound, "not found"),
			expectedErrorCode: codes.NotFound,
		},
		{
			name: "Rejects object_name combined with position",
			request: &outfeedpb.ProcessOutfeedRequest{
				ObjectName: "my_object",
				Position:   &vecpb.Vector3{X: 1.0, Y: 2.0, Z: 3.0},
			},
			expectedErrorCode: codes.InvalidArgument,
		},
		{
			name: "Rejects object_name combined with prefix",
			request: &outfeedpb.ProcessOutfeedRequest{
				ObjectName: "my_object",
				Prefix:     "my_",
			},
			expectedErrorCode: codes.InvalidArgument,
		},
		{
			name:              "Rejects empty request",
			request:           &outfeedpb.ProcessOutfeedRequest{},
			expectedErrorCode: codes.InvalidArgument,
		},
	}

	for _, test := range tests {
		test := test
		t.Run(test.name, func(t *testing.T) {
			fakeSim := &fakeSimOutfeedService{removed: test.simRemoved, err: test.simErr}
			server, err := Create(fakeSim, time.Second, 5*time.Second)
			if err != nil {
				t.Fatalf("Create failed: %v", err)
			}
			resp, err := server.ProcessOutfeed(context.Background(), test.request)
			if got := status.Code(err); got != test.expectedErrorCode {
				t.Fatalf("ProcessOutfeed(%v): got code %v, want %v (err=%v)", test.request, got, test.expectedErrorCode, err)
			}
			if test.expectedErrorCode == codes.OK {
				if resp.GetRemoved() != test.expectedRemoved {
					t.Errorf("resp.GetRemoved() = %v, want %v", resp.GetRemoved(), test.expectedRemoved)
				}
				if fakeSim.lastReq.GetObjectName() != test.request.GetObjectName() {
					t.Errorf("forwarded ObjectName = %q, want %q", fakeSim.lastReq.GetObjectName(), test.request.GetObjectName())
				}
				if fakeSim.lastReq.GetPosition() != nil {
					t.Errorf("forwarded Position = %v, want nil", fakeSim.lastReq.GetPosition())
				}
			}
		})
	}
}
