#include "LmClient.h"

#include <aclapi.h>
#include <sddl.h>

#include <cstring>
#include <utility>

#include "LmProtocol.h"
#include "NovaIds.h"

namespace nova {

namespace {

constexpr ULONGLONG kRetryMissingMs = 3000;  // Helper not running.
constexpr ULONGLONG kRetryStartingMs = 300;  // Helper just started: its pipe appears soon.
constexpr ULONGLONG kStartingMs = 5000;      // How long a started helper counts as starting.
constexpr ULONGLONG kLoadMs = 500;           // The model takes about this long to load.
constexpr ULONGLONG kRetryFailedMs = 1000;   // Timeout or bad reply.
constexpr ULONGLONG kRetryForeignMs = 60000;  // Pipe owned by someone else.
constexpr ULONGLONG kRestartMs = 60000;  // Between attempts to start the helper.
constexpr ULONGLONG kPrepareMs = 5 * 60000;  // The helper keeps the model for at least this long (kIdleUnloadMs).

class Handle {
public:
    explicit Handle(HANDLE h = nullptr) : h_(h) {}
    ~Handle() {
        if (h_ && h_ != INVALID_HANDLE_VALUE) {
            CloseHandle(h_);
        }
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    HANDLE get() const { return h_; }
    HANDLE release() { return std::exchange(h_, nullptr); }
    bool valid() const { return h_ && h_ != INVALID_HANDLE_VALUE; }

private:
    HANDLE h_;
};

// Overlapped read or write that gives up at `deadline` (GetTickCount64).
bool Transfer(HANDLE pipe, bool write, void* data, DWORD size, DWORD* done, ULONGLONG deadline) {
    Handle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!event.valid()) {
        return false;
    }
    OVERLAPPED ov = {};
    ov.hEvent = event.get();
    BOOL ok = write ? WriteFile(pipe, data, size, nullptr, &ov) : ReadFile(pipe, data, size, nullptr, &ov);
    if (!ok && GetLastError() != ERROR_IO_PENDING) {
        return false;
    }
    ULONGLONG now = GetTickCount64();
    DWORD wait = now >= deadline ? 0 : static_cast<DWORD>(deadline - now);
    if (WaitForSingleObject(ov.hEvent, wait) != WAIT_OBJECT_0) {
        CancelIoEx(pipe, &ov);
        GetOverlappedResult(pipe, &ov, done, TRUE);  // Wait for the cancellation.
        return false;
    }
    return GetOverlappedResult(pipe, &ov, done, FALSE) != FALSE;
}

// The integrity level of a token (SECURITY_MANDATORY_..._RID), or 0 if unknown.
DWORD IntegrityLevel(HANDLE token) {
    alignas(TOKEN_MANDATORY_LABEL) BYTE buffer[64];
    DWORD size = 0;
    if (!GetTokenInformation(token, TokenIntegrityLevel, buffer, sizeof(buffer), &size)) {
        return 0;
    }
    PSID label = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(buffer)->Label.Sid;
    return *GetSidSubAuthority(label, *GetSidSubAuthorityCount(label) - 1);
}

// A sandboxed process (low integrity) of this user can create a pipe with the
// helper's name and the right owner, to read what is typed in other apps. The
// label of the pipe does not tell: the helper sets it to low itself, so that
// sandboxed apps can connect. So look at the process that serves the pipe.
bool ServedByOrdinaryProcess(HANDLE pipe) {
    HANDLE raw = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw)) {
        return false;
    }
    Handle own(raw);
    if (IntegrityLevel(own.get()) < SECURITY_MANDATORY_MEDIUM_RID) {
        return true;  // Sandboxed itself: it may not look at the helper's process.
    }
    ULONG pid = 0;
    if (!GetNamedPipeServerProcessId(pipe, &pid)) {
        return false;
    }
    Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    raw = nullptr;
    if (!process.valid() || !OpenProcessToken(process.get(), TOKEN_QUERY, &raw)) {
        return false;
    }
    Handle server(raw);
    return IntegrityLevel(server.get()) >= SECURITY_MANDATORY_MEDIUM_RID;
}

