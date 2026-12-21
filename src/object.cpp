#include "object.h"
#include "utils.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <map>
#include <sstream>
#include <stdexcept>

namespace fs = std::filesystem;

namespace {

std::string tree_sort_key(const GitTreeLeaf& leaf) {
    if (leaf.mode == "040000" || leaf.mode == "40000") {
        return leaf.path + "/";
    }
    return leaf.path;
}

std::string normalize_tree_mode_for_write(const std::string& mode) {
    if (mode == "040000") return "40000";
    return mode;
}

std::string normalize_tree_mode_for_read(const std::string& mode) {
    if (mode.size() == 5) return "0" + mode;
    return mode;
}

std::string replace_all(std::string s, const std::string& from, const std::string& to) {
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
    return s;
}

} // namespace

std::string GitTree::serialize() const {
    std::vector<GitTreeLeaf> sorted = items;
    std::sort(sorted.begin(), sorted.end(), [](const GitTreeLeaf& a, const GitTreeLeaf& b) {
        return tree_sort_key(a) < tree_sort_key(b);
    });

    std::string out;
    for (const auto& item : sorted) {
        std::string mode = normalize_tree_mode_for_write(item.mode);
        std::vector<uint8_t> raw_sha = hex_to_raw(item.sha);
        if (raw_sha.size() != 20) {
            throw std::runtime_error("Invalid SHA-1 length in tree entry: " + item.sha);
        }
        out += mode;
        out.push_back(' ');
        out += item.path;
        out.push_back('\0');
        out.append(reinterpret_cast<const char*>(raw_sha.data()), 20);
    }
    return out;
}

void GitTree::deserialize(const std::string& raw) {
    items.clear();
    size_t pos = 0;
    while (pos < raw.size()) {
        size_t space = raw.find(' ', pos);
        if (space == std::string::npos) {
            throw std::runtime_error("Malformed tree object: missing space after mode");
        }
        std::string mode = normalize_tree_mode_for_read(raw.substr(pos, space - pos));

        size_t nul = raw.find('\0', space + 1);
        if (nul == std::string::npos) {
            throw std::runtime_error("Malformed tree object: missing NUL after path");
        }
        std::string path = raw.substr(space + 1, nul - (space + 1));

        if (nul + 1 + 20 > raw.size()) {
            throw std::runtime_error("Malformed tree object: truncated SHA-1");
        }
        const uint8_t* sha_bytes = reinterpret_cast<const uint8_t*>(raw.data() + nul + 1);
        std::string sha = raw_to_hex(sha_bytes, 20);

        items.push_back({mode, path, sha});
        pos = nul + 1 + 20;
    }
}

bool KvlmData::has(const std::string& key) const {
    for (const auto& [k, _] : fields) {
        if (k == key) return true;
    }
    return false;
}

std::vector<std::string> KvlmData::get_all(const std::string& key) const {
    for (const auto& [k, vals] : fields) {
        if (k == key) return vals;
    }
    return {};
}

std::string KvlmData::get_first(const std::string& key) const {
    for (const auto& [k, vals] : fields) {
        if (k == key && !vals.empty()) return vals.front();
    }
    return "";
}

void KvlmData::add(const std::string& key, const std::string& value) {
    for (auto& [k, vals] : fields) {
        if (k == key) {
            vals.push_back(value);
            return;
        }
    }
    fields.push_back({key, {value}});
}

void KvlmData::set(const std::string& key, const std::string& value) {
    for (auto& [k, vals] : fields) {
        if (k == key) {
            vals = {value};
            return;
        }
    }
    fields.push_back({key, {value}});
}

KvlmData kvlm_parse(const std::string& raw) {
    KvlmData out;
    size_t pos = 0;

    while (pos < raw.size()) {
        size_t spc = raw.find(' ', pos);
        size_t nl = raw.find('\n', pos);

        // Blank line (or no more space before newline) marks start of message
        if (spc == std::string::npos || (nl != std::string::npos && nl < spc)) {
            if (nl == pos) {
                out.message = raw.substr(pos + 1);
            } else {
                out.message = raw.substr(pos);
            }
            return out;
        }

        std::string key = raw.substr(pos, spc - pos);
        size_t end = pos;
        while (true) {
            end = raw.find('\n', end + 1);
            if (end == std::string::npos) {
                end = raw.size();
                break;
            }
            if (end + 1 >= raw.size() || raw[end + 1] != ' ') {
                break;
            }
        }

        std::string val = raw.substr(spc + 1, end - (spc + 1));
        val = replace_all(val, "\n ", "\n");
        out.add(key, val);

        if (end >= raw.size()) {
            pos = raw.size();
            break;
        }
        pos = end + 1;
    }

    return out;
}

