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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_FANUC_TESTING_FANUC_FAKE_FTP_SERVER_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_FANUC_TESTING_FANUC_FAKE_FTP_SERVER_H_

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/container/flat_hash_map.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "absl/synchronization/mutex.h"
#include "intrinsic/icon/utils/tcp_server_client.h"
#include "intrinsic/util/thread/stop_token.h"
#include "intrinsic/util/thread/thread.h"

namespace fanuc {

// A fake FTP server for unit testing.
// The server stores files in an internal map and does not access the file
// system.
//
// This class is thread-safe.
//
// Note: This is **not** a full implementation of an FTP server. It only
// implements the commands that are needed to test the Fanuc FTP client.
class FakeFtpServer {
 public:
  // Creates a new fake FTP server.
  // `host_ip`: The IP address of the host. Must be an IPv4 address.
  // `port`: The port on which the server will listen. Pass `0` to bind an
  // OS-assigned ephemeral port on `Start()`, then read it via `GetPort()`.
  // `connection_name`: A name for the connection.
  FakeFtpServer(absl::string_view host_ip, uint16_t port,
                absl::string_view username, absl::string_view password,
                absl::string_view connection_name);

  // Closes all connections and stops the server.
  ~FakeFtpServer();

  // Starts the server asynchronously and listens for incoming connections.
  // `connection_queue_size` defines how many connections can be pending before
  // the server rejects new connections.
  absl::Status Start(size_t connection_queue_size = 10);

  // Returns the port on which the server listens (available after `Start()`
  // succeeds when constructed with `port = 0`).
  uint16_t GetPort() const { return port_; }

  // Sets the content of a file.
  // `remote_path`: The path to the file on the fake server.
  // `content`: The content of the file.
  absl::Status SetAsciiFile(absl::string_view remote_path,
                            absl::string_view content);

  // Sets the content of a binary file.
  // `remote_path`: The path to the file on the fake server.
  // `content`: The content of the file.
  absl::Status SetBinaryFile(absl::string_view remote_path,
                             const std::vector<uint8_t>& content);

  // Gets the content of a file.
  // `remote_path`: The path to the file on the fake server.
  // Returns the content of the file or an error if the file does not exist.
  absl::StatusOr<std::vector<uint8_t>> GetFile(absl::string_view remote_path);

  // Checks if a file exists.
  // `remote_path`: The path to the file on the fake server.
  // Returns true if the file exists, false otherwise.
  bool FileExists(absl::string_view remote_path);

  // Deletes a file.
  // `remote_path`: The path to the file on the fake server.
  // Returns `OkStatus` if the file was deleted successfully.
  // Returns `NotFoundError` if the file does not exist.
  absl::Status DeleteFile(absl::string_view remote_path);

  // Creates a directory.
  // `remote_path`: The path to the directory on the fake server.
  // Returns `OkStatus` if the directory was created successfully.
  absl::Status MakeDirectory(absl::string_view remote_path);

  // Lists all files in a directory.
  // `remote_path`: The path to the directory on the fake server.
  // Returns a vector of strings containing the paths of the files in the
  // directory.
  absl::StatusOr<std::vector<std::string>> GetFileList(
      absl::string_view remote_path);

 private:
  // Handles a single client connection.
  absl::Status HandleClient(intrinsic::icon::TcpConnection& connection,
                            const intrinsic::StopToken& stop);

  // Sends a response to the client.
  absl::Status SendResponse(intrinsic::icon::TcpConnection& connection,
                            absl::string_view response);

  // Receives a command from the client.
  absl::StatusOr<std::string> ReceiveCommand(
      intrinsic::icon::TcpConnection& connection);

  // Handles the USER command.
  absl::Status HandleUser(intrinsic::icon::TcpConnection& connection,
                          absl::string_view username);

  // Handles the PASS command.
  absl::Status HandlePassword(intrinsic::icon::TcpConnection& connection,
                              absl::string_view password);

  // Handles the TYPE command.
  absl::StatusOr<bool> HandleType(intrinsic::icon::TcpConnection& connection,
                                  absl::string_view type);

  // Handles the PASV command.
  absl::StatusOr<intrinsic::icon::TcpConnection> HandlePasv(
      intrinsic::icon::TcpConnection& connection);

  // Handles the STOR command.
  absl::Status HandleStor(intrinsic::icon::TcpConnection& connection,
                          intrinsic::icon::TcpConnection& data_connection,
                          absl::string_view remote_path, bool ascii_mode);

  // Handles the RETR command.
  absl::Status HandleRetr(intrinsic::icon::TcpConnection& connection,
                          intrinsic::icon::TcpConnection& data_connection,
                          absl::string_view remote_path, bool ascii_mode);

  // Handles the DELE command.
  absl::Status HandleDele(intrinsic::icon::TcpConnection& connection,
                          absl::string_view remote_path);

  // Handles the NLST command.
  absl::Status HandleNlst(intrinsic::icon::TcpConnection& connection,
                          intrinsic::icon::TcpConnection& data_connection,
                          absl::string_view remote_path);

  // Handles the SIZE command.
  absl::Status HandleSize(intrinsic::icon::TcpConnection& connection,
                          absl::string_view remote_path);

  // Handles the MKD command.
  absl::Status HandleMkd(intrinsic::icon::TcpConnection& connection,
                         absl::string_view remote_path);

  // Handles the CWD command.
  absl::Status HandleCwd(intrinsic::icon::TcpConnection& connection,
                         absl::string_view remote_path);

  // Handles the QUIT command.
  absl::Status HandleQuit(intrinsic::icon::TcpConnection& connection);

  std::string host_ip_;
  uint16_t port_;
  std::string username_;
  std::string password_;
  std::string connection_name_;
  std::unique_ptr<intrinsic::icon::TcpServer> server_;
  struct FilesystemEntry {
    std::vector<uint8_t> content;
    bool is_directory = false;
  };
  absl::Mutex files_mutex_;
  absl::flat_hash_map<std::string, FilesystemEntry> files_
      ABSL_GUARDED_BY(files_mutex_);
  intrinsic::Thread server_thread_;
};

}  // namespace fanuc

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FANUC_TESTING_FANUC_FAKE_FTP_SERVER_H_
