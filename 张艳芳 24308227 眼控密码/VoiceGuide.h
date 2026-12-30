#pragma once
#pragma once
#include <string>
#include <iostream>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <sapi.h>
#include <sphelper.h>
#pragma comment(lib, "sapi.lib")
#pragma comment(lib, "ole32.lib")
#endif

class VoiceGuide {
public:
    VoiceGuide() = default;
    ~VoiceGuide() { shutdown(); }

    bool init() {
#ifdef _WIN32
        if (inited_) return ok_;
        inited_ = true;

        HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
            ok_ = false;
            return false;
        }

        hr = CoCreateInstance(CLSID_SpVoice, nullptr, CLSCTX_ALL,
            IID_ISpVoice, (void**)&voice_);
        if (FAILED(hr) || !voice_) {
            ok_ = false;
            return false;
        }

        // 尝试寻找中文语音
        chineseVoice_ = false;
        IEnumSpObjectTokens* cpEnum = nullptr;
        if (SUCCEEDED(SpEnumTokens(SPCAT_VOICES, nullptr, nullptr, &cpEnum)) && cpEnum) {
            ISpObjectToken* cpToken = nullptr;
            ULONG ulCount = 0;
            cpEnum->GetCount(&ulCount);
            for (ULONG i = 0; i < ulCount; ++i) {
                if (cpEnum->Item(i, &cpToken) == S_OK && cpToken) {
                    WCHAR* desc = nullptr;
                    if (SUCCEEDED(SpGetDescription(cpToken, &desc)) && desc) {
                        std::wstring w(desc);
                        if (w.find(L"Chinese") != std::wstring::npos ||
                            w.find(L"中文") != std::wstring::npos ||
                            w.find(L"Huihui") != std::wstring::npos ||
                            w.find(L"Yaoyao") != std::wstring::npos ||
                            w.find(L"Kangkang") != std::wstring::npos) {
                            voice_->SetVoice(cpToken);
                            chineseVoice_ = true;
                            CoTaskMemFree(desc);
                            cpToken->Release();
                            break;
                        }
                        CoTaskMemFree(desc);
                    }
                    cpToken->Release();
                }
            }
            cpEnum->Release();
        }

        ok_ = true;
        return true;
#else
        ok_ = false;
        return false;
#endif
    }

    void shutdown() {
#ifdef _WIN32
        if (voice_) {
            voice_->Speak(L"", SPF_PURGEBEFORESPEAK, nullptr);
            voice_->Release();
            voice_ = nullptr;
        }
#endif
    }

    bool enabled() const { return enabled_; }

    void toggle() { enabled_ = !enabled_; }

    void say(const wchar_t* zh, const wchar_t* en) {
        if (!enabled_ || !ok_) return;
#ifdef _WIN32
        if (!voice_) return;
        const wchar_t* text = chineseVoice_ ? zh : en;
        if (text && *text) {
            voice_->Speak(text, SPF_ASYNC | SPF_PURGEBEFORESPEAK, nullptr);
        }
#else
        (void)zh;
        (void)en;
#endif
    }

    bool chineseVoice() const { return chineseVoice_; }

private:
    bool enabled_ = true;
    bool ok_ = false;
    bool inited_ = false;
    bool chineseVoice_ = false;

#ifdef _WIN32
    ISpVoice* voice_ = nullptr;
#endif
};