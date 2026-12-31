#include "third_party/abb_hardware_module/abb_hwm/digital_io/rws_signal_api.h"

#include <memory>
#include <optional>
#include <regex>
#include <string>
#include <utility>
#include <vector>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "absl/time/time.h"
#include "intrinsic/util/status/status_macros.h"
#include "third_party/abb_hardware_module/abb_hwm/rws_client.h"

namespace abb_hardware_module {

namespace {

// Signal subscriptions accept priority 2, the highest (lowest latency).
constexpr int kSubscriptionPriority = 2;
constexpr absl::string_view kSubscriptionProtocol = "rws_subscription";

// RwsSignalApi on top of an RwsClient that is used for nothing else.
class RwsClientSignalApi final : public RwsSignalApi {
 public:
  explicit RwsClientSignalApi(std::unique_ptr<RwsClient> client)
      : client_(std::move(client)) {}

  ~RwsClientSignalApi() override {
    socket_.reset();
    if (subscription_id_.has_value()) {
      if (absl::Status status = client_->DeleteSubscription(*subscription_id_);
          !status.ok()) {
        LOG(WARNING) << "Failed to delete RWS subscription: " << status;
      }
    }
    if (absl::Status status = client_->Logout(); !status.ok()) {
      LOG(WARNING) << "Failed to log out of RWS: " << status;
    }
  }

  absl::Status Init() { return client_->Init(); }

  absl::StatusOr<bool> GetSignal(absl::string_view name) override {
    INTR_ASSIGN_OR_RETURN(RwsSignalInfo info, client_->GetSignalInfo(name));
    if (info.lvalue != "0" && info.lvalue != "1") {
      return absl::InternalError(absl::StrCat(
          "Signal ", name, " has non-digital value ", info.lvalue));
    }
    return info.lvalue == "1";
  }

  absl::Status SetSignal(absl::string_view name, bool value) override {
    return client_->SetSignal(name, value ? "1" : "0");
  }

  absl::Status Subscribe(const std::vector<std::string>& names) override {
    if (subscription_id_.has_value()) {
      return absl::FailedPreconditionError("Already subscribed.");
    }
    std::vector<std::string> resources;
    for (const std::string& name : names) {
      resources.push_back(
          absl::StrCat("/rw/iosystem/signals/", name, ";state"));
    }
    INTR_ASSIGN_OR_RETURN(
        RwsSubscription subscription,
        client_->CreateSubscription(resources, kSubscriptionPriority));
    subscription_id_ = subscription.id;
    INTR_ASSIGN_OR_RETURN(socket_,
                          client_->OpenWebSocket(subscription.socket_path,
                                                 kSubscriptionProtocol));
    return absl::OkStatus();
  }

  absl::StatusOr<std::vector<RwsSignalEvent>> WaitForEvents(
      absl::Duration timeout) override {
    if (socket_ == nullptr) {
      return absl::FailedPreconditionError("Not subscribed.");
    }
    INTR_ASSIGN_OR_RETURN(std::optional<std::string> message,
                          socket_->Receive(timeout));
    if (!message.has_value()) {
      return std::vector<RwsSignalEvent>();
    }
    return ParseSignalStateEvents(*message);
  }

 private:
  std::unique_ptr<RwsClient> client_;
  std::optional<std::string> subscription_id_;
  // Destroyed before `client_` ends the session.
  std::unique_ptr<RwsWebSocket> socket_;
};

}  // namespace

absl::StatusOr<std::unique_ptr<RwsSignalApi>> ConnectRwsSignalApi(
    absl::string_view ip, int port) {
  // Owned by the API object from the start, so that the session is ended even
  // if Init fails after the controller has accepted the session.
  auto api = std::make_unique<RwsClientSignalApi>(
      std::make_unique<RwsClient>(absl::StrCat("https://", ip, ":", port)));
  INTR_RETURN_IF_ERROR(api->Init());
  return api;
}

std::vector<RwsSignalEvent> ParseSignalStateEvents(absl::string_view message) {
  // Each event is a list item like:
  // <li class="ios-signalstate-ev" title="DI1"> ... <span
  // class="lvalue">1</span> ... </li>
  static const std::regex* const kEventRegex = new std::regex(
      R"re(<li class="ios-signalstate-ev" title="([^"]+)">[\s\S]*?<span class="lvalue">([01])</span>)re");
  std::vector<RwsSignalEvent> events;
  const std::string text(message);
  for (auto it = std::sregex_iterator(text.begin(), text.end(), *kEventRegex);
       it != std::sregex_iterator(); ++it) {
    events.push_back(
        RwsSignalEvent{.name = (*it)[1].str(), .value = (*it)[2].str() == "1"});
  }
  return events;
}

}  // namespace abb_hardware_module
