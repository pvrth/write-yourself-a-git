#ifndef COMMANDS_H
#define COMMANDS_H

#include <string>
#include <vector>

int cmd_init(const std::vector<std::string>& args);
int cmd_hash_object(const std::vector<std::string>& args);
int cmd_cat_file(const std::vector<std::string>& args);
int cmd_ls_tree(const std::vector<std::string>& args);
int cmd_log(const std::vector<std::string>& args);
int cmd_show_ref(const std::vector<std::string>& args);
int cmd_tag(const std::vector<std::string>& args);
int cmd_rev_parse(const std::vector<std::string>& args);
int cmd_branch(const std::vector<std::string>& args);
int cmd_checkout(const std::vector<std::string>& args);
int cmd_ls_files(const std::vector<std::string>& args);
int cmd_check_ignore(const std::vector<std::string>& args);
int cmd_status(const std::vector<std::string>& args);
int cmd_add(const std::vector<std::string>& args);
int cmd_rm(const std::vector<std::string>& args);
int cmd_commit(const std::vector<std::string>& args);

#endif
