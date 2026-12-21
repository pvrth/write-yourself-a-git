#include "ignore.h"
#include "utils.h"

#include <filesystem>
#include <fnmatch.h>
#include <optional>
#include <sstream>

namespace fs = std::filesystem;

namespace {

std::optional<IgnoreRule> parse_ignore_line(const std::string& raw_line) {
    std::string line = raw_line;
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }

    // Strip unescaped trailing spaces
    while (!line.empty() && line.back() == ' ') {
        if (line.size() >= 2 && line[line.size() - 2] == '\\') {
            break;
        }
        line.pop_back();
    }

    if (line.empty() || line[0] == '#') {
        return std::nullopt;
    }

    IgnoreRule rule;
    if (line[0] == '!') {
        rule.negate = true;
        line = line.substr(1);
    } else if (line[0] == '\\' && line.size() > 1 && (line[1] == '#' || line[1] == '!')) {
        line = line.substr(1);
    }

    if (line.empty()) {
        return std::nullopt;
    }

    if (line.back() == '/') {
        rule.dir_only = true;
        line.pop_back();
    }
    if (line.empty()) {
        return std::nullopt;
    }

    if (line[0] == '/') {
        rule.anchored = true;
        line = line.substr(1);
    } else if (line.find('/') != std::string::npos) {
        rule.anchored = true;
    }

    rule.pattern = line;
    return rule;
}

std::vector<IgnoreRule> parse_ignore_file(const std::string& path) {
    std::vector<IgnoreRule> rules;
    if (!fs::is_regular_file(path)) {
        return rules;
    }
    std::string content = read_file_bytes(path);
    std::istringstream iss(content);
    std::string line;
    while (std::getline(iss, line)) {
        auto r = parse_ignore_line(line);
        if (r.has_value()) {
            rules.push_back(*r);
        }
    }
    return rules;
}

bool rule_matches(const IgnoreRule& rule, const std::string& rel_to_scope, bool is_dir) {
    if (rule.dir_only && !is_dir) {
        return false;
    }

    if (rule.anchored) {
        return fnmatch(rule.pattern.c_str(), rel_to_scope.c_str(), FNM_PATHNAME) == 0;
    }

    // Unanchored pattern matches basename
    size_t slash = rel_to_scope.rfind('/');
    std::string base = (slash == std::string::npos) ? rel_to_scope : rel_to_scope.substr(slash + 1);
    return fnmatch(rule.pattern.c_str(), base.c_str(), FNM_PATHNAME) == 0;
}

std::optional<bool> eval_rules(const std::vector<IgnoreRule>& rules, const std::string& rel_to_scope, bool is_dir) {
    std::optional<bool> result;
    for (const auto& rule : rules) {
        if (rule_matches(rule, rel_to_scope, is_dir)) {
            result = !rule.negate;
        }
    }
    return result;
}

bool check_ignore_single(const GitIgnore& rules, const std::string& rel_path, bool is_dir) {
    std::optional<bool> matched;

    // 1. Absolute rules (.wyag/info/exclude)
    auto abs_res = eval_rules(rules.absolute, rel_path, is_dir);
    if (abs_res.has_value()) {
        matched = abs_res;
    }

    // 2. Scoped rules from root down to parent directory of rel_path
    std::vector<std::string> scopes = {""};
    size_t pos = 0;
    while ((pos = rel_path.find('/', pos)) != std::string::npos) {
        scopes.push_back(rel_path.substr(0, pos));
        ++pos;
    }

    for (const auto& scope : scopes) {
        auto it = rules.scoped.find(scope);
        if (it == rules.scoped.end()) continue;

        std::string sub = scope.empty() ? rel_path : rel_path.substr(scope.size() + 1);
        auto res = eval_rules(it->second, sub, is_dir);
        if (res.has_value()) {
            matched = res;
        }
    }

    return matched.value_or(false);
}

} // namespace

GitIgnore gitignore_read(const Repository& repo) {
    GitIgnore gi;

    // Repo-local exclude file
    std::string exclude_file = repo.git_path("info/exclude");
    if (fs::is_regular_file(exclude_file)) {
        gi.absolute = parse_ignore_file(exclude_file);
    }

    // Walk worktree for .wyagignore and .gitignore files
    std::vector<std::string> ignore_filenames = {".gitignore", ".wyagignore"};
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(repo.workTree, ec);
         it != fs::recursive_directory_iterator(); ++it) {
        std::string fname = it->path().filename().string();
        if (it->is_symlink(ec)) {
            continue;
        }
        if (it->is_directory(ec) && (fname == ".wyag" || fname == ".git")) {
            it.disable_recursion_pending();
            continue;
        }
        if (it->is_regular_file(ec) && (fname == ".gitignore" || fname == ".wyagignore")) {
            fs::path dir = it->path().parent_path().lexically_relative(fs::path(repo.workTree));
            std::string scope = normalize_rel_path(dir.generic_string());
            auto parsed = parse_ignore_file(it->path().string());
            auto& target = gi.scoped[scope];
            target.insert(target.end(), parsed.begin(), parsed.end());
        }
    }

    return gi;
}

bool check_ignore(const GitIgnore& rules, const std::string& rel_path, bool is_dir) {
    std::string norm = normalize_rel_path(rel_path);
    if (norm.empty()) return false;

    // Check every ancestor directory first (if a parent directory is ignored, everything inside is ignored)
    size_t pos = 0;
    while ((pos = norm.find('/', pos)) != std::string::npos) {
        std::string parent_dir = norm.substr(0, pos);
        if (check_ignore_single(rules, parent_dir, true)) {
            return true;
        }
        ++pos;
    }

    return check_ignore_single(rules, norm, is_dir);
}
