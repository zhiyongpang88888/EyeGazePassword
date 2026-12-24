#include "PasswordGate.h"

void PasswordGate::inputDigit(char d)
{
    if (state_ != 0) return; // 已有结果，先 clear() 或 backspace()。
    if (buf_.size() < (size_t)kLen) buf_.push_back(d);
    if (buf_.size() == (size_t)kLen)
        state_ = verify() ? 1 : 2;
}

void PasswordGate::clear()
{
    buf_.clear();
    state_ = 0;
}

bool PasswordGate::backspace()
{
    if (buf_.empty()) return false;
    buf_.pop_back();
    state_ = 0; // 旧校验结果不再适用于编辑后的密码。
    return true;
}

bool PasswordGate::verify() const
{
    return buf_ == password_;
}
