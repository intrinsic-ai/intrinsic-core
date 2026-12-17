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

#include <sys/types.h>

#include <atomic>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <ios>
#include <string>
#include <vector>

#include "absl/flags/flag.h"
#include "absl/log/check.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_ftp_client.h"
#include "intrinsic/icon/hardware_modules/fanuc/fanuc_verification_and_setup_manager.h"
#include "intrinsic/icon/release/portable/init_intrinsic.h"
#include "intrinsic/util/status/status_macros.h"

constexpr absl::string_view kUploadDefaultProgram = "upload_program";
constexpr absl::string_view kUploadBinaryFile = "upload_binary_file";
constexpr absl::string_view kDownloadFile = "download_file";
constexpr absl::string_view kDeleteFile = "delete_file";
constexpr absl::string_view kCheckFileExists = "check_file_exists";
constexpr absl::string_view kGetFileList = "get_file_list";
constexpr absl::string_view kGetFileSize = "get_file_size";
constexpr absl::string_view kMakeDirectory = "make_directory";
constexpr absl::string_view kChangeDirectory = "change_directory";

ABSL_FLAG(std::string, action, "",
          absl::StrCat("Action to perform. One of: ",
                       absl::StrJoin({kUploadDefaultProgram, kDownloadFile,
                                      kDeleteFile, kCheckFileExists,
                                      kGetFileList, kGetFileSize,
                                      kMakeDirectory, kChangeDirectory},
                                     ", "),
                       "."));
ABSL_FLAG(std::string, filepath, "MD:\\pns0002.ls",
          "Remote filepath for the action.");
ABSL_FLAG(
    std::string, program_name, "PNS0002",
    "Name of the program to upload. When uploading a robot programfile, must "
    "be aligned with the filepath, just in uppercase without the extension.");
ABSL_FLAG(std::string, ftp_address, "192.170.10.1", "FTP server address.");
ABSL_FLAG(uint16_t, ftp_port, 21, "FTP server port.");
ABSL_FLAG(std::string, username, "",
          "FTP server username. If empty, will login with empty username.");
ABSL_FLAG(std::string, password, "",
          "FTP server password. Will only be sent if the server requests it.");
ABSL_FLAG(std::string, local_file, "", "Path to a local file to upload.");

std::atomic<bool> shutdown_requested = false;
void ShutdownSignalHandler(int sig) {
  if (sig == SIGTERM || sig == SIGINT) {
    shutdown_requested = true;
  }
}

absl::Status Run() {
  fanuc::FtpClient::FtpClient::FtpClientOptions options = {
      .host = absl::GetFlag(FLAGS_ftp_address),
      .port = absl::GetFlag(FLAGS_ftp_port),
      .username = absl::GetFlag(FLAGS_username),
      .password = absl::GetFlag(FLAGS_password),
      .verbose = true,
  };
  INTR_ASSIGN_OR_RETURN(auto ftp_client, fanuc::FtpClient::Create(options));
  if (absl::GetFlag(FLAGS_action) == kDownloadFile) {
    INTR_ASSIGN_OR_RETURN(auto file, ftp_client->DownloadAsciiFile(
                                         absl::GetFlag(FLAGS_filepath)));
    std::cout << "File content:\n" << file;
    auto log_report =
        fanuc::FanucVerificationAndSetupManager::VerifyTeachPendantProgram(
            file);
    if (log_report.HasErrors()) {
      return absl::InvalidArgumentError("Robot program is not valid.");
    }
    LOG(INFO) << "File content is a valid Flowstate robot program.";
    return absl::OkStatus();
  } else if (absl::GetFlag(FLAGS_action) == kUploadDefaultProgram) {
    INTR_ASSIGN_OR_RETURN(
        auto program,
        fanuc::FanucVerificationAndSetupManager::
            GenerateFlowstateTeachPendantProgram(
                absl::GetFlag(FLAGS_program_name), /*payload_index=*/1));
    return ftp_client->UploadAsciiFile(absl::GetFlag(FLAGS_filepath), program);
  } else if (absl::GetFlag(FLAGS_action) == kUploadBinaryFile) {
    if (absl::GetFlag(FLAGS_local_file).empty()) {
      return absl::InvalidArgumentError(
          "Local file path must be provided for binary file upload.");
    }
    std::ifstream file(absl::GetFlag(FLAGS_local_file),
                       std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
      return absl::InvalidArgumentError(absl::StrCat(
          "Could not open file: ", absl::GetFlag(FLAGS_local_file)));
    }

    std::vector<uint8_t> file_content;
    file_content.resize(file.tellg());
    file.seekg(0, std::ios::beg);
    file.read(reinterpret_cast<char*>(file_content.data()),
              file_content.size());
    LOG(INFO) << "File content size: " << file_content.size() << " bytes.";
    return ftp_client->UploadBinaryFile(
        absl::GetFlag(FLAGS_filepath),
        absl::MakeConstSpan(file_content.data(), file_content.size()));
  } else if (absl::GetFlag(FLAGS_action) == kDeleteFile) {
    return ftp_client->DeleteFile(absl::GetFlag(FLAGS_filepath));
  } else if (absl::GetFlag(FLAGS_action) == kCheckFileExists) {
    INTR_ASSIGN_OR_RETURN(auto file_exists, ftp_client->CheckFileExists(
                                                absl::GetFlag(FLAGS_filepath)));
    LOG(INFO) << "File exists: " << file_exists;
    return absl::OkStatus();
  } else if (absl::GetFlag(FLAGS_action) == kGetFileList) {
    INTR_ASSIGN_OR_RETURN(
        auto file_list, ftp_client->GetFileList(absl::GetFlag(FLAGS_filepath)));
    LOG(INFO) << "File list (" << file_list.size() << " files):\n"
              << absl::StrJoin(file_list, "\n");
    return absl::OkStatus();
  } else if (absl::GetFlag(FLAGS_action) == kGetFileSize) {
    INTR_ASSIGN_OR_RETURN(
        auto file_size, ftp_client->GetFileSize(absl::GetFlag(FLAGS_filepath)));
    LOG(INFO) << "File size: " << file_size;
    return absl::OkStatus();
  } else if (absl::GetFlag(FLAGS_action) == kMakeDirectory) {
    return ftp_client->MakeDirectory(absl::GetFlag(FLAGS_filepath));
  } else if (absl::GetFlag(FLAGS_action) == kChangeDirectory) {
    return ftp_client->ChangeDirectory(absl::GetFlag(FLAGS_filepath));
  } else {
    return absl::InvalidArgumentError(
        absl::StrCat("Unknown action: ", absl::GetFlag(FLAGS_action)));
  }
}

int main(int argc, char** argv) {
  InitIntrinsic(argv[0], argc, argv);

  // Handle SIGTERM, sent by Kubernetes to shut down.
  std::signal(SIGTERM, ShutdownSignalHandler);
  // Handle Ctrl+C to shut down.
  std::signal(SIGINT, ShutdownSignalHandler);

  absl::Status status = Run();
  if (!status.ok()) {
    LOG(ERROR) << status;
    return EXIT_FAILURE;
  }

  return EXIT_SUCCESS;
}
