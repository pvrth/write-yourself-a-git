#include "index.h"
#include "utils.h"

#include <algorithm>
#include <filesystem>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace fs = std::filesystem;

std::string IndexEntry::mode_octal_str() const {
    std::ostringstream oss;
    oss << std::oct << std::setw(6) << std::setfill('0') << mode_int();
    return oss.str();
}

IndexFile index_read(const Repository& repo) {
    IndexFile idx;
    std::string path = repo.git_path("index");
    if (!fs::is_regular_file(path)) {
        return idx;
    }

    std::string raw_str = read_file_bytes(path);
    if (raw_str.size() < 12) {
        throw std::runtime_error("Corrupt index file: too short");
    }

    const uint8_t* data = reinterpret_cast<const uint8_t*>(raw_str.data());
    if (raw_str.substr(0, 4) != "DIRC") {
        throw std::runtime_error("Invalid index signature");
    }

    uint32_t version = read_be32(data + 4);
    if (version != 2 && version != 3) {
        throw std::runtime_error("Unsupported index version: " + std::to_string(version));
    }
    idx.version = version;

    uint32_t count = read_be32(data + 8);
    size_t pos = 12;

    for (uint32_t i = 0; i < count; ++i) {
        if (pos + 62 > raw_str.size()) {
            throw std::runtime_error("Corrupt index file: truncated entry");
        }
        size_t entry_start = pos;

        IndexEntry e;
        e.ctime_s = read_be32(data + pos);
        e.ctime_ns = read_be32(data + pos + 4);
        e.mtime_s = read_be32(data + pos + 8);
        e.mtime_ns = read_be32(data + pos + 12);
        e.dev = read_be32(data + pos + 16);
        e.ino = read_be32(data + pos + 20);

        uint32_t mode = read_be32(data + pos + 24);
        e.mode_type = (mode >> 12) & 0xF;
        e.mode_perms = mode & 0x1FF;

        e.uid = read_be32(data + pos + 28);
        e.gid = read_be32(data + pos + 32);
        e.fsize = read_be32(data + pos + 36);
        e.sha = raw_to_hex(data + pos + 40, 20);

        uint16_t flags = read_be16(data + pos + 60);
        e.flag_assume_valid = (flags & 0x8000) != 0;
        bool flag_extended = (flags & 0x4000) != 0;
        e.flag_stage = static_cast<uint8_t>((flags >> 12) & 0x3);
        uint16_t name_len = flags & 0x0FFF;

        pos += 62;
        if (flag_extended) {
            if (pos + 2 > raw_str.size()) {
                throw std::runtime_error("Corrupt index file: truncated extended flags");
            }
            pos += 2;
        }

        if (name_len < 0x0FFF) {
            if (pos + name_len >= raw_str.size()) {
                throw std::runtime_error("Corrupt index file: truncated entry name");
            }
            e.name = raw_str.substr(pos, name_len);
            pos += name_len;
            // Entry is NUL-terminated and padded to an 8-byte boundary from entry_start
            size_t consumed = pos - entry_start;
            size_t pad = 8 - (consumed % 8);
            pos += pad;
        } else {
            size_t nul = raw_str.find('\0', pos);
            if (nul == std::string::npos) {
                throw std::runtime_error("Corrupt index file: missing NUL on long name");
            }
            e.name = raw_str.substr(pos, nul - pos);
            pos = nul + 1;
            size_t consumed = pos - entry_start;
            size_t rem = consumed % 8;
            if (rem != 0) {
                pos += (8 - rem);
            }
        }

        idx.entries.push_back(std::move(e));
    }

    return idx;
}

void index_write(const Repository& repo, IndexFile& index) {
    std::sort(index.entries.begin(), index.entries.end(), [](const IndexEntry& a, const IndexEntry& b) {
        if (a.name != b.name) return a.name < b.name;
        return a.flag_stage < b.flag_stage;
    });

    std::vector<uint8_t> buf;
    buf.reserve(12 + index.entries.size() * 80 + 20);

    // Header: "DIRC", version 2, count
    buf.push_back('D');
    buf.push_back('I');
    buf.push_back('R');
    buf.push_back('C');
    write_be32(buf, 2);
    write_be32(buf, static_cast<uint32_t>(index.entries.size()));

    for (const auto& e : index.entries) {
        size_t entry_start = buf.size();

        write_be32(buf, e.ctime_s);
        write_be32(buf, e.ctime_ns);
        write_be32(buf, e.mtime_s);
        write_be32(buf, e.mtime_ns);
        write_be32(buf, e.dev);
        write_be32(buf, e.ino);
        write_be32(buf, e.mode_int());
        write_be32(buf, e.uid);
        write_be32(buf, e.gid);
        write_be32(buf, e.fsize);

        std::vector<uint8_t> raw_sha = hex_to_raw(e.sha);
        if (raw_sha.size() != 20) {
            throw std::runtime_error("Invalid SHA-1 in index entry: " + e.name);
        }
        buf.insert(buf.end(), raw_sha.begin(), raw_sha.end());

        uint16_t name_len = static_cast<uint16_t>(std::min<size_t>(e.name.size(), 0x0FFF));
        uint16_t flags = static_cast<uint16_t>((e.flag_assume_valid ? 0x8000 : 0) |
                                               ((e.flag_stage & 0x3) << 12) |
                                               name_len);
        write_be16(buf, flags);

        buf.insert(buf.end(), e.name.begin(), e.name.end());

        // Pad with at least 1 NUL byte to 8-byte alignment relative to entry_start
        size_t consumed = buf.size() - entry_start;
        size_t pad = 8 - (consumed % 8);
        for (size_t i = 0; i < pad; ++i) {
            buf.push_back(0);
        }
    }

    std::string payload(reinterpret_cast<const char*>(buf.data()), buf.size());
    std::vector<uint8_t> checksum = sha1_raw(payload);
    buf.insert(buf.end(), checksum.begin(), checksum.end());

    std::string final_bytes(reinterpret_cast<const char*>(buf.data()), buf.size());
    write_file_bytes(repo.git_path("index"), final_bytes);
}
