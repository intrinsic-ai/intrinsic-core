#include "third_party/abb_hardware_module/abb_hwm/egm_server.h"

#include <algorithm>
#include <array>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/icon/utils/realtime_status_or.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/util/thread/rt_thread.h"
#include "intrinsic/util/thread/thread.h"
#include "third_party/abb_egm/egm.pb.h"
#include "third_party/abb_hardware_module/abb_hwm/egm_data.h"
#include "third_party/abb_hardware_module/abb_hwm/egm_serialization.h"
#include "third_party/abb_hardware_module/abb_hwm/udp_server.h"

namespace abb_hardware_module {

constexpr absl::Duration kEgmLinkStatsPeriod = absl::Seconds(10);
// Upper limits of the arrival gap buckets in EgmLinkStats.
constexpr std::array<int, 5> kArrivalGapLimitsMs = {6, 12, 20, 40, 100};

// "<=6/12/20/40/100/>100", derived from kArrivalGapLimitsMs so the printed
// labels can't drift out of sync with it.
std::string ArrivalGapBucketLabels() {
  std::vector<std::string> labels;
  labels.push_back(absl::StrCat("<=", kArrivalGapLimitsMs.front()));
  for (size_t i = 1; i < kArrivalGapLimitsMs.size(); ++i) {
    labels.push_back(absl::StrCat(kArrivalGapLimitsMs[i]));
  }
  labels.push_back(absl::StrCat(">", kArrivalGapLimitsMs.back()));
  return absl::StrJoin(labels, "/");
}

intrinsic::icon::RealtimeStatusOr<egm_data::EgmRobot>
EgmServer::GetDataFromRobot() {
  egm_data::EgmRobot* egm_robot = nullptr;
  from_robot_.GetActiveBuffer(&egm_robot);
  if (egm_robot == nullptr || !egm_robot->header.has_value()) {
    return intrinsic::icon::RealtimeStatus(absl::StatusCode::kUnavailable,
                                           "No EgmRobot message available.");
  }
  // Since the `RealtimeStatusOr` contains Eigen types and std::optional,
  // `IsCopyable` evaluates to false and the constructor of `RealtimeStatusOr`
  // requires an rvalue type. As `GetDataFromRobot` is expected to return valid
  // data when called repeatedly without an update from the robot, we can't move
  // it and have to create an explicit copy of the stack-allocated data
  // structure.
  egm_data::EgmRobot explicit_copy{*egm_robot};
  return std::move(explicit_copy);
}

void EgmServer::SetDataToRobot(const egm_data::EgmSensor& egm_sensor) {
  egm_data::EgmSensor* free_buffer = to_robot_.GetFreeBuffer();
  *free_buffer = egm_sensor;
  to_robot_.CommitFreeBuffer();
}

std::string EgmServer::HandleEgmMessage(const std::string& message) {
  abb::egm::EgmRobot egm_robot_proto;
  egm_robot_proto.ParseFromString(message);
  RecordLinkStats(egm_robot_proto.header(), absl::Now());
  egm_data::EgmRobot* egm_robot = from_robot_.GetFreeBuffer();
  FromProto(egm_robot_proto, egm_robot);
  from_robot_.CommitFreeBuffer();

  egm_data::EgmSensor* egm_sensor = nullptr;
  to_robot_.GetActiveBuffer(&egm_sensor);
  if (egm_sensor != nullptr && egm_sensor->header.has_value()) {
    abb::egm::EgmSensor egm_sensor_proto;
    ToProto(*egm_sensor, &egm_sensor_proto);
    return egm_sensor_proto.SerializeAsString();
  }
  return "";
}

void EgmServer::RecordLinkStats(const abb::egm::EgmHeader& header,
                                absl::Time arrival) {
  EgmLinkStats& stats = link_stats_;
  if (stats.last_arrival != absl::InfinitePast()) {
    const absl::Duration arrival_gap = arrival - stats.last_arrival;
    stats.max_arrival_gap = std::max(stats.max_arrival_gap, arrival_gap);
    size_t bucket = 0;
    while (bucket < kArrivalGapLimitsMs.size() &&
           arrival_gap > absl::Milliseconds(kArrivalGapLimitsMs[bucket])) {
      ++bucket;
    }
    ++stats.arrival_gap_counts[bucket];
    stats.max_send_time_gap_ms = std::max(
        stats.max_send_time_gap_ms, header.tm() - stats.last_send_time_ms);
    const int32_t seqno_step = SignedSeqnoStep(header.seqno(), stats.last_seqno);
    if (seqno_step > 0) {
      stats.max_seqno_step =
          std::max(stats.max_seqno_step, static_cast<uint32_t>(seqno_step));
    }
  }
  if (stats.window_start == absl::InfinitePast()) stats.window_start = arrival;
  ++stats.messages;
  stats.last_arrival = arrival;
  stats.last_send_time_ms = header.tm();
  stats.last_seqno = header.seqno();

  if (arrival - stats.window_start >= kEgmLinkStatsPeriod) {
    LOG(INFO) << "EGM link, last "
              << absl::FormatDuration(arrival - stats.window_start) << ": "
              << stats.messages << " messages; max gap between messages: "
              << absl::ToDoubleMilliseconds(stats.max_arrival_gap)
              << " ms arrival, " << stats.max_send_time_gap_ms
              << " ms controller send time, " << stats.max_seqno_step
              << " sequence numbers; arrival gaps " << ArrivalGapBucketLabels()
              << " ms: " << absl::StrJoin(stats.arrival_gap_counts, "/");
    stats.window_start = arrival;
    stats.messages = 0;
    stats.max_arrival_gap = absl::ZeroDuration();
    stats.max_send_time_gap_ms = 0;
    stats.max_seqno_step = 0;
    stats.arrival_gap_counts = {};
  }
}

absl::Status EgmServer::Init() {
  LOG(INFO) << "Initializing EGM Server..";
  INTR_RETURN_IF_ERROR(udp_server_->Init([this](const std::string& message) {
    return HandleEgmMessage(message);
  }));
  LOG(INFO) << "Starting EGM Communication Thread..";
  INTR_ASSIGN_OR_RETURN(abb_communication_thread_,
                        CreateRealtimeCapableThread(
                            thread_options_, [this]() { udp_server_->run(); }));
  LOG(INFO) << "EGM Server Initialized.";
  return absl::OkStatus();
}

void EgmServer::Stop() {
  udp_server_->Stop();
  // Stop() is called by Shutdown and again by the destructor; join only once.
  if (abb_communication_thread_.joinable()) {
    abb_communication_thread_.join();
  }
}

absl::StatusOr<std::unique_ptr<EgmServer>> CreateEgmServer(
    const std::string& allowed_client_ip, int port) {
  std::unique_ptr<UDPServer> udp_server =
      std::make_unique<UDPServer>(allowed_client_ip, port);
  std::unique_ptr<EgmServer> egm_server =
      std::make_unique<EgmServer>(std::move(udp_server));
  INTR_RETURN_IF_ERROR(egm_server->Init()).LogError().SetPrepend()
      << "Failed to initialize the EGM server: ";
  return egm_server;
}

}  // namespace abb_hardware_module
