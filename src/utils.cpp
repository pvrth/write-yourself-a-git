#include "utils.h"

#include <cctype>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <openssl/evp.h>
#include <sstream>
#include <stdexcept>
#include <zlib.h>

namespace fs = std::filesystem;

std::vector<uint8_t> sha1_raw(const std::string& data) {
    std::vector<uint8_t> hash(20);
    EVP_MD_CTX* ctx = EVP_MD_CTX_new();
    if (!ctx) {
        throw std::runtime_error("Failed to allocate EVP_MD_CTX");
    }

    unsigned int len = 0;
    if (EVP_DigestInit_ex(ctx, EVP_sha1(), nullptr) != 1 ||
        EVP_DigestUpdate(ctx, data.data(), data.size()) != 1 ||
        EVP_DigestFinal_ex(ctx, hash.data(), &len) != 1) {
        EVP_MD_CTX_free(ctx);
        throw std::runtime_error("SHA-1 computation failed");
    }
    EVP_MD_CTX_free(ctx);
    return hash;
}

std::string raw_to_hex(const uint8_t* raw, size_t len) {
    std::ostringstream oss;
    for (size_t i = 0; i < len; ++i) {
        oss << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(raw[i]);
    }
    return oss.str();
}

std::string sha1_hex(const std::string& data) {
    auto raw = sha1_raw(data);
    return raw_to_hex(raw.data(), raw.size());
}

std::vector<uint8_t> hex_to_raw(const std::string& hex) {
    if (hex.size() % 2 != 0) {
        throw std::runtime_error("Invalid hex string length");
    }
    std::vector<uint8_t> raw;
    raw.reserve(hex.size() / 2);
    for (size_t i = 0; i < hex.size(); i += 2) {
        auto hex_val = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            throw std::runtime_error("Invalid hex character");
        };
        uint8_t byte = static_cast<uint8_t>((hex_val(hex[i]) << 4) | hex_val(hex[i + 1]));
        raw.push_back(byte);
    }
    return raw;
}

bool is_hex_string(const std::string& s) {
    if (s.empty()) return false;
    for (unsigned char c : s) {
        if (!std::isxdigit(c)) return false;
    }
    return true;
}

std::string zlib_compress(const std::string& data) {
    uLongf compressed_size = compressBound(static_cast<uLong>(data.size()));
    std::string compressed(compressed_size, '\0');

    int res = compress(
        reinterpret_cast<Bytef*>(&compressed[0]),
        &compressed_size,
        reinterpret_cast<const Bytef*>(data.data()),
        static_cast<uLong>(data.size())
    );
    if (res != Z_OK) {
        throw std::runtime_error("zlib compression failed");
    }
    compressed.resize(compressed_size);
    return compressed;
}

std::string zlib_decompress(const std::string& compressed) {
    if (compressed.empty()) {
        return "";
    }

    z_stream zs{};
    if (inflateInit(&zs) != Z_OK) {
        throw std::runtime_error("inflateInit failed");
    }

    zs.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(compressed.data()));
    zs.avail_in = static_cast<uInt>(compressed.size());

    std::string output;
    char buffer[16384];
    int ret = Z_OK;

    do {
        zs.next_out = reinterpret_cast<Bytef*>(buffer);
        zs.avail_out = sizeof(buffer);
        ret = inflate(&zs, 0);
        if (ret != Z_OK && ret != Z_STREAM_END) {
            inflateEnd(&zs);
            throw std::runtime_error("zlib decompression failed");
        }
        size_t have = sizeof(buffer) - zs.avail_out;
        output.append(buffer, have);
    } while (ret != Z_STREAM_END);

    inflateEnd(&zs);
    return output;
}

std::string read_file_bytes(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        throw std::runtime_error("Cannot open file for reading: " + path);
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
}

void write_file_bytes(const std::string& path, const std::string& data) {
    fs::path p(path);
    if (p.has_parent_path()) {
        fs::create_directories(p.parent_path());
    }
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) {
        throw std::runtime_error("Cannot open file for writing: " + path);
    }
    file.write(data.data(), static_cast<std::streamsize>(data.size()));
    if (!file) {
        throw std::runtime_error("Failed writing to file: " + path);
    }
}

