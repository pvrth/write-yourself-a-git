#include "commands.h"
#include "ignore.h"
#include "index.h"
#include "object.h"
#include "repository.h"
#include "utils.h"

#include <algorithm>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <map>
#include <queue>
#include <set>
#include <sstream>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace {

std::string read_worktree_entry_bytes(const std::string& abs_path, struct stat& st) {
    if (S_ISLNK(st.st_mode)) {
        std::vector<char> buf(st.st_size > 0 ? st.st_size + 1 : 4096);
        ssize_t len = readlink(abs_path.c_str(), buf.data(), buf.size());
        if (len < 0) {
            throw std::runtime_error("Failed to read symlink: " + abs_path);
        }
        return std::string(buf.data(), static_cast<size_t>(len));
    }
    return read_file_bytes(abs_path);
}

IndexEntry make_index_entry(const Repository& repo, const std::string& rel_path, bool write_obj) {
    std::string abs_path = repo.repo_path(rel_path);
    struct stat st{};
    if (lstat(abs_path.c_str(), &st) != 0) {
        throw std::runtime_error("Cannot stat file: " + rel_path);
    }

    std::string data = read_worktree_entry_bytes(abs_path, st);
    std::string sha = object_hash(data, "blob", write_obj ? &repo : nullptr, write_obj);

    IndexEntry e;
    e.ctime_s = static_cast<uint32_t>(st.st_ctim.tv_sec);
    e.ctime_ns = static_cast<uint32_t>(st.st_ctim.tv_nsec);
    e.mtime_s = static_cast<uint32_t>(st.st_mtim.tv_sec);
    e.mtime_ns = static_cast<uint32_t>(st.st_mtim.tv_nsec);
    e.dev = static_cast<uint32_t>(st.st_dev);
    e.ino = static_cast<uint32_t>(st.st_ino);

    if (S_ISLNK(st.st_mode)) {
        e.mode_type = 0b1010;
        e.mode_perms = 0;
    } else {
        e.mode_type = 0b1000;
        e.mode_perms = (st.st_mode & S_IXUSR) ? 0755 : 0644;
    }

    e.uid = static_cast<uint32_t>(st.st_uid);
    e.gid = static_cast<uint32_t>(st.st_gid);
    e.fsize = static_cast<uint32_t>(st.st_size);
    e.sha = sha;
    e.flag_assume_valid = false;
    e.flag_stage = 0;
    e.name = rel_path;
    return e;
}

std::string worktree_blob_sha(const std::string& abs_path, struct stat& st) {
    std::string data = read_worktree_entry_bytes(abs_path, st);
    return sha1_hex("blob " + std::to_string(data.size()) + '\0' + data);
}

uint32_t worktree_mode_int(const struct stat& st) {
    if (S_ISLNK(st.st_mode)) {
        return (0b1010u << 12);
    }
    uint32_t perms = (st.st_mode & S_IXUSR) ? 0755u : 0644u;
    return (0b1000u << 12) | perms;
}

bool worktree_matches_index_entry(const Repository& repo, const IndexEntry& e) {
    std::string abs_path = repo.repo_path(e.name);
    struct stat st{};
    if (lstat(abs_path.c_str(), &st) != 0) {
        return false;
    }
    if (S_ISDIR(st.st_mode)) {
        return false;
    }
    if (worktree_mode_int(st) != e.mode_int()) {
        return false;
    }
    if (static_cast<uint32_t>(st.st_size) != e.fsize) {
        return false;
    }
    // Fast stat check if timestamps match
    if (static_cast<uint32_t>(st.st_mtime) == e.mtime_s &&
        static_cast<uint32_t>(st.st_mtim.tv_nsec) == e.mtime_ns) {
        return true;
    }
    return worktree_blob_sha(abs_path, st) == e.sha;
}

void remove_empty_parent_dirs(const fs::path& start_dir, const fs::path& stop_dir) {
    fs::path cur = start_dir;
    std::error_code ec;
    while (!cur.empty() && cur != stop_dir) {
        if (fs::is_directory(cur, ec) && fs::is_empty(cur, ec)) {
            fs::remove(cur, ec);
            cur = cur.parent_path();
        } else {
            break;
        }
    }
}

void write_tree_entry_to_disk(const Repository& repo, const std::string& target_root,
                              const std::string& rel_path, const std::string& mode, const std::string& sha) {
    auto obj = object_read(repo, sha);
    auto* blob = dynamic_cast<GitBlob*>(obj.get());
    if (!blob) {
        throw std::runtime_error("Expected blob for " + rel_path);
    }

    fs::path dest = fs::path(target_root) / rel_path;
    if (dest.has_parent_path()) {
        fs::create_directories(dest.parent_path());
    }
    if (fs::exists(dest) || fs::is_symlink(dest)) {
        fs::remove(dest);
    }

    if (mode == "120000") {
        fs::create_symlink(blob->data, dest);
    } else {
        write_file_bytes(dest.string(), blob->data);
        if (mode == "100755") {
            chmod(dest.c_str(), 0755);
        } else {
            chmod(dest.c_str(), 0644);
        }
    }
}

