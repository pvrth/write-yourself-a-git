#include "commands.h"

#include <exception>
#include <iostream>
#include <string>
#include <vector>

namespace {

void print_help() {
    std::cout
        << "wyag - Write Yourself a Git (C++ implementation)\n\n"
        << "Usage: wyag <command> [args...]\n\n"
        << "Commands:\n"
        << "  init [path]                             Create an empty wyag repository\n"
        << "  add [-A] [-f] <path>...                 Add file contents to the index\n"
        << "  rm [--cached] [-f] [-r] <path>...       Remove files from the working tree and index\n"
        << "  commit [-a] [--allow-empty] -m <msg>    Record changes to the repository\n"
        << "  status                                  Show the working tree status\n"
        << "  log [-n <N>] [--graphviz] [<commit>]    Show commit logs\n"
        << "  branch [<name> [<start>] | -d <name>]   List, create, or delete branches\n"
        << "  checkout [-f] [-b <branch>] <target>    Switch branches or restore working tree files\n"
        << "  checkout <commit> <empty-dir>           Checkout a commit into an empty directory\n"
        << "  checkout [<commit>] -- <file>...        Restore working tree files\n"
        << "  tag [-a] [-m <msg>] [-d] [<name>]       Create, list, or delete tags\n"
        << "  show-ref                                List references in the repository\n"
        << "  rev-parse [--wyag-type <type>] <name>   Resolve object/ref name to SHA-1\n"
        << "  cat-file (-p | -t | -s | <type>) <obj>  Inspect repository objects\n"
        << "  hash-object [-w] [-t <type>] <file>     Compute object ID and optionally write blob\n"
        << "  ls-tree [-r] <tree-ish>                 List the contents of a tree object\n"
        << "  ls-files [--verbose]                    Show information about files in the index\n"
        << "  check-ignore <path>...                  Debug ignore / exclude files\n"
        << "  help                                    Show this help message\n";
}

} // namespace

int main(int argc, char* argv[]) {
    if (argc < 2) {
        print_help();
        return 1;
    }

    std::string cmd = argv[1];
    std::vector<std::string> args;
    for (int i = 2; i < argc; ++i) {
        args.emplace_back(argv[i]);
    }

    try {
        if (cmd == "help" || cmd == "--help" || cmd == "-h") {
            print_help();
            return 0;
        }
        if (cmd == "init") return cmd_init(args);
        if (cmd == "hash-object") return cmd_hash_object(args);
        if (cmd == "cat-file") return cmd_cat_file(args);
        if (cmd == "ls-tree") return cmd_ls_tree(args);
        if (cmd == "log") return cmd_log(args);
        if (cmd == "show-ref") return cmd_show_ref(args);
        if (cmd == "tag") return cmd_tag(args);
        if (cmd == "rev-parse") return cmd_rev_parse(args);
        if (cmd == "branch") return cmd_branch(args);
        if (cmd == "checkout") return cmd_checkout(args);
        if (cmd == "ls-files") return cmd_ls_files(args);
        if (cmd == "check-ignore") return cmd_check_ignore(args);
        if (cmd == "status") return cmd_status(args);
        if (cmd == "add") return cmd_add(args);
        if (cmd == "rm") return cmd_rm(args);
        if (cmd == "commit") return cmd_commit(args);

        std::cerr << "wyag: '" << cmd << "' is not a wyag command. See 'wyag --help'.\n";
        return 1;
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << "\n";
        return 1;
    }
}
