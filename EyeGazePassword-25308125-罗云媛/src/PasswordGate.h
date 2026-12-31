// PasswordGate.h —— 密码门控（E5：SHA-256 加盐哈希存储 + 错误锁定）
#pragma once
#include "Sha256.h"
#include <string>

class PasswordGate {
public:
    enum Status { INPUTTING, GRANTED, WRONG, LOCKED };

    int maxAttempts = 5;        // 连错次数上限
    int lockMs = 30000;         // 锁定时长
    int pinLen = 4;

    // 打开密码文件；不存在则以 defaultPin 创建。文件只存 salt 和 SHA-256(salt+pin)。
    bool open(const std::string& path, const std::string& defaultPin, std::string& err);
    bool changePin(const std::string& newPin, std::string& err);
    static bool checkFormat(const std::string& pin, int len) {
        if ((int)pin.size() != len) return false;
        for (char c : pin) if (c < '0' || c > '9') return false;
        return true;
    }

    bool locked(long long now) const { return now < lockUntil_; }
    int lockRemainingMs(long long now) const { return locked(now) ? (int)(lockUntil_ - now) : 0; }
    int attempts() const { return attempts_; }

    Status pushDigit(int d, long long now) {
        if (locked(now)) return LOCKED;
        if ((int)buf_.size() >= pinLen) return INPUTTING;
        buf_.push_back((char)('0' + d));
        if ((int)buf_.size() < pinLen) return INPUTTING;
        std::string h = hashPin(saltHex_, buf_);
        if (h == hashHex_) { attempts_ = 0; return GRANTED; }
        if (++attempts_ >= maxAttempts) { lockUntil_ = now + lockMs; attempts_ = 0; }
        return WRONG;
    }
    void reset() { buf_.clear(); }
    const std::string& buffer() const { return buf_; }
    int size() const { return (int)buf_.size(); }
    bool full() const { return (int)buf_.size() >= pinLen; }

    static std::string hashPin(const std::string& saltHex, const std::string& pin) {
        return sha256_hex(saltHex + pin);    // 盐（十六进制串）与密码拼接后求哈希
    }

private:
    bool save(std::string& err);
    std::string path_, saltHex_, hashHex_, buf_;
    int attempts_ = 0;
    long long lockUntil_ = 0;
};