void checkout_tree_into_dir(const Repository& repo, const std::string& tree_sha, const std::string& dest_dir) {
    auto obj = object_read(repo, tree_sha);
    auto* tree = dynamic_cast<GitTree*>(obj.get());
    if (!tree) {
        throw std::runtime_error("Expected tree object: " + tree_sha);
    }

    fs::create_directories(dest_dir);
    for (const auto& leaf : tree->items) {
        fs::path child = fs::path(dest_dir) / leaf.path;
        if (leaf.mode == "040000" || leaf.mode == "40000") {
            checkout_tree_into_dir(repo, leaf.sha, child.string());
        } else {
            auto blob_obj = object_read(repo, leaf.sha);
            auto* blob = dynamic_cast<GitBlob*>(blob_obj.get());
            if (!blob) {
                throw std::runtime_error("Expected blob object: " + leaf.sha);
            }
            if (leaf.mode == "120000") {
                fs::create_symlink(blob->data, child);
            } else {
                write_file_bytes(child.string(), blob->data);
                chmod(child.c_str(), leaf.mode == "100755" ? 0755 : 0644);
            }
        }
    }
}

std::vector<std::string> list_worktree_files(const Repository& repo) {
    std::vector<std::string> files;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(
             repo.workTree, fs::directory_options::skip_permission_denied, ec);
         it != fs::recursive_directory_iterator(); ++it) {
        std::string fname = it->path().filename().string();
        if (it->is_symlink(ec)) {
            std::string rel = normalize_rel_path(
                it->path().lexically_relative(fs::path(repo.workTree)).generic_string());
            if (!rel.empty()) {
                files.push_back(rel);
            }
            continue;
        }
        if (it->is_directory(ec)) {
            if (fname == ".wyag" || fname == ".git") {
                it.disable_recursion_pending();
            }
            continue;
        }
        if (it->is_regular_file(ec)) {
            std::string rel = normalize_rel_path(
                it->path().lexically_relative(fs::path(repo.workTree)).generic_string());
            if (!rel.empty()) {
                files.push_back(rel);
            }
        }
    }
    std::sort(files.begin(), files.end());
    return files;
}

void print_ls_tree(const Repository& repo, const std::string& sha, bool recursive, const std::string& prefix) {
    auto obj = object_read(repo, sha);
    auto* tree = dynamic_cast<GitTree*>(obj.get());
    if (!tree) {
        throw std::runtime_error("Object is not a tree: " + sha);
    }

    for (const auto& leaf : tree->items) {
        std::string rel = prefix.empty() ? leaf.path : (prefix + "/" + leaf.path);
        std::string type;
        if (leaf.mode == "040000" || leaf.mode == "40000") {
            type = "tree";
        } else if (leaf.mode == "160000") {
            type = "commit";
        } else {
            type = "blob";
        }

        if (recursive && type == "tree") {
            print_ls_tree(repo, leaf.sha, true, rel);
        } else {
            std::cout << leaf.mode << " " << type << " " << leaf.sha << "\t" << rel << "\n";
        }
    }
}

void upsert_index_entry(IndexFile& idx, const IndexEntry& entry) {
    for (auto& existing : idx.entries) {
        if (existing.name == entry.name && existing.flag_stage == entry.flag_stage) {
            existing = entry;
            return;
        }
    }
    idx.entries.push_back(entry);
}

bool remove_index_entry(IndexFile& idx, const std::string& rel_path) {
    auto old_size = idx.entries.size();
    idx.entries.erase(
        std::remove_if(idx.entries.begin(), idx.entries.end(),
                       [&](const IndexEntry& e) { return e.name == rel_path; }),
        idx.entries.end());
    return idx.entries.size() != old_size;
}

std::string make_config_user_line(const Repository& repo) {
    return repo.get_user_signature() + " " + get_timestamp_with_timezone();
}

} // namespace

int cmd_init(const std::vector<std::string>& args) {
    std::string path = ".";
    if (args.size() > 1) {
        std::cerr << "Usage: wyag init [path]\n";
        return 1;
    }
    if (args.size() == 1) {
        path = args[0];
    }
    Repository::create(path);
    return 0;
}

int cmd_hash_object(const std::vector<std::string>& args) {
    bool write_obj = false;
    std::string type = "blob";
    std::string file_path;

    for (size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "-w") {
            write_obj = true;
        } else if (args[i] == "-t") {
            if (i + 1 >= args.size()) {
                std::cerr << "Missing type after -t\n";
                return 1;
            }
            type = args[++i];
        } else if (file_path.empty()) {
            file_path = args[i];
        } else {
            std::cerr << "Usage: wyag hash-object [-w] [-t <type>] <file>\n";
            return 1;
        }
    }

    if (file_path.empty()) {
        std::cerr << "Usage: wyag hash-object [-w] [-t <type>] <file>\n";
        return 1;
    }

    std::string data = read_file_bytes(file_path);
    if (write_obj) {
        Repository repo = Repository::find(".");
        std::cout << object_hash(data, type, &repo, true) << "\n";
    } else {
        std::cout << object_hash(data, type, nullptr, false) << "\n";
    }
    return 0;
}

