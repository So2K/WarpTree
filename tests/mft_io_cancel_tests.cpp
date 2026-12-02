// Exact MFT I/O helpers on owned local named pipes; no volume is opened.
#include "../src/scan_mft.cpp"
#include <array>
#include <cstdio>
#include <future>

static int checks = 0, failures = 0;
static void Check(bool good, const char* label) {
    ++checks; if (!good) ++failures;
    std::printf("%s %s\n", good ? "PASS" : "FAIL", label);
}
struct Pipe {
    HANDLE server = INVALID_HANDLE_VALUE, client = INVALID_HANDLE_VALUE;
    bool Open() {
        const std::wstring name = L"\\\\.\\pipe\\WarpTreeMftCancel-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
        server = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, 1, 4096, 4096, 0, nullptr);
        if (server == INVALID_HANDLE_VALUE) return false;
        OVERLAPPED connection{}; connection.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        const BOOL connected = ConnectNamedPipe(server, &connection);
        const DWORD error = connected ? ERROR_SUCCESS : GetLastError();
        if (!connected && error != ERROR_IO_PENDING && error != ERROR_PIPE_CONNECTED) { CloseHandle(connection.hEvent); return false; }
        client = CreateFileW(name.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        DWORD transferred = 0;
        bool ok = client != INVALID_HANDLE_VALUE;
        if (error == ERROR_IO_PENDING) {
            if (!ok) CancelIoEx(server, &connection);
            ok = GetOverlappedResult(server, &connection, &transferred, TRUE) != FALSE && ok;
        }
        CloseHandle(connection.hEvent); return ok;
    }
    ~Pipe() {
        if (client != INVALID_HANDLE_VALUE) CloseHandle(client);
        if (server != INVALID_HANDLE_VALUE) CloseHandle(server);
    }
};
int main() {
    Pipe pipe;
    const bool opened = pipe.Open();
    Check(opened, "owned local pipe connection is ready without opening a disk volume");
    if (!opened) return 1;
    HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::array<unsigned char, 16> buffer; buffer.fill(0xA5);
    OVERLAPPED read{}; read.hEvent = event;
    const BOOL started = ReadFile(pipe.server, buffer.data(), (DWORD)buffer.size(), nullptr, &read);
    Check(!started && GetLastError() == ERROR_IO_PENDING, "read is demonstrably pending before cancellation");
    std::atomic<bool> cancel{false}, waiting{false}; DWORD transferred = 0;
    auto completion = std::async(std::launch::async, [&] { waiting = true; return AwaitIo(pipe.server, read, transferred, &cancel); });
    while (!waiting.load()) std::this_thread::yield();
    cancel = true;
    const bool ready = completion.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    const bool completed = completion.get();
    Check(ready && !completed, "actual AwaitIo cancels the outstanding operation and returns failure");
    DWORD finalBytes = 0;
    const BOOL drained = GetOverlappedResult(pipe.server, &read, &finalBytes, FALSE);
    Check(!drained && GetLastError() == ERROR_OPERATION_ABORTED, "cancellation drains I/O before the OVERLAPPED and buffer can leave scope");
    Check(std::all_of(buffer.begin(), buffer.end(), [](unsigned char value) { return value == 0xA5; }), "cancelled pending read leaves the destination buffer untouched");

    cancel = false; ResetEvent(event); read = {}; read.hEvent = event;
    const char expected[] = "fixture";
    const BOOL next = ReadFile(pipe.server, buffer.data(), sizeof(expected), nullptr, &read);
    const DWORD pendingError = next ? ERROR_SUCCESS : GetLastError();
    DWORD written = 0;
    const bool sent = WriteFile(pipe.client, expected, sizeof(expected), &written, nullptr) != FALSE && written == sizeof(expected);
    transferred = 0;
    const bool readBack = (next || pendingError == ERROR_IO_PENDING) && AwaitIo(pipe.server, read, transferred, &cancel);
    Check(sent && readBack && transferred == sizeof(expected) && std::memcmp(buffer.data(), expected, sizeof(expected)) == 0,
          "the same handle performs a complete valid read after the cancelled request");

    buffer.fill(0xA5); cancel = true;
    Check(!ReadAt(pipe.server, 0, buffer.data(), (DWORD)buffer.size(), event, &cancel) &&
          std::all_of(buffer.begin(), buffer.end(), [](unsigned char value) { return value == 0xA5; }),
          "pre-cancelled ReadAt does not submit another read or alter its buffer");
    VolScan scan; std::atomic<uint64_t> progress{0}; std::wstring error;
    Check(!ScanVolumeMft(L'?', scan, &progress, error, &cancel) && scan.nodes.empty() && progress.load() == 0,
          "pre-cancelled public MFT entry point does not access a volume");
    CloseHandle(event);
    std::printf("%d assertions, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