std::string kvlm_serialize(const KvlmData& kvlm) {
    std::string out;
    for (const auto& [key, vals] : kvlm.fields) {
        for (const auto& val : vals) {
            out += key;
            out.push_back(' ');
            out += replace_all(val, "\n", "\n ");
            out.push_back('\n');
        }
    }
    out.push_back('\n');
    out += kvlm.message;
    return out;
}

std::unique_ptr<GitObject> object_read(const Repository& repo, const std::string& sha) {
    if (sha.size() != 40) {
        throw std::runtime_error("Invalid object SHA-1: " + sha);
    }
    std::string path = repo.git_path("objects/" + sha.substr(0, 2) + "/" + sha.substr(2));
    if (!fs::is_regular_file(path)) {
        throw std::runtime_error("Object not found: " + sha);
    }

    std::string compressed = read_file_bytes(path);
    std::string raw = zlib_decompress(compressed);

    size_t spc = raw.find(' ');
    size_t nul = raw.find('\0');
    if (spc == std::string::npos || nul == std::string::npos || spc > nul) {
        throw std::runtime_error("Malformed object header in " + sha);
    }

    std::string fmt = raw.substr(0, spc);
    size_t declared_size = std::stoull(raw.substr(spc + 1, nul - (spc + 1)));
    std::string body = raw.substr(nul + 1);

    if (declared_size != body.size()) {
        throw std::runtime_error("Malformed object " + sha + ": size mismatch");
    }

    std::unique_ptr<GitObject> obj;
    if (fmt == "blob") {
        obj = std::make_unique<GitBlob>();
    } else if (fmt == "tree") {
        obj = std::make_unique<GitTree>();
    } else if (fmt == "commit") {
        obj = std::make_unique<GitCommit>();
    } else if (fmt == "tag") {
        obj = std::make_unique<GitTag>();
    } else {
        throw std::runtime_error("Unknown object type '" + fmt + "' for " + sha);
    }

    obj->deserialize(body);
    return obj;
}

std::string object_write(const GitObject& obj, const Repository* repo, bool actually_write) {
    std::string body = obj.serialize();
    return object_hash(body, obj.fmt(), repo, actually_write);
}

std::string object_hash(const std::string& data, const std::string& fmt, const Repository* repo, bool actually_write) {
    std::string header = fmt + " " + std::to_string(data.size()) + '\0';
    std::string full_data = header + data;
    std::string sha = sha1_hex(full_data);

    if (actually_write && repo != nullptr) {
        std::string obj_path = repo->git_file("objects/" + sha.substr(0, 2) + "/" + sha.substr(2), true);
        if (!fs::exists(obj_path)) {
            std::string compressed = zlib_compress(full_data);
            write_file_bytes(obj_path, compressed);
        }
    }
    return sha;
}

std::vector<std::string> object_resolve(const Repository& repo, const std::string& name) {
    std::vector<std::string> candidates;
    if (name.empty()) {
        return candidates;
    }

    if (name == "HEAD") {
        auto head = repo.ref_resolve("HEAD");
        if (head.has_value()) {
            candidates.push_back(*head);
        }
        return candidates;
    }

    std::string lower = name;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });

    // Check hex hash or short hex prefix (4..40 chars)
    if (is_hex_string(lower) && lower.size() >= 4 && lower.size() <= 40) {
        if (lower.size() == 40) {
            std::string p = repo.git_path("objects/" + lower.substr(0, 2) + "/" + lower.substr(2));
            if (fs::is_regular_file(p)) {
                candidates.push_back(lower);
                return candidates;
            }
        } else {
            std::string prefix_dir = lower.substr(0, 2);
            std::string rest = lower.substr(2);
            std::string obj_subdir = repo.git_path("objects/" + prefix_dir);
            if (fs::is_directory(obj_subdir)) {
                for (const auto& entry : fs::directory_iterator(obj_subdir)) {
                    if (entry.is_regular_file()) {
                        std::string fname = entry.path().filename().string();
                        if (fname.rfind(rest, 0) == 0) {
                            candidates.push_back(prefix_dir + fname);
                        }
                    }
                }
            }
        }
    }

    // Check refs in standard resolution order
    auto try_ref = [&](const std::string& ref_path) {
        auto r = repo.ref_resolve(ref_path);
        if (r.has_value()) {
            if (std::find(candidates.begin(), candidates.end(), *r) == candidates.end()) {
                candidates.push_back(*r);
            }
        }
    };

    try_ref(name);
    try_ref("refs/" + name);
    try_ref("refs/tags/" + name);
    try_ref("refs/heads/" + name);
    try_ref("refs/remotes/" + name);

    return candidates;
}

