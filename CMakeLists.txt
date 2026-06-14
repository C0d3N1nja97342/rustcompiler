cmake_minimum_required(VERSION 3.16)
project(rustcompiler CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
  add_compile_options(/W4 /permissive-)
else()
  add_compile_options(-Wall -Wextra -Wpedantic -Wno-unused-parameter)
endif()

add_executable(rustc
  src/main.cpp
  src/common/Diag.cpp
  src/common/Symbol.cpp
  src/lex/Lexer.cpp
  src/parse/Parser.cpp
  src/resolve/Resolver.cpp
  src/types/TypeCk.cpp
  src/borrow/BorrowCk.cpp
  src/mir/Lower.cpp
  src/codegen/X64.cpp
  src/driver/Driver.cpp
)

target_include_directories(rustc PRIVATE include)
