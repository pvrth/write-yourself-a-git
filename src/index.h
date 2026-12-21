#ifndef INDEX_H
#define INDEX_H

#include "repository.h"
#include <cstdint>
#include <string>
#include <vector>

struct IndexEntry {
    uint32_t ctime_s = 0;
    uint32_t ctime_ns = 0;
    uint32_t mtime_s = 0;
    uint32_t mtime_ns = 0;
    uint32_t dev = 0;
    uint32_t ino = 0;
    uint32_t mode_type = 0b1000; // 0b1000 regular, 0b1010 symlink, 0b1110 gitlink
    uint32_t mode_perms = 0644;  // 0644, 0755, or 0
    uint32_t uid = 0;
    uint32_t gid = 0;
    uint32_t fsize = 0;
    std::string sha; // 40-char hex SHA-1
    bool flag_assume_valid = false;
    uint8_t flag_stage = 0;
    std::string name; // relative path using '/' separators

    uint32_t mode_int() const {
        return (mode_type << 12) | mode_perms;
    }

    std::string mode_octal_str() const;
};

struct IndexFile {
    uint32_t version = 2;
    std::vector<IndexEntry> entries;
};

IndexFile index_read(const Repository& repo);
void index_write(const Repository& repo, IndexFile& index);

#endif