std::string object_find(const Repository& repo, const std::string& name, const std::string& fmt, bool follow) {
    std::vector<std::string> shas = object_resolve(repo, name);
    if (shas.empty()) {
        throw std::runtime_error("No such reference or object: " + name);
    }
    if (shas.size() > 1) {
        throw std::runtime_error("Ambiguous reference '" + name + "'");
    }

    std::string sha = shas.front();
    if (fmt.empty()) {
        return sha;
    }

    while (true) {
        auto obj = object_read(repo, sha);
        if (obj->fmt() == fmt) {
            return sha;
        }
        if (!follow) {
            throw std::runtime_error("Object " + sha + " is of type '" + obj->fmt() + "', expected '" + fmt + "'");
        }
        if (obj->fmt() == "tag") {
            auto* tag = dynamic_cast<GitTag*>(obj.get());
            sha = tag->kvlm.get_first("object");
        } else if (obj->fmt() == "commit" && fmt == "tree") {
            auto* commit = dynamic_cast<GitCommit*>(obj.get());
            sha = commit->kvlm.get_first("tree");
        } else {
            throw std::runtime_error("Cannot resolve '" + name + "' to object of type '" + fmt + "'");
        }
    }
}

std::map<std::string, TreeEntryInfo> tree_to_dict(const Repository& repo, const std::string& ref, const std::string& prefix) {
    std::map<std::string, TreeEntryInfo> ret;
    std::string tree_sha = object_find(repo, ref, "tree", true);
    auto obj = object_read(repo, tree_sha);
    auto* tree = dynamic_cast<GitTree*>(obj.get());
    if (!tree) {
        throw std::runtime_error("Expected tree object for " + tree_sha);
    }

    for (const auto& leaf : tree->items) {
        std::string full_path = prefix.empty() ? leaf.path : (prefix + "/" + leaf.path);
        if (leaf.mode == "040000" || leaf.mode == "40000") {
            auto sub = tree_to_dict(repo, leaf.sha, full_path);
            ret.insert(sub.begin(), sub.end());
        } else {
            ret[full_path] = {leaf.mode, leaf.sha};
        }
    }
    return ret;
}

std::string build_tree_from_entries(const Repository& repo, const std::vector<FlatTreeEntry>& entries) {
    // Group entries by directory path ("" = root)
    std::map<std::string, std::vector<GitTreeLeaf>> contents;
    contents[""] = {};

    for (const auto& e : entries) {
        fs::path p(e.path);
        std::string dir = p.parent_path().generic_string();
        if (dir == ".") dir = "";
        std::string base = p.filename().generic_string();

        contents[dir].push_back({e.mode, base, e.sha});

        // Ensure all ancestor directories exist in the map
        std::string cur = dir;
        while (!cur.empty()) {
            if (contents.find(cur) == contents.end()) {
                contents[cur] = {};
            }
            fs::path cp(cur);
            std::string parent = cp.parent_path().generic_string();
            if (parent == ".") parent = "";
            cur = parent;
        }
    }

    // Sort directory paths deepest-first so children are hashed before parents
    std::vector<std::string> dirs;
    dirs.reserve(contents.size());
    for (const auto& [dir, _] : contents) {
        dirs.push_back(dir);
    }
    std::sort(dirs.begin(), dirs.end(), [](const std::string& a, const std::string& b) {
        auto depth = [](const std::string& s) {
            if (s.empty()) return 0;
            return static_cast<int>(std::count(s.begin(), s.end(), '/')) + 1;
        };
        int da = depth(a);
        int db = depth(b);
        if (da != db) return da > db;
        return a > b;
    });

    std::string root_sha;
    for (const auto& dir : dirs) {
        GitTree tree;
        tree.items = contents[dir];
        std::string tree_sha = object_write(tree, &repo, true);

        if (dir.empty()) {
            root_sha = tree_sha;
        } else {
            fs::path dp(dir);
            std::string parent = dp.parent_path().generic_string();
            if (parent == ".") parent = "";
            std::string base = dp.filename().generic_string();
            contents[parent].push_back({"040000", base, tree_sha});
        }
    }

    return root_sha;
}

std::string write_blob(const std::string& filePath, const std::string& objectDir) {
    std::string content = read_file_bytes(filePath);
    std::string header = "blob " + std::to_string(content.size()) + '\0';
    std::string full_data = header + content;
    std::string sha = sha1_hex(full_data);

    std::string dir = objectDir + "/" + sha.substr(0, 2);
    std::string fileName = sha.substr(2);
    fs::create_directories(dir);
    std::string out_path = dir + "/" + fileName;
    if (!fs::exists(out_path)) {
        write_file_bytes(out_path, zlib_compress(full_data));
    }
    return sha;
}
