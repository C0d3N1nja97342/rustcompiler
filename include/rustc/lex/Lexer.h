// Lexer — turns a source string into a Token stream.
// Handles comments (// and /* */ nested), all the operator forms above,
// integer suffixes, escape sequences in strings/chars, and lifetimes.
#pragma once
#include "rustc/common/Diag.h"
#include "rustc/common/Symbol.h"
#include "rustc/lex/Token.h"
#include <string>
#include <vector>

namespace rc {

class Lexer {
public:
    Lexer(const std::string& source, Interner& interner, DiagSink& sink);
    std::vector<Token> tokenize();

private:
    const std::string& src_;
    Interner& interner_;
    DiagSink& sink_;
    std::size_t pos_ = 0;

    char peek(std::size_t off = 0) const;
    char advance();
    bool match(char c);
    bool eof() const { return pos_ >= src_.size(); }

    Token make(Tok k, std::size_t lo) const;
    void skip_trivia();
    Token lex_one();
    Token lex_number(std::size_t lo);
    Token lex_ident_or_kw(std::size_t lo);
    Token lex_string(std::size_t lo);
    Token lex_raw_string(std::size_t lo);
    Token lex_char_or_lifetime(std::size_t lo);
};

} // namespace rc
