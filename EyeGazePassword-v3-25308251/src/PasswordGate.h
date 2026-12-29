#pragma once
#include <string>

// 【任务5】密码输入
// demo 只做内存比对，密码写死为 "1234"
// 扩展方向：改存文件/数据库、加盐哈希、支持修改密码等
//
// 交互说明（v3）：满位不再自动校验，改由"确定键"提交；
// 因此支持 退格（撤回一位）与不足 4 位时的提示。
class PasswordGate {
public:
    static const int kLen = 4; // 固定 4 位密码

    // 追加一位数字（0-9）；已有结果时视为重新开始
    void inputDigit(char d);
    // 撤回最后一位（退格键 / 眼控 DEL）
    void backspace();
    // 确定：满 kLen 位才真正校验，返回是否已校验
    bool confirm();
    void clear();

    // 校验结果：0=还没输完 1=正确 2=错误
    int state() const { return state_; }
    const std::string& entered() const { return buf_; }

private:
    bool verify() const;

    std::string buf_;
    std::string password_ = "1234";
    int state_ = 0;
};
