CXX := g++
CXXFLAGS := -std=c++17 -Wall -Wextra -Wpedantic -O2
LDFLAGS := -lz -lcrypto

SRCS := src/main.cpp \
        src/repository.cpp \
        src/object.cpp \
        src/index.cpp \
        src/ignore.cpp \
        src/commands.cpp \
        src/utils.cpp

TARGET := wyag

.PHONY: all clean test

all: $(TARGET)

$(TARGET): $(SRCS) src/*.h
	$(CXX) $(CXXFLAGS) -o $(TARGET) $(SRCS) $(LDFLAGS)

test: $(TARGET)
	bash tests/test_wyag.sh

clean:
	rm -f $(TARGET)
