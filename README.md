A shitty Git Remake just to Learn sum Basic Fundamentals of Git

I just suck at documentation

I'll be referring this article - https://wyag.thb.lt/

I'm Proud of myself

Now lets get into this projects setup -

### Prerequisites
- A C++17 compiler (`g++`)
- `make`
- `zlib` and `OpenSSL` development libraries (`-lz -lcrypto`)

On Ubuntu/Debian:
```bash
sudo apt install g++ make zlib1g-dev libssl-dev
```

### Build & Test
```bash
make        # builds the ./wyag executable
make test   # runs the test suite (tests/test_wyag.sh)
```

Or compile manually:
```bash
g++ -std=c++17 -O2 -o wyag src/main.cpp src/repository.cpp src/object.cpp src/index.cpp src/ignore.cpp src/commands.cpp src/utils.cpp -lz -lcrypto
```

### Usage
Run `./wyag --help` to see all available commands:
```bash
./wyag init [path]
./wyag add <path>...
./wyag rm [--cached] [-f] [-r] <path>...
./wyag commit -m "<message>"
./wyag status
./wyag log
./wyag branch [<name> | -d <name>]
./wyag checkout [-b <new-branch>] <branch-or-commit>
./wyag tag [-a] [-m <msg>] [<name> [<object>]]
./wyag cat-file (-p | -t | -s) <object>
./wyag hash-object [-w] <file>
./wyag ls-tree [-r] <tree-ish>
./wyag ls-files [--verbose]
./wyag show-ref
./wyag rev-parse <name>
./wyag check-ignore <path>...
```

