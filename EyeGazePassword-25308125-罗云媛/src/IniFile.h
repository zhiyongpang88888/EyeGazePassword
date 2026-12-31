// IniFile.h —— 极简 INI 配置读写（E7）。键写法 "section.name"，忽略注释 ; 与 #
#pragma once
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

class IniFile {
public:
    explicit IniFile(const std::string& path) : path_(path) {
        std::ifstream f(path_);
        std::string line, section;
        while (std::getline(f, line)) {
            line = trim(line);
            if (line.empty() || line[0] == ';' || line[0] == '#') continue;
            if (line.front() == '[' && line.back() == ']') { section = line.substr(1, line.size() - 2); continue; }
            auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string k = trim(line.substr(0, eq)), v = trim(line.substr(eq + 1));
            std::string cr = v.find(';') != std::string::npos ? v.substr(0, v.find(';')) : v;
            set(section.empty() ? k : section + "." + k, trim(cr));
        }
    }
    bool loaded() const { return std::ifstream(path_).good(); }

    std::string get(const std::string& key, const std::string& def) const {
        for (auto& kv : kv_) if (kv.first == key) return kv.second;
        return def;
    }
    int getInt(const std::string& key, int def) const {
        try { return std::stoi(get(key, "")); } catch (...) { return def; }
    }
    double getDouble(const std::string& key, double def) const {
        try { return std::stod(get(key, "")); } catch (...) { return def; }
    }
    bool getBool(const std::string& key, bool def) const {
        std::string v = get(key, "");
        if (v.empty()) return def;
        return v == "1" || v == "true" || v == "yes" || v == "on";
    }
    void set(const std::string& key, const std::string& val) {
        for (auto& kv : kv_) if (kv.first == key) { kv.second = val; return; }
        kv_.emplace_back(key, val);
    }
    bool save() const {
        std::ofstream f(path_);
        if (!f) return false;
        std::string cur;
        for (auto& kv : kv_) {
            std::string sec = kv.first.substr(0, kv.first.find('.'));
            std::string name = kv.first.substr(kv.first.find('.') + 1);
            if (sec != cur) { f << "\n[" << sec << "]\n"; cur = sec; }
            f << name << "=" << kv.second << "\n";
        }
        return true;
    }

private:
    static std::string trim(const std::string& s) {
        size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
        return a == std::string::npos ? "" : s.substr(a, b - a + 1);
    }
    std::string path_;
    std::vector<std::pair<std::string, std::string>> kv_;
};
