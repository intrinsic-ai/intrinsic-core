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

#include "intrinsic/longrunning/cc/operation_scheduler.h"

#include <exception>
#include <future>  // NOLINT(build/c++11)
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_format.h"
#include "absl/strings/string_view.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "google/longrunning/operations.pb.h"
#include "google/protobuf/any.pb.h"
#include "google/rpc/status.pb.h"
#include "intrinsic/longrunning/cc/operation_context.h"
#include "intrinsic/longrunning/cc/operation_scheduler_interface.h"
#include "intrinsic/util/proto_time.h"
#include "intrinsic/util/status/status_conversion_rpc.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/util/thread/stop_token.h"

namespace intrinsic::longrunning {
namespace {

// Invokes `operation_func` and converts any thrown exception into an internal
// error so the operation does not remain unfinished when exceptions are
// enabled.
absl::StatusOr<google::protobuf::Any> InvokeOperationFunc(
    absl::string_view operation_name,
    const OperationSchedulerInterface::OperationFuncT<google::protobuf::Any>&
        operation_func,
    OperationContext context) {
#if defined(__cpp_exceptions)
  try {
    return operation_func(std::move(context));
  } catch (const std::exception& e) {
    return absl::InternalError(absl::StrCat(
        "Operation '", operation_name, "' threw an exception: ", e.what()));
  } catch (...) {
    return absl::InternalError(absl::StrCat("Operation '", operation_name,
                                            "' threw an unknown exception."));
  }
#else
  return operation_func(std::move(context));
#endif
}

}  // namespace

OperationScheduler::OperationScheduler() = default;
OperationScheduler::~OperationScheduler() {
  absl::flat_hash_map<std::string, OperationEntry> active_operations;
  {
    absl::MutexLock lock(mutex_);
    active_operations.swap(active_operations_);
  }
  for (const auto& [_, entry] : active_operations) {
    entry.Cancel();
  }
  for (const auto& [_, entry] : active_operations) {
    entry.WaitForWorker();
  }
}

// The state of one operation. It is shared between the scheduler and the
// worker thread, which calls Complete() when the operation function returns.
// Waiters block on `mu_` until the operation has a result or is cancelled.
class OperationScheduler::OperationState {
 public:
  OperationState(std::string name,
                 std::optional<google::protobuf::Any> custom_data,
                 absl::Time start_time,
                 StatusFuncT<google::protobuf::Any> status_func)
      : name_(std::move(name)),
        custom_data_(std::move(custom_data)),
        start_time_(start_time),
        status_func_(std::move(status_func)) {}

  // Returns a copy of the operation context for the worker thread. Copies
  // share the stop source and the progress state.
  OperationContext MakeWorkerContext() const { return operation_context_; }

  // Stores the value returned by the operation function and wakes up waiters.
  void Complete(OperationResult result) ABSL_LOCKS_EXCLUDED(mu_) {
    absl::MutexLock lock(mu_);
    result_ = std::move(result);
  }

  // Marks the operation as cancelled and requests the worker to stop. Does
  // nothing if the operation already returned a result.
  void CancelIfRunning() ABSL_LOCKS_EXCLUDED(mu_) {
    absl::MutexLock lock(mu_);
    // Cancelling a finished operation must not replace its result.
    if (!result_.has_value()) {
      cancelled_ = true;
      operation_context_.GetStopSource().request_stop();
    }
  }

  bool IsDoneOrCancelled() const ABSL_LOCKS_EXCLUDED(mu_) {
    absl::MutexLock lock(mu_);
    return IsDoneOrCancelledLocked();
  }

  // Blocks until the operation has a result, is cancelled, or `timeout`
  // expires.
  void Wait(absl::Duration timeout) const ABSL_LOCKS_EXCLUDED(mu_) {
    absl::MutexLock lock(mu_);
    mu_.AwaitWithTimeout(
        absl::Condition(this, &OperationState::IsDoneOrCancelledLocked),
        timeout);
  }

  // Builds the Operation proto. Calls the status function without holding
  // `mu_`.
  absl::StatusOr<google::longrunning::Operation> BuildOperation() const
      ABSL_LOCKS_EXCLUDED(mu_);

 private:
  bool IsDoneOrCancelledLocked() const ABSL_EXCLUSIVE_LOCKS_REQUIRED(mu_) {
    return result_.has_value() || cancelled_;
  }

  mutable absl::Mutex mu_;

  // The value returned by the operation function, once it has returned.
  std::optional<OperationResult> result_ ABSL_GUARDED_BY(mu_);

