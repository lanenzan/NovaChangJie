// NovaChangJie - client of the NovaChangJieLM helper: sends sentence mode's
// best few conversions and gets neural language model scores back.
//
// Each call connects, asks and disconnects within a short deadline, so a
// missing, busy or stuck helper only means sentence mode keeps its own order.
// If the helper is not running, the client can start it (see SetHelperPath).
#pragma once

#include <windows.h>

#include <string>
#include <vector>

#include "Engine.h"

namespace nova {

class LmClient : public SentenceScorer {
public:
    explicit LmClient(DWORD timeoutMs = 60) : timeoutMs_(timeoutMs) {}
    ~LmClient() override;
    LmClient(const LmClient&) = delete;
    LmClient& operator=(const LmClient&) = delete;
    bool Score(const std::vector<std::u16string>& sentences, std::vector<float>* logProbs) override;
    // Has the helper load the model, if it may not have it any more, without
    // waiting for it. Starts the helper if it is not running.
    void Prepare() override;
    // NovaChangJieLM.exe to start when the helper is not running. It is only
    // started from an ordinary process: not elevated, not an app container,
    // medium integrity (so it never runs with more or fewer rights than the user).
    void SetHelperPath(std::wstring path) { helperPath_ = std::move(path); }

private:
    bool Init();
    // Connects to the user's own helper; null if there is none.
    HANDLE Connect(ULONGLONG now);
    void ClosePrepared();
    // Sends the request to load the model, without waiting for the reply.
    bool SendPrepare(ULONGLONG now);
    // Whether the helper was started now.
    bool StartHelper();

    DWORD timeoutMs_;
    bool initialized_ = false;
    std::wstring pipeName_;
    std::vector<BYTE> userSid_;
    ULONGLONG retryAfter_ = 0;  // Do not try again before this tick count.
    ULONGLONG lastUse_ = 0;     // When the helper was last asked something, or 0.
    HANDLE prepared_ = nullptr;  // Prepare's connection, open until the helper has surely read it.
    std::wstring helperPath_;
    ULONGLONG startAfter_ = 0;  // Do not start the helper again before this.
    ULONGLONG startingUntil_ = 0;  // A helper started by this client is still coming up.
    bool loadPending_ = false;  // That helper has not been asked to load the model yet.
};

// The current user's SID (from the process token) as a string and as bytes.
bool CurrentUserSid(std::wstring* text, std::vector<BYTE>* sid);

}  // namespace nova