int cmd_cat_file(const std::vector<std::string>& args) {
    if (args.size() != 2) {
        std::cerr << "Usage: wyag cat-file (-p | -t | -s | <type>) <object>\n";
        return 1;
    }

    std::string mode = args[0];
    std::string target = args[1];
    Repository repo = Repository::find(".");

    if (mode == "-t") {
        std::string sha = object_find(repo, target);
        auto obj = object_read(repo, sha);
        std::cout << obj->fmt() << "\n";
        return 0;
    }
    if (mode == "-s") {
        std::string sha = object_find(repo, target);
        auto obj = object_read(repo, sha);
        std::cout << obj->serialize().size() << "\n";
        return 0;
    }
    if (mode == "-p") {
        std::string sha = object_find(repo, target);
        auto obj = object_read(repo, sha);
        if (obj->fmt() == "tree") {
            print_ls_tree(repo, sha, false, "");
        } else {
            std::string out = obj->serialize();
            std::cout.write(out.data(), static_cast<std::streamsize>(out.size()));
        }
        return 0;
    }

    // Explicit type mode: e.g. wyag cat-file blob <object>
    if (mode == "blob" || mode == "tree" || mode == "commit" || mode == "tag") {
        std::string sha = object_find(repo, target, mode, true);
        auto obj = object_read(repo, sha);
        std::string out = obj->serialize();
        std::cout.write(out.data(), static_cast<std::streamsize>(out.size()));
        return 0;
    }

    std::cerr << "Invalid option for cat-file: " << mode << "\n";
    return 1;
}

int cmd_ls_tree(const std::vector<std::string>& args) {
    bool recursive = false;
    std::string target;

    for (const auto& a : args) {
        if (a == "-r") {
            recursive = true;
        } else if (target.empty()) {
            target = a;
        } else {
            std::cerr << "Usage: wyag ls-tree [-r] <tree-ish>\n";
            return 1;
        }
    }

    if (target.empty()) {
        std::cerr << "Usage: wyag ls-tree [-r] <tree-ish>\n";
        return 1;
    }

    Repository repo = Repository::find(".");
    std::string tree_sha = object_find(repo, target, "tree", true);
    print_ls_tree(repo, tree_sha, recursive, "");
    return 0;
}

int cmd_log(const std::vector<std::string>& args) {
    bool graphviz = false;
    int max_count = -1;
    std::string start = "HEAD";

    for (size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--graphviz") {
            graphviz = true;
        } else if (args[i] == "-n") {
            if (i + 1 >= args.size()) {
                std::cerr << "Missing count after -n\n";
                return 1;
            }
            max_count = std::stoi(args[++i]);
        } else {
            start = args[i];
        }
    }

    Repository repo = Repository::find(".");
    std::string start_sha = object_find(repo, start, "commit", true);

    if (graphviz) {
        std::cout << "digraph wyaglog{\n  node[shape=rect]\n";
        std::set<std::string> seen;
        std::queue<std::string> q;
        q.push(start_sha);

        while (!q.empty()) {
            std::string sha = q.front();
            q.pop();
            if (!seen.insert(sha).second) continue;

            auto obj = object_read(repo, sha);
            auto* commit = dynamic_cast<GitCommit*>(obj.get());
            if (!commit) continue;

            std::string msg = commit->kvlm.message;
            size_t nl = msg.find('\n');
            if (nl != std::string::npos) msg = msg.substr(0, nl);
            std::string escaped;
            for (char c : msg) {
                if (c == '\\' || c == '"') escaped.push_back('\\');
                escaped.push_back(c);
            }
            std::cout << "  c_" << sha << " [label=\"" << sha.substr(0, 7) << ": " << escaped << "\"]\n";

            for (const auto& parent : commit->kvlm.get_all("parent")) {
                std::cout << "  c_" << sha << " -> c_" << parent << ";\n";
                q.push(parent);
            }
        }
        std::cout << "}\n";
        return 0;
    }

    std::set<std::string> seen;
    std::vector<std::string> stack = {start_sha};
    int printed = 0;

    while (!stack.empty()) {
        if (max_count >= 0 && printed >= max_count) break;
        std::string sha = stack.back();
        stack.pop_back();
        if (!seen.insert(sha).second) continue;

        auto obj = object_read(repo, sha);
        auto* commit = dynamic_cast<GitCommit*>(obj.get());
        if (!commit) continue;

        if (printed > 0) std::cout << "\n";
        std::cout << "commit " << sha << "\n";

        std::string author = commit->kvlm.get_first("author");
        if (!author.empty()) {
            // Split "Name <email> timestamp tz"
            size_t gt = author.rfind('>');
            if (gt != std::string::npos) {
                std::string who = author.substr(0, gt + 1);
                std::string ts = trim(author.substr(gt + 1));
                std::cout << "Author: " << who << "\n";
                if (!ts.empty()) {
                    std::cout << "Date:   " << format_git_timestamp(ts) << "\n";
                }
            } else {
                std::cout << "Author: " << author << "\n";
            }
        }

        std::cout << "\n";
        std::istringstream iss(commit->kvlm.message);
        std::string line;
        while (std::getline(iss, line)) {
            std::cout << "    " << line << "\n";
        }
        ++printed;

        auto parents = commit->kvlm.get_all("parent");
        for (auto it = parents.rbegin(); it != parents.rend(); ++it) {
            stack.push_back(*it);
        }
    }

    return 0;
}

int cmd_show_ref(const std::vector<std::string>& args) {
    if (!args.empty()) {
        std::cerr << "Usage: wyag show-ref\n";
        return 1;
    }
    Repository repo = Repository::find(".");
    auto refs = repo.ref_list();
    for (const auto& [name, sha] : refs) {
        std::cout << sha << " " << name << "\n";
    }
    return 0;
}