std::string normalize_rel_path(const std::string& path) {
    std::string s = fs::path(path).lexically_normal().generic_string();
    while (s.size() >= 2 && s.rfind("./", 0) == 0) {
        s = s.substr(2);
    }
    if (s == ".") return "";
    if (!s.empty() && s.back() == '/') {
        s.pop_back();
    }
    return s;
}

std::string trim(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
        --end;
    }
    return s.substr(start, end - start);
}

std::string get_timestamp_with_timezone() {
    std::time_t now = std::time(nullptr);
    std::tm local_tm{};
    localtime_r(&now, &local_tm);

    char tz_buf[16];
    std::strftime(tz_buf, sizeof(tz_buf), "%z", &local_tm);

    std::ostringstream oss;
    oss << now << " " << tz_buf;
    return oss.str();
}

std::string format_git_timestamp(const std::string& timestamp_tz) {
    std::istringstream iss(timestamp_tz);
    long long epoch = 0;
    std::string tz = "+0000";
    if (!(iss >> epoch)) {
        return timestamp_tz;
    }
    iss >> tz;

    // Parse offset from ±HHMM so we display the author's original timezone
    int offset_sec = 0;
    if (tz.size() == 5 && (tz[0] == '+' || tz[0] == '-')) {
        try {
            int hh = std::stoi(tz.substr(1, 2));
            int mm = std::stoi(tz.substr(3, 2));
            offset_sec = (hh * 3600 + mm * 60) * (tz[0] == '-' ? -1 : 1);
        } catch (...) {
            offset_sec = 0;
        }
    }

    std::time_t adjusted = static_cast<std::time_t>(epoch + offset_sec);
    std::tm tm_val{};
    gmtime_r(&adjusted, &tm_val);

    char buf[64];
    std::strftime(buf, sizeof(buf), "%a %b %d %H:%M:%S %Y", &tm_val);
    return std::string(buf) + " " + tz;
}

IniData parse_ini_file(const std::string& path) {
    IniData data;
    std::ifstream in(path);
    if (!in) return data;

    std::string current_section;
    std::string line;
    while (std::getline(in, line)) {
        std::string trimmed = trim(line);
        if (trimmed.empty() || trimmed[0] == '#' || trimmed[0] == ';') {
            continue;
        }
        if (trimmed.front() == '[' && trimmed.back() == ']') {
            current_section = trim(trimmed.substr(1, trimmed.size() - 2));
            data[current_section];
        } else {
            size_t eq = trimmed.find('=');
            if (eq != std::string::npos) {
                std::string key = trim(trimmed.substr(0, eq));
                std::string val = trim(trimmed.substr(eq + 1));
                data[current_section][key] = val;
            }
        }
    }
    return data;
}

void write_ini_file(const std::string& path, const IniData& data) {
    std::ostringstream oss;
    for (const auto& [section, entries] : data) {
        if (!section.empty()) {
            oss << "[" << section << "]\n";
        }
        for (const auto& [key, val] : entries) {
            oss << "\t" << key << " = " << val << "\n";
        }
    }
    write_file_bytes(path, oss.str());
}

uint16_t read_be16(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) |
                                 static_cast<uint16_t>(p[1]));
}

uint32_t read_be32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

void write_be16(std::vector<uint8_t>& buf, uint16_t val) {
    buf.push_back(static_cast<uint8_t>((val >> 8) & 0xFF));
    buf.push_back(static_cast<uint8_t>(val & 0xFF));
}

void write_be32(std::vector<uint8_t>& buf, uint32_t val) {
    buf.push_back(static_cast<uint8_t>((val >> 24) & 0xFF));
    buf.push_back(static_cast<uint8_t>((val >> 16) & 0xFF));
    buf.push_back(static_cast<uint8_t>((val >> 8) & 0xFF));
    buf.push_back(static_cast<uint8_t>(val & 0xFF));
}
