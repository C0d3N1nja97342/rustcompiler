#!/usr/bin/env bash
# Build script for systems without cmake. Just g++ everything together.
set -e
cd "$(dirname "$0")"

CXX=${CXX:-g++}
CXXFLAGS="-std=c++17 -O2 -Wall -Wextra -Iinclude"
# Static link is friendlier for distribution and avoids mingw DLL search issues.
LDFLAGS="-static"

mkdir -p build
$CXX $CXXFLAGS \
  src/main.cpp src/common/Diag.cpp src/common/Symbol.cpp src/lex/Lexer.cpp \
  src/parse/Parser.cpp src/resolve/Resolver.cpp src/types/TypeCk.cpp \
  src/borrow/BorrowCk.cpp src/mir/Lower.cpp src/codegen/X64.cpp \
  src/driver/Driver.cpp \
  $LDFLAGS -o build/rustc.exe

echo "Built build/rustc.exe"
