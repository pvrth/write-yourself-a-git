#ifndef OBJECT_H
#define OBJECT_H

#include "repository.h"
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

class GitObject {
public:
    virtual ~GitObject() = default;
    virtual std::string fmt() const = 0;
    virtual std::string serialize() const = 0;
    virtual void deserialize(const std::string& data) = 0;
};

class GitBlob : public GitObject {
public:
    std::string data;

    GitBlob() = default;
    explicit GitBlob(const std::string& raw) : data(raw) {}

    std::string fmt() const override { return "blob"; }
    std::string serialize() const override { return data; }
    void deserialize(const std::string& raw) override { data = raw; }
};

struct GitTreeLeaf {
    std::string mode; // 6-char mode string e.g. "100644", "100755", "040000", "120000"
    std::string path; // entry basename
    std::string sha;  // 40-char hex SHA-1
};

class GitTree : public GitObject {
public:
    std::vector<GitTreeLeaf> items;

    std::string fmt() const override { return "tree"; }
    std::string serialize() const override;
    void deserialize(const std::string& raw) override;
};

struct KvlmData {
    // Ordered list of (key, values) pairs; empty key is unused (message is stored separately)
    std::vector<std::pair<std::string, std::vector<std::string>>> fields;
    std::string message;

    bool has(const std::string& key) const;
    std::vector<std::string> get_all(const std::string& key) const;
    std::string get_first(const std::string& key) const;
    void add(const std::string& key, const std::string& value);
    void set(const std::string& key, const std::string& value);
};

KvlmData kvlm_parse(const std::string& raw);
std::string kvlm_serialize(const KvlmData& kvlm);

class GitCommit : public GitObject {
public:
    KvlmData kvlm;

    std::string fmt() const override { return "commit"; }
    std::string serialize() const override { return kvlm_serialize(kvlm); }
    void deserialize(const std::string& raw) override { kvlm = kvlm_parse(raw); }
};

class GitTag : public GitObject {
public:
    KvlmData kvlm;

    std::string fmt() const override { return "tag"; }
    std::string serialize() const override { return kvlm_serialize(kvlm); }
    void deserialize(const std::string& raw) override { kvlm = kvlm_parse(raw); }
};

std::unique_ptr<GitObject> object_read(const Repository& repo, const std::string& sha);
std::string object_write(const GitObject& obj, const Repository* repo, bool actually_write = true);
std::string object_hash(const std::string& data, const std::string& fmt, const Repository* repo, bool actually_write = true);
std::vector<std::string> object_resolve(const Repository& repo, const std::string& name);
std::string object_find(const Repository& repo, const std::string& name, const std::string& fmt = "", bool follow = true);

struct TreeEntryInfo {
    std::string mode;
    std::string sha;
};

// Recursively flattens a tree-ish object into a map of relative_path -> {mode, sha}
std::map<std::string, TreeEntryInfo> tree_to_dict(const Repository& repo, const std::string& ref, const std::string& prefix = "");

// Builds tree objects bottom-up from flat entries and returns root tree SHA-1
struct FlatTreeEntry {
    std::string path;
    std::string mode;
    std::string sha;
};
std::string build_tree_from_entries(const Repository& repo, const std::vector<FlatTreeEntry>& entries);

// Legacy helper kept for compatibility
std::string write_blob(const std::string& filePath, const std::string& objectDir);

#endif
