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

#include "intrinsic/icon/hardware_modules/fanuc/fanuc_ftp_client.h"

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/log/log.h"
#include "absl/memory/memory.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/ascii.h"
#include "absl/strings/match.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_replace.h"
#include "absl/strings/str_split.h"
#include "absl/strings/string_view.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "absl/types/span.h"
#include "intrinsic/icon/utils/tcp_server_client.h"
#include "intrinsic/util/status/annotate.h"
#include "intrinsic/util/status/status_macros.h"
#include "re2/re2.h"

namespace fanuc {

namespace {

// Codes from RFC 959 File Transfer Protocol
// (https://www.rfc-editor.org/rfc/rfc959.html#section-3.1).
constexpr absl::string_view kFtpGenericOkResponse = "200";
constexpr absl::string_view kFtpServiceReadyResponse = "220";
constexpr absl::string_view kFtpQuitResponse = "221";
constexpr absl::string_view kFtpUserOkResponse = "230";
constexpr absl::string_view kFtpPassiveModeOkResponse = "227";
constexpr absl::string_view kFtpFileOkResponse = "150";
constexpr absl::string_view kFtpFileUnavailableResponse = "550";
constexpr absl::string_view kFtpFileDeletedResponse = "250";
constexpr absl::string_view kFtpFileSizeOkResponse = "213";
constexpr absl::string_view kFileActionSuccessfulResponse = "226";
constexpr absl::string_view kDirectoryCreatedResponse = "257";
constexpr absl::string_view kDirectoryChangedResponse = "250";
constexpr absl::string_view kArgumentSyntaxError = "501";

}  // namespace

// A wrapper around a TcpClient that buffers the FTP responses from the FTP
// server since multiple responses can arrive at once. All FTP responses are
// separated by `\r\n`. Not suitable for an FTP data connection!
class BufferedFtpResponseClient {
 public:
  explicit BufferedFtpResponseClient(intrinsic::icon::TcpClient&& client,
                                     bool verbose, absl::Duration timeout)
      : client_(
            std::make_unique<intrinsic::icon::TcpClient>(std::move(client))),
        timeout_(timeout),
        verbose_(verbose) {}

  // If available, returns the next response, separated by `\r\n`, immediately.
  // Otherwise, receives the next response from the server.
  //
  // This function is thread-safe.
  //
  // Returns `InternalError` if no `\r\n` was found in the response.
  absl::StatusOr<std::string> ReceiveNextResponse();

  // Returns the underlying TcpClient.
  intrinsic::icon::TcpClient& GetClient() { return *client_; }

