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

// Package attachment implements the ObjectAttachment gRPC service for the
// spawner asset by forwarding updates to the platform simulation service.
package attachment

import (
	"context"
	"fmt"
	"time"

	"intrinsic/stats/go/telemetry"

	log "github.com/golang/glog"
	"google.golang.org/grpc"
	"google.golang.org/grpc/backoff"
	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/credentials/insecure"
	"google.golang.org/grpc/status"

	sstatepb "intrinsic/assets/services/proto/v1/service_state_go_proto"
	rcpb "intrinsic/resources/proto/runtime_context_go_proto"
	attachpb "intrinsic/simulation/resources/v1/object_attachment_go_proto"
	simfirstpartypb "intrinsic/simulation/service/proto/first_party/simulation_service_go_proto"
	simworldsyncpb "intrinsic/simulation/service/proto/v1/simulator_world_sync_go_proto"
)

// SimulatorUpdaterClient covers the first-party SimulationService RPC used to
// apply updates to the simulator.
type SimulatorUpdaterClient interface {
	UpdateSimulator(ctx context.Context, in *simfirstpartypb.UpdateSimulatorRequest, opts ...grpc.CallOption) (*simfirstpartypb.UpdateSimulatorResponse, error)
}

// ServiceStateProvider reports the spawner service's operational state.
type ServiceStateProvider interface {
	GetState(context.Context, *sstatepb.GetStateRequest) (*sstatepb.SelfState, error)
}

// Clients bundles the clients required to execute AttachObject in simulation.
// When IsNoop is true (e.g. on real hardware), AttachObject succeeds as a
// no-op.
type Clients struct {
	IsNoop     bool
	SimUpdater SimulatorUpdaterClient
}

func (c Clients) validate() error {
	if c.IsNoop {
		return nil
	}
	if c.SimUpdater == nil {
		return status.Error(codes.InvalidArgument, "Nonvalid simulator updater client")
	}
	return nil
}

// Server implements the ObjectAttachment gRPC service.
type Server struct {
	clients       Clients
	stateProvider ServiceStateProvider
}

// Create returns a new ObjectAttachment server backed by the given clients and
// service state provider.
func Create(clients Clients, stateProvider ServiceStateProvider) (*Server, error) {
	if err := clients.validate(); err != nil {
		return nil, err
	}
	if stateProvider == nil {
		return nil, status.Error(codes.InvalidArgument, "Nonvalid service state provider")
	}
	return &Server{
		clients:       clients,
		stateProvider: stateProvider,
	}, nil
}

// CreateForRuntimeContext connects to the platform simulation service when
// running in PHYSICS_SIM (or creates a no-op server otherwise) and returns a
// ready-to-register ObjectAttachment server.
func CreateForRuntimeContext(
	rc *rcpb.RuntimeContext,
	simServiceAddr string,
	retryInterval time.Duration,
	stateProvider ServiceStateProvider,
) (*Server, error) {
	if stateProvider == nil {
		return nil, status.Error(codes.InvalidArgument, "Nonvalid service state provider")
	}
	if rc.GetLevel() != rcpb.RuntimeContext_PHYSICS_SIM {
		log.Infof("Using noop sim attachment service.")
		return Create(Clients{IsNoop: true}, stateProvider)
	}
	if simServiceAddr == "" {
		return nil, status.Error(codes.InvalidArgument, "Simulation service address must not be empty")
	}

	log.Infof("Connecting to simulation service via: %s", simServiceAddr)
	connectParams := backoff.DefaultConfig
	connectParams.MaxDelay = retryInterval

	opts := append(telemetry.NewOtelGRPCClientOptions(),
		grpc.WithTransportCredentials(insecure.NewCredentials()),
		grpc.WithConnectParams(
			grpc.ConnectParams{
				Backoff:           connectParams,
				MinConnectTimeout: 1 * time.Second,
			},
		),
	)
	conn, err := grpc.NewClient(simServiceAddr, opts...)
	if err != nil {
		return nil, fmt.Errorf("grpc.NewClient(%q) failed: %w", simServiceAddr, err)
	}
	srv, err := Create(Clients{
		SimUpdater: simfirstpartypb.NewSimulationServiceClient(conn),
	}, stateProvider)
	if err != nil {
		conn.Close()
		return nil, err
	}
	return srv, nil
}

// AttachObject forwards an object attachment (or detachment when
// parent_object_name is "root") to the simulation service, which validates it
// and applies it to the simulator world and connected simulator. It is a no-op
// on real hardware and fails if the spawner is disabled.
func (s *Server) AttachObject(ctx context.Context, request *attachpb.AttachObjectRequest) (*attachpb.AttachObjectResponse, error) {
	if request == nil {
		return nil, status.Error(codes.InvalidArgument, "AttachObject request must not be nil")
	}
	st, err := s.stateProvider.GetState(ctx, &sstatepb.GetStateRequest{})
	if err != nil {
		return nil, err
	}
	if st.GetStateCode() != sstatepb.SelfState_STATE_CODE_ENABLED {
		return nil, status.Errorf(codes.FailedPrecondition, "Spawner is not enabled (state: %s)", st.GetStateCode())
	}
	if s.clients.IsNoop {
		return &attachpb.AttachObjectResponse{}, nil
	}
	if _, err := s.clients.SimUpdater.UpdateSimulator(ctx, &simfirstpartypb.UpdateSimulatorRequest{
		SimulatorUpdates: []*simworldsyncpb.WorldUpdate{{
			Update: &simworldsyncpb.WorldUpdate_AttachObject{
				AttachObject: &simworldsyncpb.AttachObjectUpdate{
					ObjectName:          request.GetObjectName(),
					ParentObjectName:    request.GetParentObjectName(),
					ParentEntityName:    request.ParentEntityName,
					ParentEntityTObject: request.GetParentEntityTObject(),
				},
			},
		}},
	}); err != nil {
		return nil, err
	}
	return &attachpb.AttachObjectResponse{}, nil
}