// Whether this process runs with the user's ordinary rights.
bool OrdinaryProcess() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return false;
    }
    Handle tokenHandle(token);
    DWORD size = 0, appContainer = 0;
    TOKEN_ELEVATION_TYPE elevation = TokenElevationTypeDefault;
    if (!GetTokenInformation(token, TokenIsAppContainer, &appContainer, sizeof(appContainer), &size) || appContainer) {
        return false;
    }
    if (!GetTokenInformation(token, TokenElevationType, &elevation, sizeof(elevation), &size) ||
        elevation == TokenElevationTypeFull) {
        return false;
    }
    return IntegrityLevel(token) == SECURITY_MANDATORY_MEDIUM_RID;
}

}  // namespace

bool CurrentUserSid(std::wstring* text, std::vector<BYTE>* sid) {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return false;
    }
    Handle tokenHandle(token);
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    std::vector<BYTE> buffer(size);
    if (size == 0 || !GetTokenInformation(token, TokenUser, buffer.data(), size, &size)) {
        return false;
    }
    PSID user = reinterpret_cast<TOKEN_USER*>(buffer.data())->User.Sid;
    wchar_t* str = nullptr;
    if (!ConvertSidToStringSidW(user, &str)) {
        return false;
    }
    if (text) {
        *text = str;
    }
    LocalFree(str);
    if (sid) {
        sid->assign(static_cast<BYTE*>(user), static_cast<BYTE*>(user) + GetLengthSid(user));
    }
    return true;
}

bool LmClient::Init() {
    if (initialized_) {
        return !pipeName_.empty();
    }
    initialized_ = true;
    std::wstring sid;
    if (!CurrentUserSid(&sid, &userSid_)) {
        return false;
    }
    pipeName_ = std::wstring(kLmPipePrefix) + sid;
    return true;
}

