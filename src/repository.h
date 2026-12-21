#ifndef REPOSITORY_H
#define REPOSITORY_H

#include "utils.h"
#include <map>
#include <optional>
#include <string>
#include <vector>

class Repository {
public:
    std::string workTree;
    std::string gitDirectory;
    IniData config;

    Repository() = default;
    explicit Repository(const std::string& path, bool force = false);

    std::string repo_path(const std::string& subpath) const;
    std::string git_path(const std::string& subpath) const;
    std::string git_dir(const std::string& subpath, bool mkdir = false) const;
    std::string git_file(const std::string& subpath, bool mkdir = false) const;
    std::string repo_rel_path(const std::string& path) const;

    void init();
    static Repository create(const std::string& path);
    static Repository find(const std::string& path = ".", bool required = true);

    std::string get_user_signature() const;

    // Ref helpers
    std::optional<std::string> ref_resolve(const std::string& ref) const;
    std::map<std::string, std::string> ref_list(const std::string& path = "") const;
    void ref_create(const std::string& ref_name, const std::string& sha) const;
    bool ref_delete(const std::string& ref_name) const;
    std::optional<std::string> get_active_branch() const;
    std::optional<std::string> get_head_commit() const;
};

#endif
