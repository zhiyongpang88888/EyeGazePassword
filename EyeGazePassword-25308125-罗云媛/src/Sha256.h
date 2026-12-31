// Sha256.h —— 纯 C++ 实现的 SHA-256（FIPS 180-4），用于密码加盐哈希存储
#pragma once
#include <string>

std::string sha256_hex(const std::string& data);   // 返回 64 个小写十六进制字符
std::string random_hex(int bytes);                  // 密码学安全的随机字节，十六进制