  // True if the operation was cancelled before it returned a result.
  bool cancelled_ ABSL_GUARDED_BY(mu_) = false;

  // The fields below are set by the constructor and never written again, so
  // they are read without holding `mu_`.
  const std::string name_;

  // User specified custom data that is passed to the status function.
  const std::optional<google::protobuf::Any> custom_data_;

  // Timestamp when this operation was submitted.
  const absl::Time start_time_;

  // Operation context for worker cancellation and progress reporting.
  OperationContext operation_context_;

  // The status function used to gauge how the long running operation is doing
  // and what the progress might be.
  const StatusFuncT<google::protobuf::Any> status_func_;
};

absl::StatusOr<google::longrunning::Operation>
OperationScheduler::OperationState::BuildOperation() const {
  google::longrunning::Operation result_operation;
  result_operation.set_name(name_);

  INTR_ASSIGN_OR_RETURN(
      *result_operation.mutable_metadata(),
      status_func_(start_time_, custom_data_, operation_context_));

  absl::MutexLock lock(mu_);
  // The operation may still be running even though it is cancelled. We set the
  // result respective error state in any case.
  if (cancelled_) {
    *result_operation.mutable_error() =
        SaveStatusAsRpcStatus(absl::CancelledError(
            absl::StrFormat("The Operation '%s' has been cancelled.", name_)));
    result_operation.set_done(true);
  } else if (result_.has_value()) {
    if (result_->ok()) {
      *result_operation.mutable_response() = **result_;
    } else {
      *result_operation.mutable_error() =
          SaveStatusAsRpcStatus(result_->status());
    }
    result_operation.set_done(true);
  }

  return result_operation;
}

OperationScheduler::OperationEntry OperationScheduler::OperationEntry::Start(
    std::string operation_name,
    std::optional<google::protobuf::Any> custom_data,
    StatusFuncT<google::protobuf::Any> status_func,
    OperationFuncT<google::protobuf::Any> operation_func) {
  OperationEntry entry;
  entry.state_ =
      std::make_shared<OperationState>(operation_name, std::move(custom_data),
                                       absl::Now(), std::move(status_func));
  entry.worker_future_ = std::async(
      std::launch::async,
      [state = entry.state_, operation_name = std::move(operation_name),
       operation_func = std::move(operation_func)]() {
        state->Complete(InvokeOperationFunc(operation_name, operation_func,
                                            state->MakeWorkerContext()));
      });
  return entry;
}

void OperationScheduler::OperationEntry::Cancel() const {
  if (state_ != nullptr) {
    state_->CancelIfRunning();
  }
}

void OperationScheduler::OperationEntry::WaitForWorker() const {
  if (worker_future_.valid()) {
    worker_future_.wait();
  }
}

std::shared_ptr<OperationScheduler::OperationState>
OperationScheduler::FindOperationState(absl::string_view operation_name) {
  absl::MutexLock lock(mutex_);
  const auto itr = active_operations_.find(operation_name);
  if (itr == active_operations_.end()) {
    return nullptr;
  }
  return itr->second.state();
}

absl::StatusOr<google::longrunning::Operation> OperationScheduler::AddOperation(
    absl::string_view operation_name,
    std::optional<google::protobuf::Any> custom_data,
    OperationScheduler::StatusFuncT<google::protobuf::Any> status_func,
    OperationScheduler::OperationFuncT<google::protobuf::Any> operation_func) {
  std::shared_ptr<OperationState> state;
  {
    absl::MutexLock lock(mutex_);
    if (active_operations_.contains(operation_name)) {
      return absl::AlreadyExistsError(absl::StrCat(
          "Operation with the name '", operation_name, "' already exists"));
    }

    OperationEntry entry = OperationEntry::Start(
        std::string(operation_name), std::move(custom_data),
        std::move(status_func), std::move(operation_func));
    state = entry.state();
    active_operations_.emplace(operation_name, std::move(entry));
  }

  // Give short operations a chance to finish before the first response.
  state->Wait(absl::Milliseconds(10));

  INTR_ASSIGN_OR_RETURN(google::longrunning::Operation operation,
                        state->BuildOperation(), _.LogError());
  return operation;
}

absl::StatusOr<google::longrunning::ListOperationsResponse>
OperationScheduler::ListOperations(
    const google::longrunning::ListOperationsRequest& list_operations_request) {
  if (!list_operations_request.name().empty()) {
    return absl::UnimplementedError(
        "Parent name of operations during ListOperations() is not supported.");
  }
  if (!list_operations_request.filter().empty()) {
    return absl::UnimplementedError(
        "Filtering of operations during ListOperations() is not supported.");
  }
  if (list_operations_request.page_size() != 0 ||
      !list_operations_request.page_token().empty()) {
    return absl::UnimplementedError(
        "Pagination of operations during ListOperations() is not supported.");
  }

  std::vector<std::shared_ptr<OperationState>> states;
  {
    absl::MutexLock lock(mutex_);
    states.reserve(active_operations_.size());
    for (const auto& [_, entry] : active_operations_) {
      states.push_back(entry.state());
    }
  }

  google::longrunning::ListOperationsResponse list_operations_response;
  for (const std::shared_ptr<OperationState>& state : states) {
    INTR_ASSIGN_OR_RETURN(*list_operations_response.add_operations(),
                          state->BuildOperation());
  }

  return std::move(list_operations_response);
}

absl::StatusOr<google::longrunning::Operation> OperationScheduler::GetOperation(
    const google::longrunning::GetOperationRequest& get_operation_request) {
  const auto& op_name = get_operation_request.name();
  const std::shared_ptr<OperationState> state = FindOperationState(op_name);
  if (state == nullptr) {
    return absl::NotFoundError(
        absl::StrFormat("Operation '%s' not found.", op_name));
  }

  INTR_ASSIGN_OR_RETURN(auto get_operation_response, state->BuildOperation(),
                        _.LogError());
  return std::move(get_operation_response);
}

absl::Status OperationScheduler::DeleteOperation(
    const google::longrunning::DeleteOperationRequest&
        delete_operation_request) {
  const std::shared_ptr<OperationState> state =
      FindOperationState(delete_operation_request.name());
  if (state == nullptr) {
    return absl::NotFoundError(
        absl::StrFormat("Cannot delete unknown operation '%s'.",
                        delete_operation_request.name()));
  }

  // The check below ensures that DeleteOperation() does not block by
  // skipping still running operations.
  if (!state->IsDoneOrCancelled()) {
    return absl::InvalidArgumentError(
        absl::StrFormat("The Operation '%s' is still running. Only "
                        "cancelled operations can be deleted.",
                        delete_operation_request.name()));
  }

  // Destroying the extracted node waits for its worker, so it happens after
  // `mutex_` is released.
  const auto deleted_entry = [this, &delete_operation_request, &state]()
      -> absl::flat_hash_map<std::string, OperationEntry>::node_type {
    absl::MutexLock lock(mutex_);
    const auto it = active_operations_.find(delete_operation_request.name());
    if (it == active_operations_.end() || it->second.state() != state) {
      return {};
    }
    return active_operations_.extract(it);
  }();
  if (deleted_entry.empty()) {
    return absl::NotFoundError(
        absl::StrFormat("Cannot delete unknown operation '%s'.",
                        delete_operation_request.name()));
  }
  return absl::OkStatus();
}

absl::Status OperationScheduler::CancelOperation(
    const google::longrunning::CancelOperationRequest&
        cancel_operation_request) {
  const std::shared_ptr<OperationState> state =
      FindOperationState(cancel_operation_request.name());
  if (state == nullptr) {
    return absl::NotFoundError(
        absl::StrFormat("Cannot cancel unknown operation '%s'.",
                        cancel_operation_request.name()));
  }

  state->CancelIfRunning();
  return absl::OkStatus();
}

absl::StatusOr<google::longrunning::Operation>
OperationScheduler::WaitOperation(
    const google::longrunning::WaitOperationRequest& request) {
  // Look up the name before validating the timeout, so that a proxy that fans
  // out to several schedulers gets NOT_FOUND from the ones that do not own the
  // operation.
  const std::shared_ptr<OperationState> state =
      FindOperationState(request.name());
  if (state == nullptr) {
    return absl::NotFoundError(
        absl::StrFormat("Operation '%s' not found.", request.name()));
  }

  absl::Duration timeout = absl::InfiniteDuration();
  if (request.has_timeout()) {
    INTR_ASSIGN_OR_RETURN(
        timeout, ToAbslDurationRejectNegative(request.timeout()),
        _ << "Invalid timeout for operation '" << request.name() << "'");
  }

  // An expired timeout is not an error: the caller gets the latest state.
  state->Wait(timeout);
  return state->BuildOperation();
}

}  // namespace intrinsic::longrunning
