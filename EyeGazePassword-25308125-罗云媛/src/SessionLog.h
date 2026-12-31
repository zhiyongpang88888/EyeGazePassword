// SessionLog.h —— 会话事件日志（CSV），用于评估：每位输入耗时、正确率、锁定事件等
#pragma once
#include <cstdio>
#include <string>

class SessionLog {
public:
    bool open(const std::string& dir, long long tStart, std::string& pathOut) {
        char buf[512];
        std::snprintf(buf, sizeof(buf), "%s/session_%lld.csv", dir.c_str(), tStart);
        path_ = buf;
        f_ = std::fopen(path_.c_str(), "w");
        if (!f_) return false;
        std::fputs("t_ms,event,cell,digit,gx,gy,dist,note\n", f_);
        pathOut = path_;
        return true;
    }
    void event(long long tMs, const std::string& ev, int cell = -1, int digit = -1,
               float gx = 0, float gy = 0, float dist = 0, const std::string& note = "") {
        if (!f_) return;
        std::fprintf(f_, "%lld,%s,%d,%d,%.4f,%.4f,%.3f,%s\n", tMs, ev.c_str(), cell, digit, gx, gy, dist, note.c_str());
        std::fflush(f_);
    }
    ~SessionLog() { if (f_) std::fclose(f_); }
private:
    std::FILE* f_ = nullptr;
    std::string path_;
};