int cmd_tag(const std::vector<std::string>& args) {
    bool annotated = false;
    bool delete_mode = false;
    std::string message;
    std::vector<std::string> pos;

    for (size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "-a") {
            annotated = true;
        } else if (args[i] == "-d") {
            delete_mode = true;
        } else if (args[i] == "-m") {
            if (i + 1 >= args.size()) {
                std::cerr << "Missing message after -m\n";
                return 1;
            }
            message = args[++i];
            annotated = true;
        } else {
            pos.push_back(args[i]);
        }
    }

    Repository repo = Repository::find(".");

    if (delete_mode) {
        if (pos.size() != 1) {
            std::cerr << "Usage: wyag tag -d <tagname>\n";
            return 1;
        }
        std::string ref = "refs/tags/" + pos[0];
        if (!repo.ref_delete(ref)) {
            std::cerr << "error: tag '" << pos[0] << "' not found.\n";
            return 1;
        }
        std::cout << "Deleted tag '" << pos[0] << "'\n";
        return 0;
    }

    if (pos.empty()) {
        auto refs = repo.ref_list(repo.git_path("refs/tags"));
        for (const auto& [name, _] : refs) {
            const std::string prefix = "refs/tags/";
            if (name.rfind(prefix, 0) == 0) {
                std::cout << name.substr(prefix.size()) << "\n";
            } else {
                std::cout << name << "\n";
            }
        }
        return 0;
    }

    if (pos.size() > 2) {
        std::cerr << "Usage: wyag tag [-a] [-m <msg>] [<name> [<object>]]\n";
        return 1;
    }

    std::string tag_name = pos[0];
    std::string target = (pos.size() == 2) ? pos[1] : "HEAD";
    std::string target_sha = object_find(repo, target);

    if (annotated) {
        auto target_obj = object_read(repo, target_sha);
        GitTag tag;
        tag.kvlm.set("object", target_sha);
        tag.kvlm.set("type", target_obj->fmt());
        tag.kvlm.set("tag", tag_name);
        tag.kvlm.set("tagger", make_config_user_line(repo));
        if (message.empty()) {
            message = "Tag " + tag_name;
        }
        if (message.back() != '\n') message.push_back('\n');
        tag.kvlm.message = message;

        std::string tag_sha = object_write(tag, &repo, true);
        repo.ref_create("tags/" + tag_name, tag_sha);
    } else {
        repo.ref_create("tags/" + tag_name, target_sha);
    }

    return 0;
}

int cmd_rev_parse(const std::vector<std::string>& args) {
    std::string type;
    std::string name;

    for (size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--wyag-type" || args[i] == "-t") {
            if (i + 1 >= args.size()) {
                std::cerr << "Missing type after " << args[i] << "\n";
                return 1;
            }
            type = args[++i];
        } else if (name.empty()) {
            name = args[i];
        } else {
            std::cerr << "Usage: wyag rev-parse [--wyag-type <type>] <name>\n";
            return 1;
        }
    }

    if (name.empty()) {
        std::cerr << "Usage: wyag rev-parse [--wyag-type <type>] <name>\n";
        return 1;
    }

    Repository repo = Repository::find(".");
    std::cout << object_find(repo, name, type, true) << "\n";
    return 0;
}

int cmd_branch(const std::vector<std::string>& args) {
    Repository repo = Repository::find(".");

    if (args.empty()) {
        auto active = repo.get_active_branch();
        auto refs = repo.ref_list(repo.git_path("refs/heads"));
        for (const auto& [name, _] : refs) {
            const std::string prefix = "refs/heads/";
            std::string bname = (name.rfind(prefix, 0) == 0) ? name.substr(prefix.size()) : name;
            if (active.has_value() && *active == bname) {
                std::cout << "* " << bname << "\n";
            } else {
                std::cout << "  " << bname << "\n";
            }
        }
        return 0;
    }

    if (args.size() == 2 && (args[0] == "-d" || args[0] == "-D")) {
        std::string bname = args[1];
        auto active = repo.get_active_branch();
        if (active.has_value() && *active == bname) {
            std::cerr << "error: Cannot delete branch '" << bname << "' checked out at '" << repo.workTree << "'\n";
            return 1;
        }
        if (!repo.ref_delete("refs/heads/" + bname)) {
            std::cerr << "error: branch '" << bname << "' not found.\n";
            return 1;
        }
        std::cout << "Deleted branch " << bname << "\n";
        return 0;
    }

    if (args.size() == 1 || args.size() == 2) {
        std::string bname = args[0];
        std::string target = (args.size() == 2) ? args[1] : "HEAD";
        if (fs::exists(repo.git_path("refs/heads/" + bname))) {
            std::cerr << "fatal: a branch named '" << bname << "' already exists\n";
            return 1;
        }
        std::string sha = object_find(repo, target, "commit", true);
        repo.ref_create("heads/" + bname, sha);
        return 0;
    }

    std::cerr << "Usage: wyag branch [<name> [<start-point>] | -d <name>]\n";
    return 1;
}

