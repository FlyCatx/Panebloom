#include "support/test_harness.h"

#include <windows.h>

#include <thread>

#include "common/strings.h"
#include "ipc/frame.h"
#include "ipc/pipe.h"
using namespace dw;
using namespace test;



TEST_CASE(IpcHeaderRoundTrips) {
  dw::ipc::Header header;
  header.type = dw::ipc::MessageType::kScene;
  header.payload_bytes = 1234;
  header.sequence = 0x1122334455667788ull;
  const std::vector<uint8_t> bytes = dw::ipc::EncodeHeader(header);
  CHECK_EQ(bytes.size(), dw::ipc::kHeaderSize);
  dw::ipc::Header decoded;
  std::string error;
  CHECK(dw::ipc::DecodeHeader(bytes.data(), bytes.size(), &decoded, &error));
  CHECK(decoded.type == dw::ipc::MessageType::kScene);
  CHECK_EQ(decoded.payload_bytes, 1234u);
  CHECK_EQ(decoded.sequence, 0x1122334455667788ull);
}

TEST_CASE(IpcHeaderRejectsCorruption) {
  dw::ipc::Header header;
  header.type = dw::ipc::MessageType::kHello;
  std::vector<uint8_t> bytes = dw::ipc::EncodeHeader(header);
  bytes[0] ^= 0xFF;
  dw::ipc::Header decoded;
  std::string error;
  CHECK(!dw::ipc::DecodeHeader(bytes.data(), bytes.size(), &decoded, &error));
  CHECK(error.find("magic") != std::string::npos);
  bytes = dw::ipc::EncodeHeader(header);
  bytes[4] = 2;
  CHECK(!dw::ipc::DecodeHeader(bytes.data(), bytes.size(), &decoded, &error));
  CHECK(error.find("version") != std::string::npos);
  bytes = dw::ipc::EncodeHeader(header);
  bytes[12] = 0xFF;
  bytes[13] = 0xFF;
  bytes[14] = 0xFF;
  bytes[15] = 0x7F;
  CHECK(!dw::ipc::DecodeHeader(bytes.data(), bytes.size(), &decoded, &error));
  CHECK(error.find("1 MiB") != std::string::npos);
}

TEST_CASE(IpcFrameRejectsTooLargePayload) {
  std::vector<uint8_t> frame;
  std::string error;
  CHECK(!dw::ipc::EncodeFrame(dw::ipc::MessageType::kScene, 1,
                              std::string(dw::ipc::kMaxPayloadBytes + 1, 'x'), &frame,
                              &error));
  CHECK(dw::ipc::EncodeFrame(dw::ipc::MessageType::kScene, 5, "{}", &frame, &error));
  CHECK_EQ(frame.size(), dw::ipc::kHeaderSize + 2);
}

TEST_CASE(IpcPipeRejectsShortHeaderAndClosedPipe) {
  const std::wstring pipe_name = dw::ipc::MakePipeName(L"DesktopWidget.UnitTest");
  dw::ipc::PipeConnection server;
  std::string error;
  CHECK(server.CreateServer(pipe_name, nullptr, &error));
  std::thread client([pipe_name] {
    Sleep(80);
    HANDLE handle = CreateFileW(pipe_name.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0,
                                nullptr);
    if (handle == INVALID_HANDLE_VALUE) return;
    const char partial[5] = {'W', 'D', 'G', 'T', 1};
    DWORD written = 0;
    WriteFile(handle, partial, sizeof(partial), &written, nullptr);
    CloseHandle(handle);
  });
  CHECK(server.Connect(3000, &error));
  dw::ipc::Header header;
  std::string payload;
  CHECK(!server.ReceiveFrame(&header, &payload, 1000, &error));
  client.join();
  server.Close();
}

TEST_CASE(IpcPipeRejectsOversizeHeader) {
  const std::wstring pipe_name = dw::ipc::MakePipeName(L"DesktopWidget.UnitTestOversize");
  dw::ipc::PipeConnection server;
  std::string error;
  CHECK(server.CreateServer(pipe_name, nullptr, &error));
  std::thread client([pipe_name] {
    Sleep(80);
    HANDLE handle = CreateFileW(pipe_name.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0,
                                nullptr);
    if (handle == INVALID_HANDLE_VALUE) return;
    dw::ipc::Header header;
    header.type = dw::ipc::MessageType::kScene;
    header.payload_bytes = 0x7FFFFFFF;
    const std::vector<uint8_t> bytes = dw::ipc::EncodeHeader(header);
    DWORD written = 0;
    WriteFile(handle, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr);
    CloseHandle(handle);
  });
  CHECK(server.Connect(3000, &error));
  dw::ipc::Header header;
  std::string payload;
  CHECK(!server.ReceiveFrame(&header, &payload, 1000, &error));
  client.join();
  server.Close();
}
