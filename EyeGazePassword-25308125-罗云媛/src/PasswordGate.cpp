// PasswordGate.cpp —— 密码门控实现
#include "PasswordGate.h"
#include "Sha256.h"
#include <fstream>
#include <sstream>

bool PasswordGate::save(std::string& err) {
    std::ofstream f(path_);
    if (!f) { err = "无法写入密码文件: " + path_; return false; }
    f << "# EyeGazePassword credential file (salt + sha256)\n";
    f << "salt=" << saltHex_ << "\nhash=" << hashHex_ << "\n";
    return true;
}

bool PasswordGate::open(const std::string& path, const std::string& defaultPin, std::string& err) {
    path_ = path;
    std::ifstream f(path);
    if (f) {
        std::string line;
        while (std::getline(f, line)) {
            if (line.empty() || line[0] == '#') continue;
            if (line.rfind("salt=", 0) == 0) saltHex_ = line.substr(5);
            else if (line.rfind("hash=", 0) == 0) hashHex_ = line.substr(5);
        }
        if (saltHex_.size() >= 16 && hashHex_.size() == 64) return true;
        err = "密码文件格式异常，将重新创建";
    }
    saltHex_ = random_hex(16);
    hashHex_ = hashPin(saltHex_, defaultPin);
    return save(err);
}

bool PasswordGate::changePin(const std::string& newPin, std::string& err) {
    if (!checkFormat(newPin, pinLen)) { err = "新密码必须为 " + std::to_string(pinLen) + " 位数字"; return false; }
    saltHex_ = random_hex(16);             // 改密码同时换盐
    hashHex_ = hashPin(saltHex_, newPin);
    reset();
    attempts_ = 0;
    lockUntil_ = 0;                        // 改密码属于控制台管理员操作，同时解除锁定
    return save(err);
}