int cmd_checkout(const std::vector<std::string>& args) {
    bool force = false;
    bool create_branch = false;
    std::string new_branch;
    std::vector<std::string> before_dashdash;
    std::vector<std::string> after_dashdash;
    bool seen_dashdash = false;

    for (size_t i = 0; i < args.size(); ++i) {
        if (!seen_dashdash && args[i] == "--") {
            seen_dashdash = true;
            continue;
        }
        if (seen_dashdash) {
            after_dashdash.push_back(args[i]);
            continue;
        }
        if (args[i] == "-f" || args[i] == "--force") {
            force = true;
        } else if (args[i] == "-b") {
            if (i + 1 >= args.size()) {
                std::cerr << "Missing branch name after -b\n";
                return 1;
            }
            create_branch = true;
            new_branch = args[++i];
        } else {
            before_dashdash.push_back(args[i]);
        }
    }

    Repository repo = Repository::find(".");

    // Mode 1: Restore specific files (`wyag checkout [--] <file>...` or `wyag checkout <commit> -- <file>...`)
    if (seen_dashdash) {
        if (after_dashdash.empty()) {
            std::cerr << "Usage: wyag checkout [<commit>] -- <file>...\n";
            return 1;
        }
        IndexFile idx = index_read(repo);
        std::map<std::string, TreeEntryInfo> src_tree;
        bool from_commit = !before_dashdash.empty();
        if (from_commit) {
            if (before_dashdash.size() != 1) {
                std::cerr << "Usage: wyag checkout [<commit>] -- <file>...\n";
                return 1;
            }
            src_tree = tree_to_dict(repo, before_dashdash[0]);
        }

        for (const auto& p : after_dashdash) {
            std::string rel = repo.repo_rel_path(p);
            if (from_commit) {
                bool found = false;
                for (const auto& [tpath, info] : src_tree) {
                    if (tpath == rel || (!rel.empty() && tpath.rfind(rel + "/", 0) == 0)) {
                        write_tree_entry_to_disk(repo, repo.workTree, tpath, info.mode, info.sha);
                        upsert_index_entry(idx, make_index_entry(repo, tpath, false));
                        found = true;
                    }
                }
                if (!found) {
                    throw std::runtime_error("pathspec '" + p + "' did not match any file(s) in " + before_dashdash[0]);
                }
            } else {
                bool found = false;
                for (const auto& e : idx.entries) {
                    if (e.name == rel || (!rel.empty() && e.name.rfind(rel + "/", 0) == 0)) {
                        write_tree_entry_to_disk(repo, repo.workTree, e.name, e.mode_octal_str(), e.sha);
                        found = true;
                    }
                }
                if (!found) {
                    throw std::runtime_error("pathspec '" + p + "' did not match any file(s) known to wyag");
                }
            }
        }
        if (from_commit) {
            index_write(repo, idx);
        }
        return 0;
    }

    // Mode 2: wyag checkout <commit> <empty-dir> (wyag.thb.lt style)
    if (!create_branch && before_dashdash.size() == 2) {
        std::string commit_ref = before_dashdash[0];
        std::string dest_path = before_dashdash[1];

        std::string tree_sha = object_find(repo, commit_ref, "tree", true);
        if (fs::exists(dest_path)) {
            if (!fs::is_directory(dest_path)) {
                throw std::runtime_error("Not a directory: " + dest_path);
            }
            if (!fs::is_empty(dest_path)) {
                throw std::runtime_error("Not empty: " + dest_path);
            }
        }
        checkout_tree_into_dir(repo, tree_sha, dest_path);
        return 0;
    }

    // Mode 3: Switch branch or checkout commit in-place
    if ((create_branch && before_dashdash.size() > 1) || (!create_branch && before_dashdash.size() != 1)) {
        std::cerr << "Usage: wyag checkout [-f] [-b <new-branch>] <branch-or-commit>\n"
                  << "       wyag checkout <commit> <empty-dir>\n"
                  << "       wyag checkout [<commit>] -- <file>...\n";
        return 1;
    }

    std::string target = before_dashdash.empty() ? "HEAD" : before_dashdash[0];
    std::string target_commit_sha = object_find(repo, target, "commit", true);
    std::string target_tree_sha = object_find(repo, target_commit_sha, "tree", true);
    auto target_files = tree_to_dict(repo, target_tree_sha);

    if (create_branch) {
        if (fs::exists(repo.git_path("refs/heads/" + new_branch))) {
            throw std::runtime_error("fatal: a branch named '" + new_branch + "' already exists");
        }
    }

    IndexFile cur_idx = index_read(repo);
    std::map<std::string, IndexEntry> idx_map;
    for (const auto& e : cur_idx.entries) {
        idx_map[e.name] = e;
    }

    // Safety check unless --force: avoid clobbering uncommitted local modifications or untracked files
    if (!force) {
        for (const auto& [path, entry] : idx_map) {
            auto it_target = target_files.find(path);
            bool will_change = (it_target == target_files.end()) ||
                               (it_target->second.sha != entry.sha) ||
                               (it_target->second.mode != entry.mode_octal_str());
            if (will_change && fs::exists(repo.repo_path(path))) {
                if (!worktree_matches_index_entry(repo, entry)) {
                    throw std::runtime_error(
                        "error: Your local changes to '" + path + "' would be overwritten by checkout.\n"
                        "Please commit your changes or use -f before switching branches.");
                }
            }
        }
        for (const auto& [path, info] : target_files) {
            if (idx_map.find(path) == idx_map.end()) {
                std::string abs = repo.repo_path(path);
                if (fs::exists(abs) || fs::is_symlink(abs)) {
                    throw std::runtime_error(
                        "error: Untracked working tree file '" + path + "' would be overwritten by checkout.");
                }
            }
        }
    }

    // Remove tracked files that do not exist in target tree
    for (const auto& [path, _] : idx_map) {
        if (target_files.find(path) == target_files.end()) {
            fs::path p(repo.repo_path(path));
            if (fs::exists(p) || fs::is_symlink(p)) {
                fs::remove(p);
                remove_empty_parent_dirs(p.parent_path(), fs::path(repo.workTree));
            }
        }
    }

    // Write target tree files and rebuild index
    IndexFile new_idx;
    for (const auto& [path, info] : target_files) {
        write_tree_entry_to_disk(repo, repo.workTree, path, info.mode, info.sha);
        IndexEntry e = make_index_entry(repo, path, false);
        e.sha = info.sha;
        new_idx.entries.push_back(std::move(e));
    }
    index_write(repo, new_idx);

    if (create_branch) {
        repo.ref_create("heads/" + new_branch, target_commit_sha);
        write_file_bytes(repo.git_path("HEAD"), "ref: refs/heads/" + new_branch + "\n");
        std::cout << "Switched to a new branch '" << new_branch << "'\n";
    } else if (fs::is_regular_file(repo.git_path("refs/heads/" + target))) {
        write_file_bytes(repo.git_path("HEAD"), "ref: refs/heads/" + target + "\n");
        std::cout << "Switched to branch '" << target << "'\n";
    } else {
        write_file_bytes(repo.git_path("HEAD"), target_commit_sha + "\n");
        std::cout << "HEAD is now at " << target_commit_sha.substr(0, 7) << "\n";
    }

    return 0;
}

