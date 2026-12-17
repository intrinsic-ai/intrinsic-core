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

#include "intrinsic/icon/hardware_modules/fanuc/testing/fanuc_fake_ftp_server.h"

#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/ascii.h"
#include "absl/strings/match.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "absl/strings/str_replace.h"
#include "absl/strings/str_split.h"
#include "absl/strings/string_view.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "absl/types/span.h"
#include "intrinsic/icon/utils/realtime_status.h"
#include "intrinsic/icon/utils/tcp_server_client.h"
#include "intrinsic/util/invalid_until_set.h"
#include "intrinsic/util/status/status_macros.h"
#include "intrinsic/util/thread/stop_token.h"
#include "intrinsic/util/thread/thread.h"
#include "re2/re2.h"

namespace fanuc {

constexpr absl::string_view kFtpUserOkResponse =
    "230 User logged in, proceed\r\n";
constexpr absl::string_view kFtpFileOkResponse = "150 File ready\r\n";
constexpr absl::string_view kFtpFileNotFoundResponse = "550 File not found\r\n";
constexpr absl::string_view kFileActionSuccessfulResponse =
    "226 Action successful\r\n";
constexpr absl::string_view kDataConnectionNotEstablishedResponse =
    "550 Data connection not established\r\n";

// Timeout used for all TCP operations.
constexpr absl::Duration kTcpTimeout = absl::Seconds(10);

namespace {

// Check if the `filepath` matches the `wildcard_pattern`. Internally, converts
// a wildcard pattern to a regular expression.
bool MatchFilepathWithWildcards(absl::string_view filepath,
                                absl::string_view wildcard_pattern) {
  std::string regex_pattern(wildcard_pattern);
  // Escape all special regex characters except * and ?
  for (size_t i = 0; i < regex_pattern.length(); ++i) {
    if (absl::StrContains("+.()[]^${}\\|-", regex_pattern[i])) {
      regex_pattern.insert(i, 1, '\\');
      ++i;  // Increment i to account for the inserted backslash
    }
  }

  // Replace * with [^/\\]* (match zero or more characters that are not a slash
  // or a backslash) Replace ? with . (match any single character)
  regex_pattern =
      absl::StrReplaceAll(regex_pattern, {{"*", "[^/\\\\]*"}, {"?", "."}});

  // Add ^ and $ to match the entire string.
  regex_pattern = "^" + regex_pattern + "$";
  RE2 re(regex_pattern);
  return RE2::FullMatch(filepath, re);
}
}  // namespace
FakeFtpServer::FakeFtpServer(absl::string_view host_ip, uint16_t port,
                             absl::string_view username,
                             absl::string_view password,
                             absl::string_view connection_name)
    : host_ip_(host_ip),
      port_(port),
      username_(username),
      password_(password),
      connection_name_(connection_name) {}

FakeFtpServer::~FakeFtpServer() = default;

absl::Status FakeFtpServer::Start(size_t connection_queue_size) {
  // Enable port reuse only when an explicit port is defined (port_ != 0),
  // since callers like tsl::net::PickUnusedPortOrDie() probe with
  // SO_REUSEADDR=1 and may return a port in TIME_WAIT. When port_ == 0, the OS
  // assigns a fresh ephemeral port, so reuse is not needed.
  const bool reuse_address = port_ != 0;
  server_ = std::make_unique<intrinsic::icon::TcpServer>(
      port_, connection_name_, reuse_address);
  INTR_RETURN_IF_ERROR(server_->OpenPort(connection_queue_size));
  port_ = server_->GetPort();
  LOG(INFO) << "Fake FTP server listening on port: " << port_;

  // Start the server loop in a separate thread.
  server_thread_ = intrinsic::Thread([this](intrinsic::StopToken stop) {
    std::vector<intrinsic::Thread> connection_threads;
    while (!stop.stop_requested()) {
      auto new_connection = server_->Accept();
      if (!new_connection.ok()) {
        if (!absl::IsUnavailable(new_connection.status())) {
          LOG(INFO) << "Failed to accept connection: "
                    << new_connection.status();
        }
        absl::SleepFor(absl::Milliseconds(10));
      } else {
        LOG(INFO) << "Accepted connection: " << new_connection.value().GetHost()
                  << ":" << new_connection.value().GetPort();
        // Each client connection is handled in a separate thread.
        connection_threads.push_back(intrinsic::Thread(
            [this, connection = std::move(new_connection.value())](
                intrinsic::StopToken stop) mutable {
              auto status = HandleClient(connection, stop);
              if (!status.ok() && !absl::IsUnavailable(status)) {
                LOG(ERROR) << "Failed to handle client: " << status;
              } else {
                LOG(INFO) << "Connection closed: " << connection.GetHost()
                          << ":" << connection.GetPort()
                          << " with status: " << status;
              }
            }));
      }
    }
    LOG(INFO) << "Fake FTP server stopped.";
  });
  return absl::OkStatus();
}

absl::Status FakeFtpServer::HandleClient(
    intrinsic::icon::TcpConnection& connection,
    const intrinsic::StopToken& stop) {
  INTR_RETURN_IF_ERROR(SendResponse(connection, "220 Ready\r\n"));
  intrinsic::InvalidUntilSet<intrinsic::icon::TcpConnection> data_connection;
  bool ascii_mode = false;
  while (connection.IsConnected() && !stop.stop_requested()) {
    auto command_or_status = ReceiveCommand(connection);
    // Receive command has a low timeout, so that we can quickly shutdown the
    // connection if the server is shutting down.
    if (absl::IsDeadlineExceeded(command_or_status.status())) {
      continue;
    }
    if (!command_or_status.ok()) {
      return command_or_status.status();
    }
    const std::string command = command_or_status.value();

    if (absl::StartsWith(command, "USER")) {
      std::vector<std::string> parts = absl::StrSplit(command, ' ');
      if (parts.size() != 2) {
        return absl::InvalidArgumentError(
            absl::StrCat("Invalid USER command: ", command));
      }
      INTR_RETURN_IF_ERROR(
          HandleUser(connection, absl::StripAsciiWhitespace(parts[1])));
    } else if (absl::StartsWith(command, "PASS")) {
      std::vector<std::string> parts = absl::StrSplit(command, ' ');
      if (parts.size() != 2) {
        return absl::InvalidArgumentError(
            absl::StrCat("Invalid PASS command: ", command));
      }
      INTR_RETURN_IF_ERROR(
          HandlePassword(connection, absl::StripAsciiWhitespace(parts[1])));
    } else if (absl::StartsWith(command, "TYPE")) {
      std::vector<std::string> parts = absl::StrSplit(command, ' ');
      if (parts.size() != 2) {
        return absl::InvalidArgumentError(
            absl::StrCat("Invalid TYPE command: ", command));
      }
      INTR_ASSIGN_OR_RETURN(
          ascii_mode,
          HandleType(connection, absl::StripAsciiWhitespace(parts[1])));
    } else if (absl::StartsWith(command, "PASV")) {
      INTR_ASSIGN_OR_RETURN(data_connection, HandlePasv(connection));
    } else if (absl::StartsWith(command, "STOR")) {
      if (!data_connection.has_value()) {
        INTR_RETURN_IF_ERROR(
            SendResponse(connection, kDataConnectionNotEstablishedResponse));
      } else {
        std::vector<std::string> parts = absl::StrSplit(command, ' ');
        if (parts.size() != 2) {
          return absl::InvalidArgumentError(
              absl::StrCat("Invalid STOR command: ", command));
        }
        INTR_RETURN_IF_ERROR(HandleStor(connection, *data_connection,
                                        absl::StripAsciiWhitespace(parts[1]),
                                        ascii_mode));
        data_connection.reset();
      }
    } else if (absl::StartsWith(command, "RETR")) {
      if (!data_connection.has_value()) {
        INTR_RETURN_IF_ERROR(
            SendResponse(connection, kDataConnectionNotEstablishedResponse));
      } else {
        std::vector<std::string> parts = absl::StrSplit(command, ' ');
        if (parts.size() != 2) {
          return absl::InvalidArgumentError(
              absl::StrCat("Invalid RETR command: ", command));
        }
        INTR_RETURN_IF_ERROR(HandleRetr(connection, *data_connection,
                                        absl::StripAsciiWhitespace(parts[1]),
                                        ascii_mode));
        data_connection.reset();
      }
    } else if (absl::StartsWith(command, "DELE")) {
      std::vector<std::string> parts = absl::StrSplit(command, ' ');
      if (parts.size() != 2) {
        return absl::InvalidArgumentError(
            absl::StrCat("Invalid DELE command: ", command));
      }
      INTR_RETURN_IF_ERROR(
          HandleDele(connection, absl::StripAsciiWhitespace(parts[1])));
    } else if (absl::StartsWith(command, "NLST")) {
      if (!data_connection.has_value()) {
        INTR_RETURN_IF_ERROR(
            SendResponse(connection, kDataConnectionNotEstablishedResponse));
      } else {
        std::vector<std::string> parts = absl::StrSplit(command, ' ');
        if (parts.size() != 2) {
          return absl::InvalidArgumentError(
              absl::StrCat("Invalid NLST command: ", command));
        }
        INTR_RETURN_IF_ERROR(HandleNlst(connection, *data_connection,
                                        absl::StripAsciiWhitespace(parts[1])));
        data_connection.reset();
      }
    } else if (absl::StartsWith(command, "SIZE")) {
      std::vector<std::string> parts = absl::StrSplit(command, ' ');
      if (parts.size() != 2) {
        return absl::InvalidArgumentError(
            absl::StrCat("Invalid SIZE command: ", command));
      }
      INTR_RETURN_IF_ERROR(
          HandleSize(connection, absl::StripAsciiWhitespace(parts[1])));
    } else if (absl::StartsWith(command, "MKD")) {
      std::vector<std::string> parts = absl::StrSplit(command, ' ');
      if (parts.size() != 2) {
        return absl::InvalidArgumentError(
            absl::StrCat("Invalid MKD command: ", command));
      }
      INTR_RETURN_IF_ERROR(
          HandleMkd(connection, absl::StripAsciiWhitespace(parts[1])));
    } else if (absl::StartsWith(command, "CWD")) {
      std::vector<std::string> parts = absl::StrSplit(command, ' ');
      if (parts.size() != 2) {
        return absl::InvalidArgumentError(
            absl::StrCat("Invalid CWD command: ", command));
      }
      INTR_RETURN_IF_ERROR(
          HandleCwd(connection, absl::StripAsciiWhitespace(parts[1])));
    } else if (absl::StartsWith(command, "QUIT")) {
      INTR_RETURN_IF_ERROR(HandleQuit(connection));
      break;
    } else {
      return absl::InvalidArgumentError(
          absl::StrCat("Unknown command: ", command));
    }
  }
  return absl::OkStatus();
}

absl::Status FakeFtpServer::SendResponse(
    intrinsic::icon::TcpConnection& connection, absl::string_view response) {
  if (!absl::EndsWith(response, "\r\n")) {
    return absl::InvalidArgumentError(
        absl::StrCat("Response must end with '\\r\\n': ", response));
  }
  return connection.Send(
      absl::MakeSpan(reinterpret_cast<const uint8_t*>(response.data()),
                     response.size()),
      0);
}

absl::StatusOr<std::string> FakeFtpServer::ReceiveCommand(
    intrinsic::icon::TcpConnection& connection) {
  std::string command_buffer(1024, '\0');
  size_t bytes_received = 0;
  INTR_RETURN_IF_ERROR(connection.Receive(
      absl::Seconds(0.1),  // Don't wait too long for the command so that we can
                           // quickly shutdown the connection.
      false, 0,
      absl::MakeSpan(reinterpret_cast<uint8_t*>(command_buffer.data()),
                     command_buffer.size()),
      bytes_received));
  return std::string(command_buffer.data(), bytes_received);
}

absl::Status FakeFtpServer::HandleUser(
    intrinsic::icon::TcpConnection& connection, absl::string_view username) {
  if (!username_.empty() && username != username_) {
    LOG(INFO) << "Username incorrect: " << username << " != " << username_;
    INTR_RETURN_IF_ERROR(
        SendResponse(connection, "430 Username incorrect.\r\n"));
    return absl::OkStatus();
  }
  if (!password_.empty()) {
    INTR_RETURN_IF_ERROR(
        SendResponse(connection, "331 User name okay, password needed.\r\n"));
  } else {
    INTR_RETURN_IF_ERROR(SendResponse(connection, kFtpUserOkResponse));
  }
  return absl::OkStatus();
}

absl::Status FakeFtpServer::HandlePassword(
    intrinsic::icon::TcpConnection& connection, absl::string_view password) {
  if (!password_.empty() && password != password_) {
    INTR_RETURN_IF_ERROR(
        SendResponse(connection, "431 Password incorrect.\r\n"));
    return absl::OkStatus();
  }
  INTR_RETURN_IF_ERROR(SendResponse(connection, kFtpUserOkResponse));
  return absl::OkStatus();
}

absl::StatusOr<bool> FakeFtpServer::HandleType(
    intrinsic::icon::TcpConnection& connection, absl::string_view type) {
  bool ascii_mode = (type == "A");
  LOG(INFO) << "Switching to " << (ascii_mode ? "ASCII" : "binary") << " mode.";
  INTR_RETURN_IF_ERROR(SendResponse(connection, "200 OK\r\n"));
  return ascii_mode;
}

absl::StatusOr<intrinsic::icon::TcpConnection> FakeFtpServer::HandlePasv(
    intrinsic::icon::TcpConnection& connection) {
  // Let the OS assign an ephemeral port atomically so concurrent processes
  // cannot snatch a probed port.
  intrinsic::icon::TcpServer passive_mode_server(/*port=*/0, connection_name_);
  INTR_RETURN_IF_ERROR(
      passive_mode_server.OpenPort(/*connection_queue_size=*/10));
  const uint16_t passive_mode_port = passive_mode_server.GetPort();
  LOG(INFO) << "Fake FTP server listening on passive mode port: "
            << passive_mode_port;
  INTR_RETURN_IF_ERROR(SendResponse(
      connection, absl::StrCat("227 Entering Passive Mode (",
                               absl::StrReplaceAll(host_ip_, {{".", ","}}), ",",
                               (passive_mode_port >> 8 & 0xFF), ",",
                               passive_mode_port & 0xFF, ")\r\n")));
  absl::Time deadline = absl::Now() + kTcpTimeout;
  while (absl::Now() < deadline) {
    absl::StatusOr<intrinsic::icon::TcpConnection> new_connection =
        passive_mode_server.Accept();
    if (new_connection.ok()) {
      LOG(INFO) << "Accepted passive connection: "
                << new_connection.value().GetHost() << ":"
                << new_connection.value().GetPort();
      return std::move(new_connection.value());
    }
    absl::SleepFor(absl::Milliseconds(10));
  }
  INTR_RETURN_IF_ERROR(
      SendResponse(connection, "550 Passive connection timed out\r\n"));
  return absl::DeadlineExceededError(
      absl::StrCat("Failed to accept passive connection after ", kTcpTimeout));
}

absl::Status FakeFtpServer::HandleStor(
    intrinsic::icon::TcpConnection& connection,
    intrinsic::icon::TcpConnection& data_connection,
    absl::string_view remote_path, bool ascii_mode) {
  INTR_RETURN_IF_ERROR(SendResponse(connection, kFtpFileOkResponse));
  std::vector<uint8_t> file_content;
  while (true) {
    std::vector<uint8_t> chunk(1024);
    size_t bytes_received = 0;
    auto status = data_connection.Receive(
        kTcpTimeout, false, 0, absl::MakeSpan(chunk), bytes_received);
    if (absl::IsCancelled(status)) {
      break;
    }
    if (!status.ok()) {
      INTR_RETURN_IF_ERROR(
          SendResponse(connection, absl::StrCat("550 Failed to receive data: ",
                                                status.message(), "\r\n")));
      return absl::OkStatus();
    }
    if (bytes_received == 0) {
      break;
    }
    file_content.insert(file_content.end(), chunk.begin(),
                        chunk.begin() + bytes_received);
  }
  // Disconnect the data connection, so that the client knows that the transfer
  // is complete.
  data_connection.Disconnect();
  if (ascii_mode) {
    auto file_content_str = absl::StrReplaceAll(
        absl::string_view(reinterpret_cast<const char*>(file_content.data()),
                          file_content.size()),
        {{"\r\n", "\n"}});
    file_content =
        std::vector<uint8_t>(file_content_str.begin(), file_content_str.end());
  }
  absl::MutexLock lock(files_mutex_);
  if (files_.contains(remote_path) && files_[remote_path].is_directory) {
    INTR_RETURN_IF_ERROR(SendResponse(
        connection, absl::StrCat("550 File already exists as directory: ",
                                 remote_path, "\r\n")));
    return absl::OkStatus();
  }
  LOG(INFO) << "Received '" << remote_path << "' with " << file_content.size()
            << " bytes. Ascii mode: " << ascii_mode;
  files_[remote_path].content = file_content;
  INTR_RETURN_IF_ERROR(SendResponse(connection, kFileActionSuccessfulResponse));
  return absl::OkStatus();
}

absl::Status FakeFtpServer::HandleRetr(
    intrinsic::icon::TcpConnection& connection,
    intrinsic::icon::TcpConnection& data_connection,
    absl::string_view remote_path, bool ascii_mode) {
  absl::MutexLock lock(files_mutex_);
  if (!files_.contains(remote_path)) {
    INTR_RETURN_IF_ERROR(SendResponse(connection, kFtpFileNotFoundResponse));
    return absl::OkStatus();
  }
  INTR_RETURN_IF_ERROR(SendResponse(connection, kFtpFileOkResponse));
  if (files_[remote_path].is_directory) {
    INTR_RETURN_IF_ERROR(SendResponse(
        connection,
        absl::StrCat("550 File is a directory: ", remote_path, "\r\n")));
    return absl::OkStatus();
  }
  auto file_content = files_[remote_path].content;

  if (ascii_mode) {
    auto file_content_str = absl::StrReplaceAll(
        absl::string_view(reinterpret_cast<const char*>(file_content.data()),
                          file_content.size()),
        {{"\n", "\r\n"}});
    file_content =
        std::vector<uint8_t>(file_content_str.begin(), file_content_str.end());
  }
  INTR_RETURN_IF_ERROR(data_connection.Send(absl::MakeSpan(file_content), 0));
  // Disconnect the data connection, so that the client knows that the transfer
  // is complete.
  data_connection.Disconnect();
  INTR_RETURN_IF_ERROR(SendResponse(connection, kFileActionSuccessfulResponse));
  return absl::OkStatus();
}

absl::Status FakeFtpServer::HandleDele(
    intrinsic::icon::TcpConnection& connection, absl::string_view remote_path) {
  absl::MutexLock lock(files_mutex_);
  if (!files_.contains(remote_path)) {
    INTR_RETURN_IF_ERROR(SendResponse(connection, kFtpFileNotFoundResponse));
    return absl::OkStatus();
  }
  files_.erase(remote_path);
  INTR_RETURN_IF_ERROR(SendResponse(connection, "250 File deleted\r\n"));
  return absl::OkStatus();
}

absl::Status FakeFtpServer::HandleNlst(
    intrinsic::icon::TcpConnection& connection,
    intrinsic::icon::TcpConnection& data_connection,
    absl::string_view remote_path) {
  std::vector<std::string> matched_files;
  {
    absl::MutexLock lock(files_mutex_);
    for (const auto& [file_path, entry] : files_) {
      if (MatchFilepathWithWildcards(file_path, remote_path)) {
        matched_files.push_back(file_path);
      }
    }
  }
  std::string result = absl::StrJoin(matched_files, "\n");
  INTR_RETURN_IF_ERROR(SendResponse(connection, kFtpFileOkResponse));
  INTR_RETURN_IF_ERROR(data_connection.Send(
      absl::MakeSpan(reinterpret_cast<const uint8_t*>(result.data()),
                     result.size()),
      0));
  // Disconnect the data connection, so that the client knows that the transfer
  // is complete.
  data_connection.Disconnect();
  INTR_RETURN_IF_ERROR(SendResponse(connection, kFileActionSuccessfulResponse));
  return absl::OkStatus();
}

absl::Status FakeFtpServer::HandleSize(
    intrinsic::icon::TcpConnection& connection, absl::string_view remote_path) {
  absl::MutexLock lock(files_mutex_);
  if (!files_.contains(remote_path)) {
    INTR_RETURN_IF_ERROR(SendResponse(connection, kFtpFileNotFoundResponse));
    return absl::OkStatus();
  }
  INTR_RETURN_IF_ERROR(SendResponse(
      connection,
      absl::StrCat("213 ", files_[remote_path].content.size(), "\r\n")));
  return absl::OkStatus();
}

absl::Status FakeFtpServer::HandleMkd(
    intrinsic::icon::TcpConnection& connection, absl::string_view remote_path) {
  absl::MutexLock lock(files_mutex_);
  if (files_.contains(remote_path)) {
    INTR_RETURN_IF_ERROR(SendResponse(
        connection,
        absl::StrCat("550 File already exists: ", remote_path, "\r\n")));
    return absl::OkStatus();
  }
  files_[remote_path].is_directory = true;
  INTR_RETURN_IF_ERROR(SendResponse(connection, "257 Directory created\r\n"));
  return absl::OkStatus();
}

absl::Status FakeFtpServer::HandleCwd(
    intrinsic::icon::TcpConnection& connection, absl::string_view remote_path) {
  absl::MutexLock lock(files_mutex_);
  if (!files_.contains(remote_path) || !files_[remote_path].is_directory) {
    INTR_RETURN_IF_ERROR(SendResponse(
        connection,
        absl::StrCat("550 Directory not found: ", remote_path, "\r\n")));
    return absl::OkStatus();
  }
  INTR_RETURN_IF_ERROR(SendResponse(connection, "250 Directory changed\r\n"));
  return absl::OkStatus();
}

absl::Status FakeFtpServer::HandleQuit(
    intrinsic::icon::TcpConnection& connection) {
  INTR_RETURN_IF_ERROR(SendResponse(connection, "221 Goodbye\r\n"));
  connection.Disconnect();
  return absl::OkStatus();
}

absl::Status FakeFtpServer::SetAsciiFile(absl::string_view remote_path,
                                         absl::string_view content) {
  if (remote_path.empty()) {
    return absl::InvalidArgumentError("Path is empty.");
  }
  absl::MutexLock lock(files_mutex_);
  files_[remote_path].content =
      std::vector<uint8_t>(content.begin(), content.end());
  return absl::OkStatus();
}

absl::Status FakeFtpServer::SetBinaryFile(absl::string_view remote_path,
                                          const std::vector<uint8_t>& content) {
  if (remote_path.empty()) {
    return absl::InvalidArgumentError("Path is empty.");
  }
  absl::MutexLock lock(files_mutex_);
  files_[remote_path].content = content;
  return absl::OkStatus();
}

absl::StatusOr<std::vector<uint8_t>> FakeFtpServer::GetFile(
    absl::string_view remote_path) {
  absl::MutexLock lock(files_mutex_);
  if (!files_.contains(remote_path)) {
    return absl::NotFoundError(absl::StrCat("File not found: ", remote_path));
  }
  return files_[remote_path].content;
}

bool FakeFtpServer::FileExists(absl::string_view remote_path) {
  absl::MutexLock lock(files_mutex_);
  return files_.contains(remote_path);
}

absl::Status FakeFtpServer::DeleteFile(absl::string_view remote_path) {
  absl::MutexLock lock(files_mutex_);
  if (!files_.contains(remote_path)) {
    return absl::NotFoundError(absl::StrCat("File not found: ", remote_path));
  }
  files_.erase(remote_path);
  return absl::OkStatus();
}

absl::Status FakeFtpServer::MakeDirectory(absl::string_view remote_path) {
  absl::MutexLock lock(files_mutex_);
  if (files_.contains(remote_path)) {
    return absl::AlreadyExistsError(
        absl::StrCat("Directory/file already exists: ", remote_path));
  }
  // We don't need to create a real directory, just return ok.
  files_[remote_path].is_directory = true;
  return absl::OkStatus();
}

absl::StatusOr<std::vector<std::string>> FakeFtpServer::GetFileList(
    absl::string_view remote_path) {
  absl::MutexLock lock(files_mutex_);
  std::vector<std::string> result;
  for (const auto& [file_path, entry] : files_) {
    if (absl::StartsWith(file_path, remote_path)) {
      std::vector<std::string> parts = absl::StrSplit(file_path, '/');
      if (parts.size() > 1 && parts[0] == remote_path) {
        result.push_back(parts.back());
      }
    }
  }
  return result;
}

}  // namespace fanuc
