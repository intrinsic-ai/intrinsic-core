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

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "internal/testing.h"
#include "intrinsic/icon/hardware_modules/fanuc/testing/fanuc_fake_ftp_server.h"
#include "intrinsic/production/external/tsl/net.h"

namespace fanuc {
namespace {

using ::absl_testing::IsOkAndHolds;
using ::absl_testing::StatusIs;
using ::testing::ElementsAreArray;

constexpr absl::string_view kHostIp = "127.0.0.1";

class FanucFtpClientTest : public ::testing::Test {
 public:
  void SetUp() override {
    port_ = tsl::net::PickUnusedPortOrDie();
    fake_ftp_server_ = std::make_unique<FakeFtpServer>(
        /*host_ip=*/kHostIp, port_, /*username=*/"", /*password=*/"",
        /*connection_name=*/"test_ftp");
    ASSERT_OK(fake_ftp_server_->Start());

    FtpClient::FtpClientOptions options = {
        .host = std::string(kHostIp),
        .port = port_,
        .username = "user",
        .password = "password",
        .verbose = true,
    };

    ASSERT_OK_AND_ASSIGN(ftp_client_, FtpClient::Create(options));
  }

  std::unique_ptr<FakeFtpServer> fake_ftp_server_;
  std::unique_ptr<FtpClient> ftp_client_;
  uint16_t port_;
};

TEST(FanucFtpClientBaseTest, FailedLoginWithEmptyHost) {
  auto port = tsl::net::PickUnusedPortOrDie();
  auto fake_ftp_server = std::make_unique<FakeFtpServer>(
      /*host_ip=*/kHostIp, port, /*username=*/"", /*password=*/"",
      /*connection_name=*/"test_ftp");
  ASSERT_OK(fake_ftp_server->Start());
  FtpClient::FtpClientOptions options = {
      .host = "",
      .port = port,
      .username = "",
      .password = "",
      .verbose = true,
  };

  EXPECT_THAT(FtpClient::Create(options),
              StatusIs(absl::StatusCode::kInvalidArgument));
}

TEST(FanucFtpClientBaseTest, SuccessfulAnonymousLogin) {
  auto port = tsl::net::PickUnusedPortOrDie();
  auto fake_ftp_server = std::make_unique<FakeFtpServer>(
      /*host_ip=*/kHostIp, port, /*username=*/"", /*password=*/"",
      /*connection_name=*/"test_ftp");
  ASSERT_OK(fake_ftp_server->Start());
  FtpClient::FtpClientOptions options = {
      .host = std::string(kHostIp),
      .port = port,
      .username = "",
      .password = "",
      .verbose = true,
  };

  ASSERT_OK_AND_ASSIGN(auto ftp_client, FtpClient::Create(options));
}

TEST(FanucFtpClientBaseTest, SuccessfulLoginWithUsernameNoPassword) {
  auto port = tsl::net::PickUnusedPortOrDie();
  auto fake_ftp_server = std::make_unique<FakeFtpServer>(
      /*host_ip=*/kHostIp, port, /*username=*/"user", /*password=*/"",
      /*connection_name=*/"test_ftp");
  ASSERT_OK(fake_ftp_server->Start());
  FtpClient::FtpClientOptions options = {
      .host = std::string(kHostIp),
      .port = port,
      .username = "user",
      .password = "",
      .verbose = true,
  };

  ASSERT_OK_AND_ASSIGN(auto ftp_client, FtpClient::Create(options));
}

TEST(FanucFtpClientBaseTest, SuccessfulLoginWithUsernameAndPassword) {
  auto port = tsl::net::PickUnusedPortOrDie();
  auto fake_ftp_server = std::make_unique<FakeFtpServer>(
      /*host_ip=*/kHostIp, port, /*username=*/"user", /*password=*/"password",
      /*connection_name=*/"test_ftp");
  ASSERT_OK(fake_ftp_server->Start());
  FtpClient::FtpClientOptions options = {
      .host = std::string(kHostIp),
      .port = port,
      .username = "user",
      .password = "password",
      .verbose = true,
  };

  ASSERT_OK_AND_ASSIGN(auto ftp_client, FtpClient::Create(options));
}

TEST(FanucFtpClientBaseTest, FailedLoginWithWrongUsername) {
  auto port = tsl::net::PickUnusedPortOrDie();
  auto fake_ftp_server = std::make_unique<FakeFtpServer>(
      /*host_ip=*/kHostIp, port, /*username=*/"user", /*password=*/"password",
      /*connection_name=*/"test_ftp");
  ASSERT_OK(fake_ftp_server->Start());
  FtpClient::FtpClientOptions options = {
      .host = std::string(kHostIp),
      .port = port,
      .username = "wrong_user",
      .password = "password",
      .verbose = true,
  };

  EXPECT_THAT(FtpClient::Create(options),
              StatusIs(absl::StatusCode::kInternal));
}

TEST(FanucFtpClientBaseTest, FailedLoginWithWrongPassword) {
  auto port = tsl::net::PickUnusedPortOrDie();
  auto fake_ftp_server = std::make_unique<FakeFtpServer>(
      /*host_ip=*/kHostIp, port, /*username=*/"user", /*password=*/"password",
      /*connection_name=*/"test_ftp");
  ASSERT_OK(fake_ftp_server->Start());
  FtpClient::FtpClientOptions options = {
      .host = std::string(kHostIp),
      .port = port,
      .username = "user",
      .password = "wrong_password",
      .verbose = true,
  };

  EXPECT_THAT(FtpClient::Create(options),
              StatusIs(absl::StatusCode::kInternal));
}

TEST_F(FanucFtpClientTest, UploadBinaryFile) {
  std::string remote_path = "/remote/path/test.txt";
  std::vector<uint8_t> file_content = {0, 1, 2, 3, 4, 5};
  ASSERT_OK(ftp_client_->UploadBinaryFile(remote_path, file_content));
  EXPECT_THAT(fake_ftp_server_->GetFile(remote_path),
              IsOkAndHolds(ElementsAreArray(file_content)));
}

TEST_F(FanucFtpClientTest, UploadBinaryFileFailsDueToExistingDirectory) {
  std::string remote_path = "/remote/path/test.txt";
  std::vector<uint8_t> file_content = {0, 1, 2, 3, 4, 5};
  // Create a directory with the same name as the file to make the upload fail.
  ASSERT_OK(fake_ftp_server_->MakeDirectory(remote_path));
  EXPECT_THAT(ftp_client_->UploadBinaryFile(remote_path, file_content),
              StatusIs(absl::StatusCode::kInternal));
}

TEST_F(FanucFtpClientTest, UploadAsciiFile) {
  std::string remote_path = "/remote/path/test.txt";
  std::string file_content = "test_content\nnewline\nanother newline";
  ASSERT_OK(ftp_client_->UploadAsciiFile(remote_path, file_content));
  EXPECT_THAT(fake_ftp_server_->GetFile(remote_path),
              IsOkAndHolds(ElementsAreArray(file_content)));
}

TEST_F(FanucFtpClientTest, UploadAsciiFileFailsDueToExistingDirectory) {
  std::string remote_path = "/remote/path/test.txt";
  std::string file_content = "test_content";

  // Create a directory with the same name as the file to make the upload fail.
  ASSERT_OK(fake_ftp_server_->MakeDirectory(remote_path));
  EXPECT_THAT(ftp_client_->UploadAsciiFile(remote_path, file_content),
              StatusIs(absl::StatusCode::kInternal));
}

TEST_F(FanucFtpClientTest, DownloadBinaryFile) {
  std::string remote_path = "/remote/path/test.txt";
  std::vector<uint8_t> file_content = {0, 1, 2, 3, 4, 5};
  ASSERT_OK(fake_ftp_server_->SetBinaryFile(remote_path, file_content));
  EXPECT_THAT(ftp_client_->DownloadBinaryFile(remote_path),
              IsOkAndHolds(ElementsAreArray(file_content)));
}

TEST_F(FanucFtpClientTest, DownloadBinaryFileFails) {
  std::string remote_path = "/remote/path/test.txt";
  std::vector<uint8_t> file_content = {0, 1, 2, 3, 4, 5};
  EXPECT_THAT(ftp_client_->DownloadBinaryFile(remote_path),
              StatusIs(absl::StatusCode::kNotFound));
}

TEST_F(FanucFtpClientTest, DownloadAsciiFile) {
  std::string remote_path = "/remote/path/test.txt";
  std::string file_content = R"(test_content)";
  ASSERT_OK(fake_ftp_server_->SetAsciiFile(remote_path, file_content));
  EXPECT_THAT(ftp_client_->DownloadAsciiFile(remote_path),
              IsOkAndHolds(file_content));
}

TEST_F(FanucFtpClientTest, DownloadAsciiFileFails) {
  std::string remote_path = "/remote/path/test.txt";
  std::string file_content = R"(test_content)";
  EXPECT_THAT(ftp_client_->DownloadAsciiFile(remote_path),
              StatusIs(absl::StatusCode::kNotFound));
}

TEST_F(FanucFtpClientTest, DeleteFile) {
  std::string remote_path = "/remote/path/test.txt";
  std::vector<uint8_t> file_content = {0, 1, 2, 3, 4, 5};
  ASSERT_OK(fake_ftp_server_->SetBinaryFile(remote_path, file_content));
  EXPECT_OK(ftp_client_->DeleteFile(remote_path));
  EXPECT_THAT(fake_ftp_server_->GetFile(remote_path),
              StatusIs(absl::StatusCode::kNotFound));
}

TEST_F(FanucFtpClientTest, DeleteFileFails) {
  std::string remote_path = "/remote/path/test.txt";
  EXPECT_THAT(ftp_client_->DeleteFile(remote_path),
              StatusIs(absl::StatusCode::kNotFound));
}

TEST_F(FanucFtpClientTest, GetFileList) {
  std::string remote_path = "/remote/path";
  std::string file_a = absl::StrCat(remote_path, "/file_a.txt");
  std::string file_b = absl::StrCat(remote_path, "/file_b.txt");
  std::string file_c = absl::StrCat(remote_path, "/sub/file_c.txt");
  std::vector<uint8_t> file_content = {0, 1, 2, 3, 4, 5};
  ASSERT_OK(fake_ftp_server_->SetBinaryFile(file_a, file_content));
  ASSERT_OK(fake_ftp_server_->SetBinaryFile(file_b, file_content));
  ASSERT_OK(fake_ftp_server_->SetBinaryFile(file_c, file_content));
  EXPECT_THAT(ftp_client_->GetFileList("/remote/path/*"),
              IsOkAndHolds(testing::UnorderedElementsAre(
                  "/remote/path/file_a.txt", "/remote/path/file_b.txt")));
}

TEST_F(FanucFtpClientTest, GetFileListWithFanucFtpPaths) {
  std::string remote_path = "MD:\\";
  std::string file_a = absl::StrCat(remote_path, "file_a.txt");
  std::string file_b = absl::StrCat(remote_path, "file_b.txt");
  std::string file_c = absl::StrCat(remote_path, "sub\\file_c.txt");
  std::vector<uint8_t> file_content = {0, 1, 2, 3, 4, 5};
  ASSERT_OK(fake_ftp_server_->SetBinaryFile(file_a, file_content));
  ASSERT_OK(fake_ftp_server_->SetBinaryFile(file_b, file_content));
  ASSERT_OK(fake_ftp_server_->SetBinaryFile(file_c, file_content));
  EXPECT_THAT(ftp_client_->GetFileList("MD:\\*"),
              IsOkAndHolds(testing::UnorderedElementsAre("MD:\\file_a.txt",
                                                         "MD:\\file_b.txt")));
}

TEST_F(FanucFtpClientTest, GetFileListWithSpecificExtension) {
  std::string remote_path = "/remote/path";
  std::string file_a = absl::StrCat(remote_path, "/file_a.txt");
  std::string file_b = absl::StrCat(remote_path, "/file_b.zip");
  std::string file_c = absl::StrCat(remote_path, "/file_c.txt");
  std::vector<uint8_t> file_content = {0, 1, 2, 3, 4, 5};
  ASSERT_OK(fake_ftp_server_->SetBinaryFile(file_a, file_content));
  ASSERT_OK(fake_ftp_server_->SetBinaryFile(file_b, file_content));
  ASSERT_OK(fake_ftp_server_->SetBinaryFile(file_c, file_content));
  EXPECT_THAT(ftp_client_->GetFileList(absl::StrCat(remote_path, "/*.txt")),
              IsOkAndHolds(testing::UnorderedElementsAre(
                  "/remote/path/file_a.txt", "/remote/path/file_c.txt")));
}

TEST_F(FanucFtpClientTest, GetFileListEmpty) {
  std::string remote_path = "/remote/path";
  EXPECT_THAT(ftp_client_->GetFileList(remote_path),
              IsOkAndHolds(testing::IsEmpty()));
}

TEST_F(FanucFtpClientTest, GetFileSize) {
  std::string remote_path = "/remote/path/test.txt";
  std::vector<uint8_t> file_content = {0, 1, 2, 3, 4, 5};
  ASSERT_OK(fake_ftp_server_->SetBinaryFile(remote_path, file_content));
  EXPECT_THAT(ftp_client_->GetFileSize(remote_path),
              IsOkAndHolds(file_content.size()));
}

TEST_F(FanucFtpClientTest, GetFileSizeFails) {
  std::string remote_path = "/remote/path/test.txt";
  EXPECT_THAT(ftp_client_->GetFileSize(remote_path),
              StatusIs(absl::StatusCode::kNotFound));
}

TEST_F(FanucFtpClientTest, CheckFileExists) {
  std::string remote_path = "/remote/path/test.txt";
  std::vector<uint8_t> file_content = {0, 1, 2, 3, 4, 5};
  ASSERT_OK(fake_ftp_server_->SetBinaryFile(remote_path, file_content));
  EXPECT_THAT(ftp_client_->CheckFileExists(remote_path), IsOkAndHolds(true));
}

TEST_F(FanucFtpClientTest, CheckFileNotExists) {
  std::string remote_path = "/remote/path/test.txt";
  EXPECT_THAT(ftp_client_->CheckFileExists(remote_path), IsOkAndHolds(false));
}

TEST_F(FanucFtpClientTest, MakeDirectory) {
  const std::string remote_path = "/remote/path/test";
  EXPECT_OK(ftp_client_->MakeDirectory(remote_path));
  EXPECT_TRUE(fake_ftp_server_->FileExists(remote_path));
}

TEST_F(FanucFtpClientTest, ChangeDirectory) {
  const std::string remote_path = "/remote/path/test";
  ASSERT_OK(fake_ftp_server_->MakeDirectory(remote_path));
  EXPECT_OK(ftp_client_->ChangeDirectory(remote_path));
}

TEST_F(FanucFtpClientTest, ChangeDirectoryFails) {
  const std::string remote_path = "/remote/path/non_existing";
  EXPECT_THAT(ftp_client_->ChangeDirectory(remote_path),
              StatusIs(absl::StatusCode::kUnavailable));
}

}  // namespace
}  // namespace fanuc