int cmd_ls_files(const std::vector<std::string>& args) {
    bool verbose = false;
    for (const auto& a : args) {
        if (a == "--verbose" || a == "-s") {
            verbose = true;
        } else {
            std::cerr << "Usage: wyag ls-files [--verbose]\n";
            return 1;
        }
    }

    Repository repo = Repository::find(".");
    IndexFile idx = index_read(repo);

    for (const auto& e : idx.entries) {
        if (!verbose) {
            std::cout << e.name << "\n";
        } else {
            std::string type = (e.mode_type == 0b1010) ? "symlink" : (e.mode_type == 0b1110 ? "gitlink" : "regular");
            std::cout << e.mode_octal_str() << " " << type << " " << e.sha
                      << " " << static_cast<int>(e.flag_stage) << "\t" << e.name
                      << " (size=" << e.fsize << ")\n";
        }
    }
    return 0;
}

int cmd_check_ignore(const std::vector<std::string>& args) {
    if (args.empty()) {
        std::cerr << "Usage: wyag check-ignore <path>...\n";
        return 1;
    }

    Repository repo = Repository::find(".");
    GitIgnore rules = gitignore_read(repo);
    int exit_code = 1;

    for (const auto& a : args) {
        std::string rel = repo.repo_rel_path(a);
        bool is_dir = fs::is_directory(repo.repo_path(rel));
        if (check_ignore(rules, rel, is_dir)) {
            std::cout << a << "\n";
            exit_code = 0;
        }
    }
    return exit_code;
}

int cmd_status(const std::vector<std::string>& args) {
    if (!args.empty()) {
        std::cerr << "Usage: wyag status\n";
        return 1;
    }

    Repository repo = Repository::find(".");
    IndexFile idx = index_read(repo);
    GitIgnore ignore = gitignore_read(repo);

    auto active_branch = repo.get_active_branch();
    auto head_commit = repo.get_head_commit();

    if (active_branch.has_value()) {
        std::cout << "On branch " << *active_branch << "\n";
    } else if (head_commit.has_value()) {
        std::cout << "HEAD detached at " << head_commit->substr(0, 7) << "\n";
    }

    if (!head_commit.has_value()) {
        std::cout << "\nNo commits yet\n";
    }

    // 1. Compare HEAD vs Index (Changes to be committed)
    std::map<std::string, TreeEntryInfo> head_tree;
    if (head_commit.has_value()) {
        head_tree = tree_to_dict(repo, *head_commit);
    }

    std::map<std::string, IndexEntry> idx_map;
    for (const auto& e : idx.entries) {
        idx_map[e.name] = e;
    }

    std::vector<std::pair<std::string, std::string>> staged;
    for (const auto& [path, e] : idx_map) {
        auto it = head_tree.find(path);
        if (it == head_tree.end()) {
            staged.push_back({"new file", path});
        } else if (it->second.sha != e.sha || it->second.mode != e.mode_octal_str()) {
            staged.push_back({"modified", path});
        }
    }
    for (const auto& [path, _] : head_tree) {
        if (idx_map.find(path) == idx_map.end()) {
            staged.push_back({"deleted", path});
        }
    }

    // 2. Compare Index vs Worktree (Changes not staged for commit)
    std::vector<std::pair<std::string, std::string>> unstaged;
    for (const auto& [path, e] : idx_map) {
        std::string abs_path = repo.repo_path(path);
        struct stat st{};
        if (lstat(abs_path.c_str(), &st) != 0) {
            unstaged.push_back({"deleted", path});
        } else if (!worktree_matches_index_entry(repo, e)) {
            unstaged.push_back({"modified", path});
        }
    }

    // 3. Untracked files
    std::vector<std::string> untracked;
    for (const auto& rel : list_worktree_files(repo)) {
        if (idx_map.find(rel) == idx_map.end() && !check_ignore(ignore, rel, false)) {
            untracked.push_back(rel);
        }
    }

    if (!staged.empty()) {
        std::cout << "\nChanges to be committed:\n";
        for (const auto& [kind, path] : staged) {
            std::cout << "\t" << std::left << std::setw(12) << (kind + ":") << path << "\n";
        }
    }

    if (!unstaged.empty()) {
        std::cout << "\nChanges not staged for commit:\n";
        for (const auto& [kind, path] : unstaged) {
            std::cout << "\t" << std::left << std::setw(12) << (kind + ":") << path << "\n";
        }
    }

    if (!untracked.empty()) {
        std::cout << "\nUntracked files:\n";
        for (const auto& path : untracked) {
            std::cout << "\t" << path << "\n";
        }
    }

    if (staged.empty() && unstaged.empty() && untracked.empty()) {
        std::cout << "nothing to commit, working tree clean\n";
    }

    return 0;
}

