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

// The hot_shared_state_main command launches a standalone process for the hot shared state (HSS)
// service.
package main

import (
	"context"
	"flag"
	"fmt"
	"net"
	"os"
	"os/signal"

	"intrinsic/kubernetes/data_store/bolt_adapter/boltadapter"
	"intrinsic/kubernetes/data_store/clusterservice"
	"intrinsic/kubernetes/intrinsic"
	"intrinsic/stats/go/telemetry"
	"intrinsic/storage/hot_shared_state/hotsharedstateservice"
	"intrinsic/storage/hot_shared_state/onpreminit"

	log "github.com/golang/glog"
	bolt "go.etcd.io/bbolt"
	"golang.org/x/sys/unix"
	"google.golang.org/grpc"
	"google.golang.org/grpc/credentials/insecure"
	"google.golang.org/grpc/reflection"
	"google.golang.org/protobuf/proto"

	idbcsgrpcpb "intrinsic/kubernetes/data_store/proto/cluster_service_go_proto"
	casgrpcpb "intrinsic/storage/content_addressable_storage/proto/cas_service_go_proto"
	applicationgrpcpb "intrinsic/storage/hot_shared_state/proto/application_service_go_proto"
	clustergrpcpb "intrinsic/storage/hot_shared_state/proto/v1/cluster_service_go_proto"
	resourcesetgrpcpb "intrinsic/storage/hot_shared_state/proto/v1/resource_set_service_go_proto"
)

const maxRecvMsgBytes = 1024 * 1024 * 1024

var (
	clusterName             = flag.String("cluster_name", "", "Cluster name for GetCurrent*. Leave empty if there is no current cluster.")
	boltPath                = flag.String("bolt_path", "", "Path to the BoltDB file.")
	cloudIntrinsicDBAddress = flag.String("cloud_intrinsic_db_address", "", "Address of the cloud IntrinsicDB deployment.")
	pdfAddress              = flag.String("polymorphic_data_frontend_address", "", "Address of the onprem polymorphic data frontend.")
	portHSS                 = flag.Int("port", 0, "The hot shared state server port")
	portIntrinsicDB         = flag.Int("port_intrinsic_db", 0, "Deprecated: unused; HSS no longer serves IntrinsicDB ClusterService.")
	// Temp flag for disabling the cluster doc backup
	disableClusterDocBackup = flag.Bool("disable_cluster_doc_backup", false, "Whether to disable the cluster doc backup (b/330691458).")

	// Tracing flags.
	traceProbability  = flag.Float64("trace_probability", 0.0, "The fraction of requests to upload to Stackdriver Trace.")
	prometheusPort    = flag.Int64("opencensus_metrics_port", 9101, "Which port to serve the prometheus endpoint on.")
	opencensusTracing = flag.Bool("opencensus_tracing", false, "Whether to send traces to opencensus.")
)

// localOnpremClusterClient calls the BoltDB-backed onprem handlers of
// [clusterservice.ClusterService] in-process without serving the Firestore-backed
// ClusterService RPCs over gRPC.
type localOnpremClusterClient struct {
	cs *clusterservice.ClusterService
}

func (c *localOnpremClusterClient) GetClusterOnprem(ctx context.Context, in *idbcsgrpcpb.GetClusterRequest, _ ...grpc.CallOption) (*idbcsgrpcpb.GetClusterResponse, error) {
	return c.cs.GetClusterOnprem(ctx, in)
}

func (c *localOnpremClusterClient) SetClusterOnprem(ctx context.Context, in *idbcsgrpcpb.SetClusterRequest, _ ...grpc.CallOption) (*idbcsgrpcpb.SetClusterResponse, error) {
	// Clone the request so in-place mutations inside SetClusterOnprem (onIngress
	// and metadata fields) cannot affect the caller, matching gRPC isolation.
	return c.cs.SetClusterOnprem(ctx, proto.Clone(in).(*idbcsgrpcpb.SetClusterRequest))
}

func openOnpremClusterStore(ctx context.Context, boltPath string) (*localOnpremClusterClient, *boltadapter.BoltAdapter, error) {
	boltOpts := bolt.DefaultOptions
	boltOpts.FreelistType = bolt.FreelistMapType
	bdb, err := boltadapter.BoltForceOpen(boltPath, 0o600, boltOpts)
	if err != nil {
		return nil, nil, fmt.Errorf("cannot open BoltDB volume at %q: %w", boltPath, err)
	}
	log.InfoContextf(ctx, "Opened BoltDB volume at %q", boltPath)
	ba := boltadapter.New(bdb)
	return &localOnpremClusterClient{cs: clusterservice.New(nil, ba, "")}, ba, nil
}

