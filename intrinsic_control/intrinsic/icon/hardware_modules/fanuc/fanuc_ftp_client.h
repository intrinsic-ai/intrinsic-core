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

#ifndef INTRINSIC_ICON_HARDWARE_MODULES_FANUC_FANUC_FTP_CLIENT_H_
#define INTRINSIC_ICON_HARDWARE_MODULES_FANUC_FANUC_FTP_CLIENT_H_

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/string_view.h"
#include "absl/time/time.h"
#include "absl/types/span.h"
#include "intrinsic/icon/utils/tcp_server_client.h"

namespace fanuc {

class BufferedFtpResponseClient;

// A client for transferring files to and from a Fanuc controller via FTP.
//
// This class is *not* thread-safe.
//
// // Note: This FTP client is only tested with the FANUC FTP Server. Do not use
// it for other purposes.
class FtpClient {
 public:
  // Options for the FtpClient.
  struct FtpClientOptions {
    // The hostname or IP address of the FTP server.
    std::string host;
    // The port of the FTP server.
    int port = 21;
    // The username for the FTP connection.
    std::string username;
    // The password for the FTP connection.
    std::string password;
    // If true, the client will print verbose log messages.
    bool verbose = false;
    // The timeout for the FTP connection.
    absl::Duration timeout = absl::Seconds(30);
  };
  // Creates a new FtpClient.
  static absl::StatusOr<std::unique_ptr<FtpClient>> Create(
      const FtpClientOptions& options);
  ~FtpClient();
  // Downloads an ASCII file from the target system via FTP.
  // `remote_path`: The path to the file on the target system.
  // Returns the content of the file as a string.
  //
  // Returns an error if the file could not be downloaded.
  absl::StatusOr<std::string> DownloadAsciiFile(absl::string_view remote_path);

  // Downloads a binary file from the target system via FTP.
  // `remote_path`: The path to the file on the target system.
  // Returns the content of the file as a vector of bytes.
  //
  // Returns an error if the file could not be downloaded.
  absl::StatusOr<std::vector<uint8_t>> DownloadBinaryFile(
      absl::string_view remote_path);

  // Uploads an ASCII file to the target system via FTP.
  // `remote_path`: The path to the file on the target system.
  // `file_content`: The content of the file to be uploaded.
  //
  // Returns `OkStatus` if the file was uploaded successfully.
  // Returns an error if the file could not be uploaded.
  absl::Status UploadAsciiFile(absl::string_view remote_path,
                               absl::string_view file_content);

  // Uploads a binary file to the target system via FTP.
  // `remote_path`: The path to the file on the target system.
  // `file_content`: The content of the file to be uploaded.
  //
  // Returns `OkStatus` if the file was uploaded successfully.
  // Returns an error if the file could not be uploaded.
  absl::Status UploadBinaryFile(absl::string_view remote_path,
                                absl::Span<const uint8_t> file_content);

  // Deletes a file from the target system via FTP.
  // `remote_path`: The path to the file on the target system.
  // Returns `OkStatus` if the file was deleted successfully.
  // Returns `NotFoundError` if the file could not be deleted for various
  // reasons. Returns `InternalError` if an unexpected response was received
  // from the FTP server.
  absl::Status DeleteFile(absl::string_view remote_path);

  // Lists all files in a directory on the target system via FTP.
  // `remote_path`: The path to the directory on the target system.
  // Returns a vector of strings containing the paths of the files in the
  // directory.
  // Returns `InternalError` if an unexpected response was received from the FTP
  // server.
  absl::StatusOr<std::vector<std::string>> GetFileList(
      absl::string_view remote_path);

  // Returns the size of a file on the target system via FTP.
  // `remote_path`: The path to the file on the target system.
  // Returns the file size in bytes.
  // Returns `InternalError` if an unexpected response was received from the FTP
  // server.
  absl::StatusOr<size_t> GetFileSize(absl::string_view remote_path);

  // Checks if a file exists on the target system via FTP.
  // `remote_path`: The path to the file on the target system.
  // The function connects to the FTP server, checks if the file exists and
  // closes the connection.
  // Note: Does not work for empty directories! Use `ChangeDirectory()` to check
  // if a directory exists instead.
  // Returns `true` if the file exists.
  // Returns `false` if the file does not exist.
  // Returns `InternalError` if an unexpected response was received from the FTP
  // server.
  absl::StatusOr<bool> CheckFileExists(absl::string_view remote_path);

  // Changes the current directory on the target system via FTP.
  // `remote_path`: The path to the directory on the target system.
  // This function may also be used to check if a directory exists.
  // Returns `UnavailableError` if the directory does not exist or is a file.
  // Returns `InternalError` if an unexpected response was received from the FTP
  // server.
  absl::Status ChangeDirectory(absl::string_view remote_path);

  // Creates a directory on the target system via FTP.
  // `remote_path`: The path to the directory on the target system.
  // The function connects to the FTP server, creates the directory and closes
  // the connection.
  // Returns `OkStatus` if the directory was created successfully.
  // Returns `InternalError` if an unexpected response was received from the FTP
  // server
  absl::Status MakeDirectory(absl::string_view remote_path);

 private:
  explicit FtpClient(const FtpClient::FtpClientOptions& options);
  // Connects to the FTP server.
  absl::Status Connect();
  // Switches to passive mode and establishes a data connection to the FTP
  // server.
  absl::StatusOr<std::unique_ptr<intrinsic::icon::TcpClient>>
  OpenDataConnection();
  // Downloads a file from the target system via FTP.
  // `remote_path`: The path to the file on the target system.
  // `ascii_mode`: If true, the file will be downloaded in ASCII mode. If false,
  // the file will be downloaded in binary mode.
  // Returns the content of the file as a vector of bytes.
  absl::StatusOr<std::vector<uint8_t>> DownloadFile(
      absl::string_view remote_path, bool ascii_mode);
  // Uploads a file to the target system via FTP.
  // `remote_path`: The path to the file on the target system.
  // `file_content`: The content of the file to be uploaded.
  // `ascii_mode`: If true, the file will be uploaded in ASCII mode. If false,
  // the file will be uploaded in binary mode.
  // Returns `OkStatus` if the file was uploaded successfully.
  absl::Status UploadFile(absl::string_view remote_path,
                          absl::Span<const uint8_t> file_content,
                          bool ascii_mode);

  FtpClient::FtpClientOptions options_;
  std::unique_ptr<BufferedFtpResponseClient> command_client_;
};

}  // namespace fanuc

#endif  // INTRINSIC_ICON_HARDWARE_MODULES_FANUC_FANUC_FTP_CLIENT_H_