int cmd_add(const std::vector<std::string>& args) {
    bool all_flag = false;
    bool force = false;
    std::vector<std::string> targets;

    for (const auto& a : args) {
        if (a == "-A" || a == "--all") {
            all_flag = true;
        } else if (a == "-f" || a == "--force") {
            force = true;
        } else {
            targets.push_back(a);
        }
    }

    if (all_flag && targets.empty()) {
        targets.push_back(".");
    }

    if (targets.empty()) {
        std::cerr << "Nothing specified, nothing added.\nUsage: wyag add [-A] [-f] <path>...\n";
        return 1;
    }

    Repository repo = Repository::find(".");
    IndexFile idx = index_read(repo);
    GitIgnore ignore = gitignore_read(repo);

    std::map<std::string, IndexEntry> idx_map;
    for (const auto& e : idx.entries) {
        idx_map[e.name] = e;
    }

    for (const auto& t : targets) {
        std::string rel = repo.repo_rel_path(t);
        std::string abs = rel.empty() ? repo.workTree : repo.repo_path(rel);

        struct stat st{};
        if (lstat(abs.c_str(), &st) != 0) {
            // If path doesn't exist on disk, check if it's tracked in index (stage deletion)
            bool removed = false;
            for (auto it = idx_map.begin(); it != idx_map.end();) {
                if (it->first == rel || (!rel.empty() && it->first.rfind(rel + "/", 0) == 0)) {
                    it = idx_map.erase(it);
                    removed = true;
                } else {
                    ++it;
                }
            }
            if (!removed) {
                throw std::runtime_error("fatal: pathspec '" + t + "' did not match any files");
            }
            continue;
        }

        if (S_ISDIR(st.st_mode)) {
            // Stage deletions for any previously tracked files under this directory that vanished
            std::vector<std::string> to_remove;
            for (const auto& [path, _] : idx_map) {
                if (rel.empty() || path == rel || path.rfind(rel + "/", 0) == 0) {
                    if (!fs::exists(repo.repo_path(path)) && !fs::is_symlink(repo.repo_path(path))) {
                        to_remove.push_back(path);
                    }
                }
            }
            for (const auto& r : to_remove) {
                idx_map.erase(r);
            }

            std::error_code ec;
            for (auto it = fs::recursive_directory_iterator(abs, ec);
                 it != fs::recursive_directory_iterator(); ++it) {
                std::string fname = it->path().filename().string();
                if (it->is_symlink(ec) || it->is_regular_file(ec)) {
                    std::string frel = normalize_rel_path(
                        it->path().lexically_relative(fs::path(repo.workTree)).generic_string());
                    bool already_tracked = idx_map.find(frel) != idx_map.end();
                    if (!force && !already_tracked && check_ignore(ignore, frel, false)) {
                        continue;
                    }
                    idx_map[frel] = make_index_entry(repo, frel, true);
                    continue;
                }
                if (it->is_directory(ec)) {
                    if (fname == ".wyag" || fname == ".git") {
                        it.disable_recursion_pending();
                    }
                    continue;
                }
            }
        } else {
            bool already_tracked = idx_map.find(rel) != idx_map.end();
            if (!force && !already_tracked && check_ignore(ignore, rel, false)) {
                std::cerr << "The following path is ignored by one of your ignore files:\n" << rel << "\n"
                          << "Use -f if you really want to add it.\n";
                return 1;
            }
            idx_map[rel] = make_index_entry(repo, rel, true);
        }
    }

    idx.entries.clear();
    for (auto& [_, e] : idx_map) {
        idx.entries.push_back(std::move(e));
    }
    index_write(repo, idx);
    return 0;
}