bool LmClient::StartHelper() {
    ULONGLONG now = GetTickCount64();
    if (helperPath_.empty() || now < startAfter_) {
        return false;
    }
    startAfter_ = now + kRestartMs;
    if (GetFileAttributesW(helperPath_.c_str()) == INVALID_FILE_ATTRIBUTES || !OrdinaryProcess()) {
        return false;
    }
    std::wstring dir = helperPath_.substr(0, helperPath_.find_last_of(L'\\') + 1);
    std::wstring cmd = L"\"" + helperPath_ + L"\"";
    STARTUPINFOW si = {sizeof(si)};
    PROCESS_INFORMATION pi = {};
    // Out of the app's job if allowed, so closing the app does not end it.
    for (DWORD flags : {DWORD(CREATE_BREAKAWAY_FROM_JOB | CREATE_NEW_PROCESS_GROUP), DWORD(CREATE_NEW_PROCESS_GROUP)}) {
        if (CreateProcessW(helperPath_.c_str(), cmd.data(), nullptr, nullptr, FALSE, flags, nullptr, dir.c_str(), &si,
                           &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            return true;
        }
    }
    return false;
}

HANDLE LmClient::Connect(ULONGLONG now) {
    if (!Init() || now < retryAfter_) {
        return nullptr;
    }
    // Identification level only: a pipe server cannot act as this user.
    const DWORD flags = FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION;
    const DWORD access = GENERIC_READ | GENERIC_WRITE | READ_CONTROL;
    HANDLE raw = CreateFileW(pipeName_.c_str(), access, 0, nullptr, OPEN_EXISTING, flags, nullptr);
    if (raw == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PIPE_BUSY && WaitNamedPipeW(pipeName_.c_str(), 20)) {
        raw = CreateFileW(pipeName_.c_str(), access, 0, nullptr, OPEN_EXISTING, flags, nullptr);
    }
    Handle pipe(raw);
    if (!pipe.valid()) {
        const bool missing = GetLastError() == ERROR_FILE_NOT_FOUND;
        retryAfter_ = now + kRetryMissingMs;
        if (missing && StartHelper()) {
            // It has no model yet: ask for it as soon as the pipe is there.
            startingUntil_ = now + kStartingMs;
            loadPending_ = true;
        }
        if (missing && now < startingUntil_) {
            retryAfter_ = now + kRetryStartingMs;
        }
        return nullptr;
    }

    // Only talk to a helper started by this user: anyone can create a pipe
    // with this name, but not one owned by our SID.
    PSID owner = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    bool ours = GetSecurityInfo(pipe.get(), SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION, &owner, nullptr, nullptr,
                                nullptr, &sd) == ERROR_SUCCESS &&
                owner && EqualSid(owner, userSid_.data());
    if (sd) {
        LocalFree(sd);
    }
    if (!ours || !ServedByOrdinaryProcess(pipe.get())) {
        retryAfter_ = now + kRetryForeignMs;
        return nullptr;
    }
    DWORD mode = PIPE_READMODE_MESSAGE;
    SetNamedPipeHandleState(pipe.get(), &mode, nullptr, nullptr);
    return pipe.release();
}

LmClient::~LmClient() { ClosePrepared(); }

void LmClient::ClosePrepared() {
    if (prepared_) {
        CloseHandle(prepared_);
        prepared_ = nullptr;
    }
}

void LmClient::Prepare() {
    const ULONGLONG now = GetTickCount64();
    if (lastUse_ != 0 && now - lastUse_ < kPrepareMs) {
        return;
    }
    SendPrepare(now);
}

bool LmClient::SendPrepare(ULONGLONG now) {
    ClosePrepared();
    Handle pipe(Connect(now));
    if (!pipe.valid()) {
        return false;
    }
    uint32_t request[2] = {kLmMagic, 0};
    DWORD done = 0;
    // The pipe takes the request at once; the reply is not needed.
    if (!Transfer(pipe.get(), true, request, sizeof(request), &done, now + timeoutMs_)) {
        return false;
    }
    lastUse_ = now;
    prepared_ = pipe.release();
    loadPending_ = false;
    return true;
}

bool LmClient::Score(const std::vector<std::u16string>& sentences, std::vector<float>* logProbs) {
    if (sentences.empty() || sentences.size() > kLmMaxSentences) {
        return false;
    }
    const ULONGLONG now = GetTickCount64();
    const ULONGLONG deadline = now + timeoutMs_;
    if (now < retryAfter_) {
        return false;  // Also leaves Prepare's connection open for the helper to read.
    }
    if (loadPending_) {
        // The helper was just started. Have it load the model and score the
        // next conversion, instead of waiting here for the model and timing out.
        if (SendPrepare(now)) {
            retryAfter_ = now + kLoadMs;
        }
        return false;
    }
    ClosePrepared();
    Handle pipe(Connect(now));
    if (!pipe.valid()) {
        return false;
    }

    std::vector<BYTE> request;
    auto put32 = [&](uint32_t v) {
        const BYTE* p = reinterpret_cast<const BYTE*>(&v);
        request.insert(request.end(), p, p + 4);
    };
    put32(kLmMagic);
    put32(static_cast<uint32_t>(sentences.size()));
    for (const std::u16string& s : sentences) {
        uint32_t length = static_cast<uint32_t>(std::min<size_t>(s.size(), kLmMaxLength));
        put32(length);
        const BYTE* p = reinterpret_cast<const BYTE*>(s.data());
        request.insert(request.end(), p, p + length * sizeof(char16_t));
    }

    BYTE reply[kLmMaxReply];
    DWORD done = 0;
    bool ok = Transfer(pipe.get(), true, request.data(), static_cast<DWORD>(request.size()), &done, deadline) &&
              done == request.size() && Transfer(pipe.get(), false, reply, sizeof(reply), &done, deadline);
    uint32_t magic = 0, count = 0;
    if (ok && done >= 8) {
        std::memcpy(&magic, reply, 4);
        std::memcpy(&count, reply + 4, 4);
    }
    if (!ok || magic != kLmMagic || count != sentences.size() || done != 8 + count * 4) {
        retryAfter_ = now + (ok ? kRetryMissingMs : kRetryFailedMs);
        return false;
    }
    lastUse_ = now;
    logProbs->resize(count);
    std::memcpy(logProbs->data(), reply + 8, count * 4);
    return true;
}

}  // namespace nova
