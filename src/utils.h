#ifndef UTILS_H
#define UTILS_H

#include <cstdint>
#include <map>
#include <string>
#include <vector>

// Hashing & encoding helpers
std::vector<uint8_t> sha1_raw(const std::string& data);
std::string sha1_hex(const std::string& data);
std::string raw_to_hex(const uint8_t* raw, size_t len);
std::vector<uint8_t> hex_to_raw(const std::string& hex);
bool is_hex_string(const std::string& s);

// Zlib compression & decompression
std::string zlib_compress(const std::string& data);
std::string zlib_decompress(const std::string& compressed);

// File & path helpers
std::string read_file_bytes(const std::string& path);
void write_file_bytes(const std::string& path, const std::string& data);
std::string normalize_rel_path(const std::string& path);
std::string trim(const std::string& s);

// Time & timezone helpers
std::string get_timestamp_with_timezone();
std::string format_git_timestamp(const std::string& timestamp_tz);

// Simple INI configuration parser/writer
using IniSection = std::map<std::string, std::string>;
using IniData = std::map<std::string, IniSection>;

IniData parse_ini_file(const std::string& path);
void write_ini_file(const std::string& path, const IniData& data);

// Big-endian binary serialization helpers
uint16_t read_be16(const uint8_t* p);
uint32_t read_be32(const uint8_t* p);
void write_be16(std::vector<uint8_t>& buf, uint16_t val);
void write_be32(std::vector<uint8_t>& buf, uint32_t val);

#endif
