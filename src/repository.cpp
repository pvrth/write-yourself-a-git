#include "repository.h"

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <pwd.h>
#include <stdexcept>
#include <unistd.h>

namespace fs = std::filesystem;

Repository::Repository(const std::string& path, bool force) {
    fs::path abs_path = fs::weakly_canonical(fs::path(path));
    workTree = abs_path.string();
    gitDirectory = (abs_path / ".wyag").string();

    if (!force && !fs::is_directory(gitDirectory)) {
        throw std::runtime_error("Not a wyag repository: " + path);
    }

    std::string conf_path = git_path("config");
    if (fs::is_regular_file(conf_path)) {
        config = parse_ini_file(conf_path);
        if (!force) {
            auto it_core = config.find("core");
            if (it_core != config.end()) {
                auto it_ver = it_core->second.find("repositoryformatversion");
                if (it_ver != it_core->second.end() && it_ver->second != "0") {
                    throw std::runtime_error("Unsupported repositoryformatversion: " + it_ver->second);
                }
            }
        }
    } else if (!force) {
        throw std::runtime_error("Configuration file missing in " + gitDirectory);
    }
}

std::string Repository::repo_path(const std::string& subpath) const {
    return (fs::path(workTree) / subpath).string();
}

std::string Repository::git_path(const std::string& subpath) const {
    return (fs::path(gitDirectory) / subpath).string();
}

std::string Repository::git_dir(const std::string& subpath, bool mkdir) const {
    fs::path p = fs::path(gitDirectory) / subpath;
    if (fs::exists(p)) {
        if (fs::is_directory(p)) {
            return p.string();
        }
        throw std::runtime_error("Not a directory: " + p.string());
    }
    if (mkdir) {
        fs::create_directories(p);
        return p.string();
    }
    return "";
}

std::string Repository::git_file(const std::string& subpath, bool mkdir) const {
    fs::path p = fs::path(gitDirectory) / subpath;
    if (mkdir && p.has_parent_path()) {
        fs::create_directories(p.parent_path());
    }
    return p.string();
}

std::string Repository::repo_rel_path(const std::string& path) const {
    fs::path abs_input = fs::absolute(fs::path(path)).lexically_normal();
    if (abs_input.filename() == ".") {
        abs_input = abs_input.parent_path();
    }
    fs::path parent_canon = abs_input.has_parent_path()
        ? fs::weakly_canonical(abs_input.parent_path())
        : fs::weakly_canonical(fs::current_path());
    fs::path target = abs_input.filename().empty()
        ? parent_canon
        : (parent_canon / abs_input.filename());
    fs::path rel = target.lexically_relative(fs::path(workTree));
    std::string s = normalize_rel_path(rel.generic_string());
    if (s == ".." || s.rfind("../", 0) == 0) {
        throw std::runtime_error("Path '" + path + "' is outside repository worktree");
    }
    return s;
}

void Repository::init() {
    bool existed = fs::exists(gitDirectory);
    if (fs::exists(workTree) && !fs::is_directory(workTree)) {
        throw std::runtime_error(workTree + " is not a directory");
    }
    if (existed && !fs::is_directory(gitDirectory)) {
        throw std::runtime_error(gitDirectory + " exists and is not a directory");
    }

    fs::create_directories(workTree);
    git_dir("branches", true);
    git_dir("objects", true);
    git_dir("refs/tags", true);
    git_dir("refs/heads", true);
    git_dir("info", true);

    if (!fs::exists(git_path("description"))) {
        write_file_bytes(git_path("description"),
                         "Unnamed repository; edit this file 'description' to name the repository.\n");
    }
    if (!fs::exists(git_path("HEAD"))) {
        write_file_bytes(git_path("HEAD"), "ref: refs/heads/master\n");
    }
    if (!fs::exists(git_path("config"))) {
        IniData default_cfg;
        default_cfg["core"]["repositoryformatversion"] = "0";
        default_cfg["core"]["filemode"] = "true";
        default_cfg["core"]["bare"] = "false";
        write_ini_file(git_path("config"), default_cfg);
        config = default_cfg;
    }

    if (existed) {
        std::cout << "Reinitialized existing WYAG repository in " << gitDirectory << std::endl;
    } else {
        std::cout << "Initialized empty WYAG repository in " << gitDirectory << std::endl;
    }
}

