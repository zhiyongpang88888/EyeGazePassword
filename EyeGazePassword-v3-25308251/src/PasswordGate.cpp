#include "PasswordGate.h"

void PasswordGate::inputDigit(char d)
{
    if (state_ != 0) clear();                 // 有结果后再输入 = 重新开始
    if (buf_.size() < (size_t)kLen) buf_.push_back(d);
}

void PasswordGate::backspace()
{
    if (!buf_.empty()) buf_.pop_back();
    state_ = 0;                               // 退格后回到"可编辑"
}

bool PasswordGate::confirm()
{
    if (buf_.size() != (size_t)kLen) {        // 位数不够，不判错，只提示
        state_ = 0;
        return false;
    }
    state_ = verify() ? 1 : 2;
    return true;
}

void PasswordGate::clear()
{
    buf_.clear();
    state_ = 0;
}

bool PasswordGate::verify() const
{
    return buf_ == password_;
}