func startHSS(ctx context.Context, hssPort int, onpremClusterC *localOnpremClusterClient, cloudAddress, casAddress, cluster string, disableClusterDocBackup bool, errors chan<- error) *grpc.Server {
	log.InfoContext(ctx, "Using hot shared state service.")


	var casC casgrpcpb.ContentAddressableStorageServiceClient
	if casAddress != "" {
		log.InfoContextf(ctx, "Connecting to CAS service %q", casAddress)
		casOpts := append(telemetry.NewOtelGRPCClientOptions(),
			grpc.WithTransportCredentials(insecure.NewCredentials()),
		)
		casConn, err := grpc.NewClient(casAddress, casOpts...)
		if err != nil {
			log.ExitContextf(ctx, "Failed to establish connection to the CAS service %q: %v", casAddress, err)
		}
		casC = casgrpcpb.NewContentAddressableStorageServiceClient(casConn)
	} else {
		log.InfoContextf(ctx, "CAS client not initialized, diagnostics upload will be unavailable.")
	}

	lis, err := net.Listen("tcp", fmt.Sprintf("0.0.0.0:%d", hssPort))
	if err != nil {
		log.ErrorContextf(ctx, "Failed to listen: %v", err)
	}
	serverOpts := append(telemetry.NewOtelGRPCServerOptions(),
		grpc.MaxRecvMsgSize(maxRecvMsgBytes),
	)
	grpcServer := grpc.NewServer(serverOpts...)
	opts := hotsharedstateservice.DefaultOptions()
	opts.ClusterName = cluster
	opts.DisableClusterDocBackup = disableClusterDocBackup

	hssSvc := hotsharedstateservice.New(opts, onpremClusterC, nil, casC)
	applicationgrpcpb.RegisterHotSharedStateApplicationServiceServer(grpcServer, hssSvc)
	clustergrpcpb.RegisterHotSharedStateClusterServiceServer(grpcServer, hssSvc)
	resourcesetgrpcpb.RegisterHotSharedStateResourceSetServiceServer(grpcServer, hssSvc)
	if err := onpreminit.InitCurrentCluster(ctx, onpremClusterC, nil, hssSvc, cluster); err != nil {
		log.ErrorContextf(ctx, "Could not initialize the current cluster: %v", err)
	}
	reflection.Register(grpcServer)
	log.InfoContextf(ctx, "Starting HSS service at %q", lis.Addr())
	go func() {
		if err := grpcServer.Serve(lis); err != nil {
			errors <- err
		}
	}()
	return grpcServer
}

func main() {
	intrinsic.Init()
	if *boltPath == "" {
		log.Exitf("--bolt_path must be specified.")
	}
	if *portIntrinsicDB != 0 {
		log.Warning("--port_intrinsic_db is deprecated and ignored; HSS no longer serves IntrinsicDB ClusterService.")
	}

	errors := make(chan error, 1)
	sigs := make(chan os.Signal, 1)
	signal.Notify(sigs, unix.SIGTERM)

	// Set up and serve telemetry.
	// The returned object could be used to implement a graceful shutdown.
	telemetry.Initialize(
		telemetry.WithTracing(*opencensusTracing), // on-prem!
		telemetry.WithProbability(*traceProbability),
		telemetry.EnableMetrics(*prometheusPort),
	)

	ctx := context.Background()

	onpremClusterC, ba, err := openOnpremClusterStore(ctx, *boltPath)
	if err != nil {
		log.ExitContext(ctx, err)
	}

	grpcServer := startHSS(ctx, *portHSS, onpremClusterC, *cloudIntrinsicDBAddress, *pdfAddress, *clusterName, *disableClusterDocBackup, errors)

	select {
	case <-sigs:
		grpcServer.Stop()
		if err := ba.Close(); err != nil {
			log.FatalContextf(ctx, "Shutting down due to an error closing BoltDB: %v", err)
		}
		log.InfoContext(ctx, "Shutting down cleanly.")
		os.Exit(0)
	case err := <-errors:
		if closeErr := ba.Close(); closeErr != nil {
			log.ErrorContextf(ctx, "Failed to close BoltDB: %v", closeErr)
		}
		log.FatalContextf(ctx, "Shutting down due to an error: %v", err)
	}
}
