#pragma once
#pragma once
#include <string>
#include <fstream>
#include <sstream>
#include <map>
#include <algorithm>
#include <cctype>

class Config {
public:
    std::map<std::string, std::string> kv;

    bool load(const std::string& path) {
        std::ifstream f(path);
        if (!f.good()) return false;
        std::string line;
        while (std::getline(f, line)) {
            // 去注释与空白
            auto pos = line.find_first_of("#;");
            if (pos != std::string::npos) line = line.substr(0, pos);
            line.erase(0, line.find_first_not_of(" \t\r\n"));
            if (line.empty()) continue;
            line.erase(line.find_last_not_of(" \t\r\n") + 1);
            auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string k = line.substr(0, eq);
            std::string v = line.substr(eq + 1);
            auto trim = [](std::string& s) {
                s.erase(0, s.find_first_not_of(" \t"));
                s.erase(s.find_last_not_of(" \t") + 1);
                };
            trim(k); trim(v);
            std::transform(k.begin(), k.end(), k.begin(), ::tolower);
            kv[k] = v;
        }
        return true;
    }

    std::string getStr(const std::string& key, const std::string& def = "") const {
        auto it = kv.find(key);
        return it == kv.end() ? def : it->second;
    }
    int getInt(const std::string& key, int def) const {
        auto it = kv.find(key);
        return it == kv.end() ? def : std::atoi(it->second.c_str());
    }
    float getFloat(const std::string& key, float def) const {
        auto it = kv.find(key);
        return it == kv.end() ? def : (float)std::atof(it->second.c_str());
    }
    bool getBool(const std::string& key, bool def) const {
        auto it = kv.find(key);
        if (it == kv.end()) return def;
        std::string v = it->second;
        std::transform(v.begin(), v.end(), v.begin(), ::tolower);
        return v == "1" || v == "true" || v == "yes" || v == "on";
    }
};