int cmd_rm(const std::vector<std::string>& args) {
    bool cached = false;
    bool force = false;
    bool recursive = false;
    std::vector<std::string> targets;

    for (const auto& a : args) {
        if (a == "--cached") {
            cached = true;
        } else if (a == "-f" || a == "--force") {
            force = true;
        } else if (a == "-r") {
            recursive = true;
        } else {
            targets.push_back(a);
        }
    }

    if (targets.empty()) {
        std::cerr << "Usage: wyag rm [--cached] [-f] [-r] <path>...\n";
        return 1;
    }

    Repository repo = Repository::find(".");
    IndexFile idx = index_read(repo);

    std::vector<std::string> matched;
    for (const auto& t : targets) {
        std::string rel = repo.repo_rel_path(t);
        bool any = false;
        for (const auto& e : idx.entries) {
            if (e.name == rel) {
                matched.push_back(e.name);
                any = true;
            } else if (!rel.empty() && e.name.rfind(rel + "/", 0) == 0) {
                if (!recursive) {
                    throw std::runtime_error("fatal: not removing '" + t + "' recursively without -r");
                }
                matched.push_back(e.name);
                any = true;
            } else if (rel.empty() && recursive) {
                matched.push_back(e.name);
                any = true;
            }
        }
        if (!any) {
            throw std::runtime_error("fatal: pathspec '" + t + "' did not match any files");
        }
    }

    if (!cached && !force) {
        for (const auto& rel : matched) {
            for (const auto& e : idx.entries) {
                if (e.name == rel) {
                    std::string abs = repo.repo_path(rel);
                    if ((fs::exists(abs) || fs::is_symlink(abs)) && !worktree_matches_index_entry(repo, e)) {
                        throw std::runtime_error(
                            "error: '" + rel + "' has local modifications\n"
                            "(use --cached to keep the file, or -f to force removal)");
                    }
                    break;
                }
            }
        }
    }

    for (const auto& rel : matched) {
        remove_index_entry(idx, rel);
        if (!cached) {
            fs::path abs(repo.repo_path(rel));
            if (fs::exists(abs) || fs::is_symlink(abs)) {
                fs::remove(abs);
                remove_empty_parent_dirs(abs.parent_path(), fs::path(repo.workTree));
            }
        }
        std::cout << "rm '" << rel << "'\n";
    }

    index_write(repo, idx);
    return 0;
}

int cmd_commit(const std::vector<std::string>& args) {
    std::string message;
    bool has_message = false;
    bool stage_modified = false;
    bool allow_empty = false;

    for (size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "-m") {
            if (i + 1 >= args.size()) {
                std::cerr << "Missing message after -m\n";
                return 1;
            }
            message = args[++i];
            has_message = true;
        } else if (args[i] == "-a" || args[i] == "--all") {
            stage_modified = true;
        } else if (args[i] == "--allow-empty") {
            allow_empty = true;
        } else if (args[i] == "-am") {
            if (i + 1 >= args.size()) {
                std::cerr << "Missing message after -am\n";
                return 1;
            }
            stage_modified = true;
            message = args[++i];
            has_message = true;
        } else {
            std::cerr << "Usage: wyag commit [-a] [--allow-empty] -m <message>\n";
            return 1;
        }
    }

    if (!has_message || trim(message).empty()) {
        std::cerr << "Aborting commit due to empty commit message.\n";
        return 1;
    }

    Repository repo = Repository::find(".");
    IndexFile idx = index_read(repo);

    if (stage_modified) {
        std::vector<IndexEntry> updated;
        for (const auto& e : idx.entries) {
            std::string abs = repo.repo_path(e.name);
            if (fs::exists(abs) || fs::is_symlink(abs)) {
                updated.push_back(make_index_entry(repo, e.name, true));
            }
        }
        idx.entries = std::move(updated);
        index_write(repo, idx);
    }

    std::vector<FlatTreeEntry> flat_entries;
    flat_entries.reserve(idx.entries.size());
    for (const auto& e : idx.entries) {
        flat_entries.push_back({e.name, e.mode_octal_str(), e.sha});
    }

    std::string tree_sha = build_tree_from_entries(repo, flat_entries);
    auto parent_commit = repo.get_head_commit();

    if (!allow_empty) {
        if (parent_commit.has_value()) {
            std::string parent_tree = object_find(repo, *parent_commit, "tree", true);
            if (parent_tree == tree_sha) {
                std::cerr << "nothing to commit, working tree clean\n";
                return 1;
            }
        } else if (flat_entries.empty()) {
            std::cerr << "nothing to commit (create/copy files and use \"wyag add\" to track)\n";
            return 1;
        }
    }

    if (message.back() != '\n') {
        message.push_back('\n');
    }

    std::string sig = make_config_user_line(repo);
    GitCommit commit;
    commit.kvlm.set("tree", tree_sha);
    if (parent_commit.has_value()) {
        commit.kvlm.add("parent", *parent_commit);
    }
    commit.kvlm.set("author", sig);
    commit.kvlm.set("committer", sig);
    commit.kvlm.message = message;

    std::string commit_sha = object_write(commit, &repo, true);

    auto active_branch = repo.get_active_branch();
    if (active_branch.has_value()) {
        repo.ref_create("heads/" + *active_branch, commit_sha);
    } else {
        write_file_bytes(repo.git_path("HEAD"), commit_sha + "\n");
    }

    std::string first_line = message;
    size_t nl = first_line.find('\n');
    if (nl != std::string::npos) first_line = first_line.substr(0, nl);

    std::string branch_label = active_branch.has_value() ? *active_branch : "detached HEAD";
    std::string root_tag = parent_commit.has_value() ? "" : " (root-commit)";
    std::cout << "[" << branch_label << root_tag << " " << commit_sha.substr(0, 7) << "] " << first_line << "\n";

    return 0;
}
