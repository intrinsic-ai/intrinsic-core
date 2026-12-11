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

#ifndef INTRINSIC_LONGRUNNING_OPERATION_SCHEDULER_H_
#define INTRINSIC_LONGRUNNING_OPERATION_SCHEDULER_H_

#include <future>  // NOLINT(build/c++11)
#include <memory>
#include <optional>
#include <string>

#include "absl/base/thread_annotations.h"
#include "absl/container/flat_hash_map.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "absl/synchronization/mutex.h"
#include "google/longrunning/operations.pb.h"
#include "google/protobuf/any.pb.h"
#include "intrinsic/longrunning/cc/operation_scheduler_interface.h"

namespace intrinsic::longrunning {

// An implementation of OperationSchedulerInterface that maintains a scheduler
// for running operations.
class OperationScheduler : public OperationSchedulerInterface {
 public:
  OperationScheduler();
  ~OperationScheduler() override;

  absl::StatusOr<google::longrunning::Operation> AddOperation(
      absl::string_view operation_name,
      std::optional<google::protobuf::Any> custom_data,
      StatusFuncT<google::protobuf::Any> status_func,
      OperationFuncT<google::protobuf::Any> operation_func) override;

  absl::StatusOr<google::longrunning::ListOperationsResponse> ListOperations(
      const google::longrunning::ListOperationsRequest& list_operations_request)
      override ABSL_LOCKS_EXCLUDED(mutex_);

  absl::StatusOr<google::longrunning::Operation> GetOperation(
      const google::longrunning::GetOperationRequest& get_operation_request)
      override ABSL_LOCKS_EXCLUDED(mutex_);

  absl::Status DeleteOperation(
      const google::longrunning::DeleteOperationRequest&
          delete_operation_request) override ABSL_LOCKS_EXCLUDED(mutex_);

  absl::Status CancelOperation(
      const google::longrunning::CancelOperationRequest&
          cancel_operation_request) override ABSL_LOCKS_EXCLUDED(mutex_);

  // Blocks until the operation is done, cancelled, or `request.timeout()`
  // expires, then returns the latest state of the operation. An unset timeout
  // waits with no limit. If the timeout expires first, returns OK with `done`
  // set to false. Returns NOT_FOUND for unknown names before it validates the
  // timeout, and INVALID_ARGUMENT for a negative or invalid timeout.
  absl::StatusOr<google::longrunning::Operation> WaitOperation(
      const google::longrunning::WaitOperationRequest& request) override
      ABSL_LOCKS_EXCLUDED(mutex_);

 private:
  // Result type for a long running operations
  using OperationResult = absl::StatusOr<google::protobuf::Any>;

  // The state of one operation, shared between the scheduler and the worker
  // thread. Defined in the .cc file.
  class OperationState;

  // An entry in `active_operations_`. It owns the worker thread of one
  // operation. The worker only holds the shared state, so there is no
  // reference cycle between the future and the state.
  class OperationEntry {
   public:
    // Creates the state of `operation_name` and runs `operation_func` on a new
    // thread.
    static OperationEntry Start(
        std::string operation_name,
        std::optional<google::protobuf::Any> custom_data,
        StatusFuncT<google::protobuf::Any> status_func,
        OperationFuncT<google::protobuf::Any> operation_func);

    OperationEntry() = default;
    OperationEntry(OperationEntry&&) noexcept = default;
    OperationEntry& operator=(OperationEntry&&) noexcept = default;
    OperationEntry(const OperationEntry&) = delete;
    OperationEntry& operator=(const OperationEntry&) = delete;

    const std::shared_ptr<OperationState>& state() const { return state_; }

    // Cancels the operation if it has not returned a result yet.
    void Cancel() const;

    // Blocks until the worker thread returns.
    void WaitForWorker() const;

   private:
    // Destroying the future blocks until the worker returns, so never destroy
    // an entry while holding `mutex_`.
    std::future<void> worker_future_;
    std::shared_ptr<OperationState> state_;
  };

  // Returns the state of the operation named `operation_name`, or nullptr if
  // there is no such operation.
  std::shared_ptr<OperationState> FindOperationState(
      absl::string_view operation_name) ABSL_LOCKS_EXCLUDED(mutex_);

  absl::Mutex mutex_;

  // A map between unique operation identifiers and data associated with the
  // operation.
  absl::flat_hash_map<std::string, OperationEntry> active_operations_
      ABSL_GUARDED_BY(mutex_);
};

}  // namespace intrinsic::longrunning

#endif  // INTRINSIC_LONGRUNNING_OPERATION_SCHEDULER_H_