Repository Repository::create(const std::string& path) {
    fs::create_directories(path);
    Repository repo(path, true);
    repo.init();
    return repo;
}

Repository Repository::find(const std::string& path, bool required) {
    fs::path cur = fs::weakly_canonical(fs::path(path));
    if (fs::is_regular_file(cur) || fs::is_symlink(cur)) {
        cur = cur.parent_path();
    }

    while (true) {
        if (fs::is_directory(cur / ".wyag")) {
            return Repository(cur.string(), false);
        }
        fs::path parent = cur.parent_path();
        if (parent == cur || parent.empty()) {
            break;
        }
        cur = parent;
    }

    if (required) {
        throw std::runtime_error("fatal: not a wyag repository (or any of the parent directories): .wyag");
    }
    return Repository();
}

std::string Repository::get_user_signature() const {
    std::string name;
    std::string email;

    auto it_user = config.find("user");
    if (it_user != config.end()) {
        auto it_n = it_user->second.find("name");
        if (it_n != it_user->second.end()) name = it_n->second;
        auto it_e = it_user->second.find("email");
        if (it_e != it_user->second.end()) email = it_e->second;
    }

    if (name.empty()) {
        if (const char* env_name = std::getenv("WYAG_AUTHOR_NAME")) {
            name = env_name;
        } else if (const char* env_git = std::getenv("GIT_AUTHOR_NAME")) {
            name = env_git;
        } else if (const char* env_user = std::getenv("USER")) {
            name = env_user;
        } else if (struct passwd* pw = getpwuid(getuid())) {
            name = pw->pw_name;
        } else {
            name = "wyag";
        }
    }

    if (email.empty()) {
        if (const char* env_email = std::getenv("WYAG_AUTHOR_EMAIL")) {
            email = env_email;
        } else if (const char* env_git = std::getenv("GIT_AUTHOR_EMAIL")) {
            email = env_git;
        } else {
            email = name + "@localhost";
        }
    }

    return name + " <" + email + ">";
}

std::optional<std::string> Repository::ref_resolve(const std::string& ref) const {
    std::string path = git_path(ref);
    if (!fs::is_regular_file(path)) {
        return std::nullopt;
    }
    std::string data = trim(read_file_bytes(path));
    if (data.empty()) {
        return std::nullopt;
    }
    if (data.rfind("ref: ", 0) == 0) {
        return ref_resolve(trim(data.substr(5)));
    }
    return data;
}

std::map<std::string, std::string> Repository::ref_list(const std::string& path) const {
    std::map<std::string, std::string> out;
    fs::path base = path.empty() ? fs::path(gitDirectory) / "refs" : fs::path(path);
    if (!fs::exists(base) || !fs::is_directory(base)) {
        return out;
    }

    for (const auto& entry : fs::recursive_directory_iterator(base)) {
        if (entry.is_regular_file() || entry.is_symlink()) {
            fs::path rel = entry.path().lexically_relative(fs::path(gitDirectory));
            std::string ref_name = rel.generic_string();
            auto resolved = ref_resolve(ref_name);
            if (resolved.has_value()) {
                out[ref_name] = *resolved;
            }
        }
    }
    return out;
}

void Repository::ref_create(const std::string& ref_name, const std::string& sha) const {
    std::string full_ref = ref_name;
    if (full_ref.rfind("refs/", 0) != 0 && full_ref != "HEAD") {
        full_ref = "refs/" + full_ref;
    }
    std::string p = git_file(full_ref, true);
    write_file_bytes(p, sha + "\n");
}

bool Repository::ref_delete(const std::string& ref_name) const {
    std::string p = git_path(ref_name);
    if (fs::is_regular_file(p)) {
        return fs::remove(p);
    }
    return false;
}

std::optional<std::string> Repository::get_active_branch() const {
    std::string head_path = git_path("HEAD");
    if (!fs::is_regular_file(head_path)) {
        return std::nullopt;
    }
    std::string data = trim(read_file_bytes(head_path));
    const std::string prefix = "ref: refs/heads/";
    if (data.rfind(prefix, 0) == 0) {
        return data.substr(prefix.size());
    }
    return std::nullopt;
}

std::optional<std::string> Repository::get_head_commit() const {
    return ref_resolve("HEAD");
}
