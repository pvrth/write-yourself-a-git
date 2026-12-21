#ifndef IGNORE_H
#define IGNORE_H

#include "repository.h"
#include <map>
#include <string>
#include <vector>

struct IgnoreRule {
    std::string pattern;
    bool negate = false;
    bool dir_only = false;
    bool anchored = false;
};

struct GitIgnore {
    std::vector<IgnoreRule> absolute;
    std::map<std::string, std::vector<IgnoreRule>> scoped; // dir relative to worktree ("" = root)
};

GitIgnore gitignore_read(const Repository& repo);
bool check_ignore(const GitIgnore& rules, const std::string& rel_path, bool is_dir = false);

#endif
