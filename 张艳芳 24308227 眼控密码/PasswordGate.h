#pragma once
#pragma once
#include <string>
#include <fstream>
#include <ctime>
#include <iostream>
#include "Sha256.h"

class PasswordGate {
public:
    static constexpr int kLen = 4;   // 4位演示密码

    // 返回 false 表示初始化失败（仍可用内存默认密码兜底）
    bool init(const std::string& filePath,
        int maxAttempts = 3,
        int lockSeconds = 30,
        const std::string& defaultPin = "1234") {
        file_ = filePath;
        maxAttempts_ = maxAttempts;
        lockSeconds_ = lockSeconds;
        state_ = 0;
        entered_.clear();
        failCount_ = 0;
        lockUntil_ = 0;

        if (!load()) {
            salt_ = Sha256::randomSaltHex();
            hash_ = Sha256::hashHex(salt_ + defaultPin);
            save();
            std::cout << "[SECURITY] init default PIN (1234) -> " << file_ << "\n";
        }
        return true;
    }

    void clear() {
        entered_.clear();
        if (state_ == 1 || state_ == 2) state_ = 0;
    }

    // 输入一位数字；自动校验 4 位
    void inputDigit(char c) {
        if (c < '0' || c > '9') return;
        if (isLocked()) return;
        if (state_ == 1) return;             // 已授权
        if (state_ == 2) { state_ = 0; entered_.clear(); }

        entered_.push_back(c);
        if ((int)entered_.size() >= kLen) verify();
    }

    // 供键盘/控制台整体输入时校验
    void submitPin(const std::string& pin) {
        if (isLocked()) return;
        entered_ = pin;
        if ((int)entered_.size() >= kLen) verify();
        else verify(); // 不足4位也按当前校验
    }

    int state() const { return state_; }          // 0=输入中 1=正确 2=错误/锁定提示
    const std::string& entered() const { return entered_; }

    bool isLocked() const {
        return lockUntil_ > 0 && (int)std::time(nullptr) < lockUntil_;
    }

    int lockRemainSeconds() const {
        if (!isLocked()) return 0;
        return lockUntil_ - (int)std::time(nullptr);
    }

    int failCount() const { return failCount_; }
    int maxAttempts() const { return maxAttempts_; }

    // 修改密码：需验证旧密码；成功后重置失败计数并落盘
    bool changePassword(const std::string& oldPin, const std::string& newPin) {
        if (newPin.size() != kLen) return false;
        for (char c : newPin) if (c < '0' || c > '9') return false;

        std::string oldHash = Sha256::hashHex(salt_ + oldPin);
        if (oldHash != hash_) {
            ++failCount_;
            if (failCount_ >= maxAttempts_) {
                failCount_ = 0;
                lockUntil_ = (int)std::time(nullptr) + lockSeconds_;
            }
            return false;
        }
        salt_ = Sha256::randomSaltHex();
        hash_ = Sha256::hashHex(salt_ + newPin);
        failCount_ = 0;
        lockUntil_ = 0;
        save();
        return true;
    }

private:
    void verify() {
        std::string h = Sha256::hashHex(salt_ + entered_);
        if (entered_.size() == kLen && h == hash_) {
            state_ = 1;          // 正确
            failCount_ = 0;
            lockUntil_ = 0;
            save();
        }
        else {
            state_ = 2;          // 错误
            entered_.clear();
            ++failCount_;
            if (failCount_ >= maxAttempts_) {
                failCount_ = 0;
                lockUntil_ = (int)std::time(nullptr) + lockSeconds_;
                std::cout << "[SECURITY] too many failures, locked "
                    << lockSeconds_ << "s\n";
            }
            save();
        }
    }

    bool load() {
        std::ifstream f(file_);
        if (!f.good()) return false;
        std::string s, h;
        int fc = 0, lu = 0;
        if (!(f >> s >> h >> fc >> lu)) return false;
        if (s.empty() || h.empty()) return false;
        salt_ = s;
        hash_ = h;
        failCount_ = fc;
        lockUntil_ = lu;
        return true;
    }

    void save() const {
        std::ofstream f(file_);
        if (!f.good()) return;
        f << salt_ << "\n" << hash_ << "\n"
            << failCount_ << "\n" << lockUntil_ << "\n";
    }

    std::string file_;
    std::string salt_;
    std::string hash_;
    std::string entered_;
    int state_ = 0;
    int failCount_ = 0;
    int lockUntil_ = 0;
    int maxAttempts_ = 3;
    int lockSeconds_ = 30;
};