 private:
  std::unique_ptr<intrinsic::icon::TcpClient> client_;
  const absl::Duration timeout_;
  const bool verbose_;
  absl::Mutex mutex_;
  std::string response_stream_ ABSL_GUARDED_BY(mutex_);
};

absl::StatusOr<std::string> BufferedFtpResponseClient::ReceiveNextResponse() {
  absl::MutexLock lock(mutex_);
  auto extract_response =
      [verbose = verbose_](
          std::string& response_stream) -> absl::StatusOr<std::string> {
    auto it = response_stream.find("\r\n");
    if (it == std::string::npos) {
      return absl::InternalError(absl::StrCat(
          "Received response stream without newline characters `\\r\\n`: '",
          response_stream, "'."));
    }
    auto front = response_stream.substr(0, it);
    response_stream.erase(0, front.size() + 2);
    if (verbose) {
      LOG(INFO) << "Received: " << front;
    }
    return front;
  };

  if (!response_stream_.empty()) {
    return extract_response(response_stream_);
  }
  std::string str_buffer(1024, '\0');
  size_t bytes_received = 0;
  INTR_RETURN_IF_ERROR(client_->Receive(
      timeout_, false, 0,
      absl::MakeSpan(reinterpret_cast<uint8_t*>(str_buffer.data()),
                     str_buffer.size()),
      bytes_received));
  str_buffer.resize(bytes_received);
  response_stream_ += str_buffer;
  return extract_response(response_stream_);
}

namespace {

absl::Status SendString(intrinsic::icon::TcpClient& client,
                        const FtpClient::FtpClientOptions& options,
                        absl::string_view command) {
  if (options.verbose) {
    LOG(INFO) << "Sending command: " << command;
  }
  return client.Send(
      absl::MakeSpan(reinterpret_cast<const uint8_t*>(command.data()),
                     command.size()),
      0);
}

absl::StatusOr<std::string> SendCommandAndCheckResponse(
    BufferedFtpResponseClient& client,
    const FtpClient::FtpClientOptions& options, absl::string_view command,
    absl::string_view expected_response_prefix) {
  INTR_RETURN_IF_ERROR(SendString(client.GetClient(), options, command));
  INTR_ASSIGN_OR_RETURN(auto response, client.ReceiveNextResponse());
  if (!absl::StartsWith(response, expected_response_prefix)) {
    return absl::InternalError(
        absl::StrCat("Expected prefix: '", expected_response_prefix,
                     "' - Received instead: '", response, "'"));
  }
  return response;
}
}  // namespace

FtpClient::FtpClient(const FtpClient::FtpClientOptions& options)
    : options_(options) {}

FtpClient::~FtpClient() {
  if (command_client_ != nullptr) {
    auto status = SendCommandAndCheckResponse(*command_client_, options_,
                                              "QUIT\r\n", kFtpQuitResponse);
    if (!status.ok()) {
      LOG(WARNING) << "Failed to quit FTP server: " << status.status();
    }
  }
}

absl::StatusOr<std::unique_ptr<FtpClient>> FtpClient::Create(
    const FtpClient::FtpClientOptions& options) {
  auto client = absl::WrapUnique(new FtpClient(options));
  INTR_RETURN_IF_ERROR(client->Connect());
  return client;
}

absl::Status FtpClient::Connect() {
  if (options_.host.empty()) {
    return absl::InvalidArgumentError("FTP hostname/IP must be set.");
  }
  intrinsic::icon::TcpClient client(options_.host, options_.port, "FTP");
  INTR_RETURN_IF_ERROR(client.Connect(options_.timeout));
  auto buffered_client = std::make_unique<BufferedFtpResponseClient>(
      std::move(client), options_.verbose, options_.timeout);
  INTR_ASSIGN_OR_RETURN(auto connection_response,
                        buffered_client->ReceiveNextResponse());
  // 220 means "Service ready for new user."
  if (!absl::StartsWith(connection_response, kFtpServiceReadyResponse)) {
    return absl::InternalError(
        absl::StrCat("Expected prefix '", kFtpServiceReadyResponse,
                     "' - Received instead: '", connection_response,
                     "' when trying to connect to FTP server."));
  }

  INTR_RETURN_IF_ERROR(
      SendString(buffered_client->GetClient(), options_,
                 absl::StrCat("USER ", options_.username, "\r\n")));
  // 230 means "User logged in, proceed."
  INTR_ASSIGN_OR_RETURN(auto user_response,
                        buffered_client->ReceiveNextResponse());
  if (!absl::StartsWith(user_response, "331") &&
      !absl::StartsWith(user_response, kFtpUserOkResponse)) {
    return absl::InternalError(absl::StrCat(
        "Failed to authenticate with FTP server: ", user_response));
  }
  // 331 means "User name okay, password needed."
  if (absl::StartsWith(user_response, "331")) {
    INTR_RETURN_IF_ERROR(SendCommandAndCheckResponse(
                             *buffered_client, options_,
                             absl::StrCat("PASS ", options_.password, "\r\n"),
                             kFtpUserOkResponse)
                             .status());
  }
  if (options_.verbose) {
    LOG(INFO) << "Authenticated with FTP server.";
  }

  command_client_ = std::move(buffered_client);
  return absl::OkStatus();
}

absl::StatusOr<std::unique_ptr<intrinsic::icon::TcpClient>>
FtpClient::OpenDataConnection() {
  // Switch to passive mode.
  INTR_ASSIGN_OR_RETURN(
      auto pasv_response,
      SendCommandAndCheckResponse(*command_client_, options_, "PASV\r\n",
                                  kFtpPassiveModeOkResponse));
  std::string ip_str;
  int port_part1;
  int port_part2;
  if (!RE2::PartialMatch(pasv_response, R"((\d+,\d+,\d+,\d+),(\d+),(\d+))",
                         &ip_str, &port_part1, &port_part2)) {
    return absl::InvalidArgumentError(
        absl::StrCat("Could not parse PASV response: ", pasv_response));
  }
  const int passive_mode_port = port_part1 * 256 + port_part2;
  // The host is the same as before. If we would use the received IP address,
  // there might be problems in case of usage in combination with a proxy or
  // port forwarding.
  intrinsic::icon::TcpClient data_client(command_client_->GetClient().GetHost(),
                                         passive_mode_port, "Passive Mode FTP");
  INTR_RETURN_IF_ERROR(data_client.Connect(options_.timeout));
  return std::make_unique<intrinsic::icon::TcpClient>(std::move(data_client));
}

absl::StatusOr<std::vector<uint8_t>> FtpClient::DownloadFile(
    absl::string_view remote_path, bool ascii_mode) {
  if (options_.verbose) {
    LOG(INFO) << "Downloading file " << remote_path;
  }
  // Set to ASCII/Binary mode.
  INTR_RETURN_IF_ERROR(
      SendCommandAndCheckResponse(
          *command_client_, options_,
          absl::StrCat("TYPE ", ascii_mode ? "A" : "I", "\r\n"),
          kFtpGenericOkResponse)
          .status());

  INTR_ASSIGN_OR_RETURN(auto data_client, OpenDataConnection());

  INTR_RETURN_IF_ERROR(SendString(command_client_->GetClient(), options_,
                                  absl::StrCat("RETR ", remote_path, "\r\n")));
  INTR_ASSIGN_OR_RETURN(auto retr_response,
                        command_client_->ReceiveNextResponse());
  if (!absl::StartsWith(retr_response, kFtpFileOkResponse)) {
    if (absl::StartsWith(retr_response, kFtpFileUnavailableResponse) &&
        absl::StrContains(retr_response, "File not found")) {
      return absl::NotFoundError(
          absl::StrCat("File '", remote_path, "' not found on FTP server"));
    }
    return absl::InternalError(
        absl::StrCat("Could not download file '", remote_path,
                     "' from FTP server: ", retr_response));
  }

  const size_t kChunkSize = 1024;
  uint8_t buffer[kChunkSize];
  std::vector<uint8_t> result;
  const int data_sockfd = data_client->GetSocketFileDescriptor();
  int bytes = 0;
  // Read until connection is closed or FIN packet is received.
  while ((bytes = read(data_sockfd, buffer, sizeof(buffer))) > 0) {
    result.insert(result.end(), buffer, buffer + bytes);
  }
  if (bytes < 0) {
    return absl::InternalError(
        absl::StrCat("Could not read data from socket for file download of '",
                     remote_path, "': ", strerror(errno)));
  }
  // Close the passive mode client to release the port and trigger the
  // completion response to be sent by the server.
  data_client->Disconnect();
  INTR_ASSIGN_OR_RETURN(retr_response, command_client_->ReceiveNextResponse());
  if (!absl::StartsWith(retr_response, kFileActionSuccessfulResponse)) {
    if (absl::StartsWith(retr_response, kFtpFileUnavailableResponse)) {
      return absl::NotFoundError(
          absl::StrCat("Could not download file '", remote_path,
                       "' from FTP server: ", retr_response));
    }
    return absl::InternalError(
        absl::StrCat("Received unexpected response: '", retr_response,
                     "' when trying to download ", remote_path));
  }
  return result;
}

absl::Status FtpClient::UploadFile(absl::string_view remote_path,
                                   absl::Span<const uint8_t> file_content,
                                   bool ascii_mode) {
  if (options_.verbose) {
    LOG(INFO) << "Uploading file " << remote_path;
  }

  // Set to ASCII/Binary mode.
  INTR_RETURN_IF_ERROR(
      SendCommandAndCheckResponse(
          *command_client_, options_,
          absl::StrCat("TYPE ", ascii_mode ? "A" : "I", "\r\n"),
          kFtpGenericOkResponse)
          .status());

  INTR_ASSIGN_OR_RETURN(auto data_client, OpenDataConnection());

  INTR_RETURN_IF_ERROR(intrinsic::PrependError(
      SendCommandAndCheckResponse(*command_client_, options_,
                                  absl::StrCat("STOR ", remote_path, "\r\n"),
                                  kFtpFileOkResponse)
          .status(),
      absl::StrCat("Could not upload file '", remote_path,
                   "' to FTP server: ")));

  const size_t kChunkSize = 1024;
  const uint8_t* data = reinterpret_cast<const uint8_t*>(file_content.data());
  size_t bytes_to_send = file_content.size();
  while (bytes_to_send > 0) {
    size_t chunk_size = std::min(bytes_to_send, kChunkSize);
    INTR_RETURN_IF_ERROR(
        data_client->Send(absl::MakeSpan(data, chunk_size), 0));
    data += chunk_size;
    bytes_to_send -= chunk_size;
  }

  // Close the passive mode client to release the port and trigger the
  // completion response to be sent by the server.
  data_client->Disconnect();
  INTR_ASSIGN_OR_RETURN(auto stor_response,
                        command_client_->ReceiveNextResponse());
  if (!absl::StartsWith(stor_response, kFileActionSuccessfulResponse)) {
    return absl::InternalError(absl::StrCat("Received instead '", stor_response,
                                            "' when trying to upload file '",
                                            remote_path, "' to FTP server."));
  }
  return absl::OkStatus();
}

absl::StatusOr<std::string> FtpClient::DownloadAsciiFile(
    absl::string_view remote_path) {
  INTR_ASSIGN_OR_RETURN(auto data, DownloadFile(remote_path, true));
  // FTP servers use Windows line endings.
  const absl::string_view windows_string(
      reinterpret_cast<const char*>(data.data()), data.size());
  const std::string unix_string =
      absl::StrReplaceAll(windows_string, {{"\r\n", "\n"}});
  return unix_string;
}

absl::StatusOr<std::vector<uint8_t>> FtpClient::DownloadBinaryFile(
    absl::string_view remote_path) {
  return DownloadFile(remote_path, false);
}

absl::Status FtpClient::UploadAsciiFile(absl::string_view remote_path,
                                        absl::string_view file_content) {
  const std::string windows_string =
      absl::StrReplaceAll(file_content, {{"\n", "\r\n"}});
  return UploadFile(remote_path,
                    absl::MakeConstSpan(
                        reinterpret_cast<const uint8_t*>(windows_string.data()),
                        windows_string.size()),
                    true);
}

absl::Status FtpClient::UploadBinaryFile(
    absl::string_view remote_path, absl::Span<const uint8_t> file_content) {
  return UploadFile(remote_path, file_content, false);
}

absl::StatusOr<std::vector<std::string>> FtpClient::GetFileList(
    absl::string_view remote_path) {
  if (options_.verbose) {
    LOG(INFO) << "Getting file list for " << remote_path;
  }
  INTR_ASSIGN_OR_RETURN(auto data_client, OpenDataConnection());

  INTR_RETURN_IF_ERROR(intrinsic::PrependError(
      SendCommandAndCheckResponse(*command_client_, options_,
                                  absl::StrCat("NLST ", remote_path, "\r\n"),
                                  kFtpFileOkResponse)
          .status(),
      absl::StrCat("Could not get file list for '", remote_path,
                   "' from FTP server: ")));

  const size_t kChunkSize = 1024;
  uint8_t buffer[kChunkSize];
  std::string result;
  const int data_sockfd = data_client->GetSocketFileDescriptor();
  int bytes = 0;
  // Read until connection is closed or FIN packet is received.
  while ((bytes = read(data_sockfd, buffer, sizeof(buffer))) > 0) {
    result.insert(result.end(), buffer, buffer + bytes);
  }
  if (bytes < 0) {
    return absl::InternalError(
        absl::StrCat("Could not read data from socket for file list of '",
                     remote_path, "': ", strerror(errno)));
  }
  // Close the passive mode client to release the port and trigger the
  // completion response to be sent by the server.
  data_client->Disconnect();
  INTR_ASSIGN_OR_RETURN(auto retr_response,
                        command_client_->ReceiveNextResponse());
  if (!absl::StartsWith(retr_response, kFileActionSuccessfulResponse)) {
    return absl::InternalError(
        absl::StrCat("Received instead: '", retr_response,
                     "' when trying to download ", remote_path));
  }
  if (options_.verbose) {
    LOG(INFO) << "File list for " << remote_path << "(" << result.size()
              << "): " << result;
  }
  if (result.empty()) {
    return std::vector<std::string>();
  }
  return std::vector<std::string>(
      absl::StrSplit(absl::StripAsciiWhitespace(result), '\n'));
}

absl::Status FtpClient::DeleteFile(absl::string_view remote_path) {
  if (options_.verbose) {
    LOG(INFO) << "Deleting file " << remote_path;
  }
  INTR_RETURN_IF_ERROR(SendString(command_client_->GetClient(), options_,
                                  absl::StrCat("DELE ", remote_path, "\r\n")));

  INTR_ASSIGN_OR_RETURN(auto delete_response,
                        command_client_->ReceiveNextResponse());
  if (absl::StartsWith(delete_response, kFtpFileDeletedResponse)) {
    return absl::OkStatus();
  }

  if (absl::StartsWith(delete_response, kFtpFileUnavailableResponse)) {
    return absl::NotFoundError(absl::StrCat(
        "Could not delete file: File unavailable: ", delete_response));
  }
  return absl::InternalError(
      absl::StrCat("Unexpected response: ", delete_response));
}

absl::StatusOr<size_t> FtpClient::GetFileSize(absl::string_view remote_path) {
  if (options_.verbose) {
    LOG(INFO) << "Getting file size for " << remote_path;
  }
  INTR_RETURN_IF_ERROR(SendString(command_client_->GetClient(), options_,
                                  absl::StrCat("SIZE ", remote_path, "\r\n")));

  INTR_ASSIGN_OR_RETURN(auto size_response,
                        command_client_->ReceiveNextResponse());
  size_t file_size;
  if (RE2::PartialMatch(size_response,
                        absl::StrCat(kFtpFileSizeOkResponse, " (\\d+)"),
                        &file_size)) {
    return file_size;
  }

  if (absl::StartsWith(size_response, kFtpFileUnavailableResponse)) {
    return absl::NotFoundError(absl::StrCat(
        "Could not get file size: File unavailable: ", size_response));
  }
  return absl::InternalError(
      absl::StrCat("Unexpected response: ", size_response));
}

absl::StatusOr<bool> FtpClient::CheckFileExists(absl::string_view remote_path) {
  auto file_list = GetFileList(remote_path);
  if (file_list.ok()) {
    return !file_list->empty();
  }
  if (absl::IsNotFound(file_list.status())) {
    return false;
  }
  return file_list.status();
}

absl::Status FtpClient::ChangeDirectory(absl::string_view remote_path) {
  if (options_.verbose) {
    LOG(INFO) << "Changing directory to " << remote_path;
  }

  INTR_RETURN_IF_ERROR(SendString(command_client_->GetClient(), options_,
                                  absl::StrCat("CWD ", remote_path, "\r\n")));
  INTR_ASSIGN_OR_RETURN(const auto cwd_response,
                        command_client_->ReceiveNextResponse());
  if (absl::StartsWith(cwd_response, kFtpFileUnavailableResponse) ||
      absl::StartsWith(cwd_response, kArgumentSyntaxError)) {
    return absl::UnavailableError(absl::StrCat(
        "Directory '", remote_path, "' does not exist: ", cwd_response));
  }
  if (!absl::StartsWith(cwd_response, kDirectoryChangedResponse)) {
    return absl::InternalError(
        absl::StrCat("Unexpected response: ", cwd_response));
  }
  return absl::OkStatus();
}

absl::Status FtpClient::MakeDirectory(absl::string_view remote_path) {
  if (options_.verbose) {
    LOG(INFO) << "Making directory " << remote_path;
  }
  INTR_RETURN_IF_ERROR(SendString(command_client_->GetClient(), options_,
                                  absl::StrCat("MKD ", remote_path, "\r\n")));
  INTR_ASSIGN_OR_RETURN(auto mkd_response,
                        command_client_->ReceiveNextResponse());
  if (!absl::StartsWith(mkd_response, kDirectoryCreatedResponse)) {
    return absl::InternalError(
        absl::StrCat("Unexpected response: ", mkd_response));
  }
  return absl::OkStatus();
}

}  // namespace fanuc
