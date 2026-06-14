#include "rustc/lex/Lexer.h"
#include <cctype>
#include <unordered_map>

namespace rc {

const char* tok_name(Tok t) {
    switch (t) {
        case Tok::Ident: return "identifier";
        case Tok::IntLit: return "integer literal";
        case Tok::FloatLit: return "float literal";
        case Tok::StrLit: return "string literal";
        case Tok::CharLit: return "char literal";
        case Tok::Lifetime: return "lifetime";
        case Tok::Eof: return "<eof>";
        default: return "token";
    }
}

Lexer::Lexer(const std::string& src, Interner& it, DiagSink& s)
    : src_(src), interner_(it), sink_(s) {}

char Lexer::peek(std::size_t off) const {
    return pos_ + off < src_.size() ? src_[pos_ + off] : '\0';
}
char Lexer::advance() {
    return pos_ < src_.size() ? src_[pos_++] : '\0';
}
bool Lexer::match(char c) {
    if (peek() == c) { ++pos_; return true; }
    return false;
}
Token Lexer::make(Tok k, std::size_t lo) const {
    Token t; t.kind = k;
    t.span = Span{static_cast<uint32_t>(lo), static_cast<uint32_t>(pos_)};
    return t;
}

void Lexer::skip_trivia() {
    while (!eof()) {
        char c = peek();
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            ++pos_;
        } else if (c == '/' && peek(1) == '/') {
            while (!eof() && peek() != '\n') ++pos_;
        } else if (c == '/' && peek(1) == '*') {
            pos_ += 2;
            int depth = 1;
            while (!eof() && depth > 0) {
                if (peek() == '/' && peek(1) == '*') { pos_ += 2; ++depth; }
                else if (peek() == '*' && peek(1) == '/') { pos_ += 2; --depth; }
                else ++pos_;
            }
            if (depth != 0) {
                sink_.error(Span{(uint32_t)pos_, (uint32_t)pos_},
                            "unterminated /* */ comment");
            }
        } else {
            break;
        }
    }
}

static const std::unordered_map<std::string, Tok>& keyword_map() {
    static const std::unordered_map<std::string, Tok> kw = {
        {"fn", Tok::KwFn}, {"let", Tok::KwLet}, {"mut", Tok::KwMut},
        {"if", Tok::KwIf}, {"else", Tok::KwElse},
        {"while", Tok::KwWhile}, {"loop", Tok::KwLoop},
        {"for", Tok::KwFor}, {"in", Tok::KwIn},
        {"return", Tok::KwReturn},
        {"break", Tok::KwBreak}, {"continue", Tok::KwContinue},
        {"true", Tok::KwTrue}, {"false", Tok::KwFalse},
        {"struct", Tok::KwStruct}, {"enum", Tok::KwEnum},
        {"trait", Tok::KwTrait}, {"impl", Tok::KwImpl},
        {"use", Tok::KwUse}, {"mod", Tok::KwMod},
        {"pub", Tok::KwPub}, {"self", Tok::KwSelf}, {"Self", Tok::KwSelfTy},
        {"super", Tok::KwSuper}, {"crate", Tok::KwCrate},
        {"as", Tok::KwAs}, {"match", Tok::KwMatch},
        {"type", Tok::KwType}, {"const", Tok::KwConst}, {"static", Tok::KwStatic},
        {"ref", Tok::KwRef}, {"move", Tok::KwMove},
        {"dyn", Tok::KwDyn}, {"unsafe", Tok::KwUnsafe},
        {"where", Tok::KwWhere}, {"async", Tok::KwAsync},
        {"await", Tok::KwAwait}, {"box", Tok::KwBox},
    };
    return kw;
}

Token Lexer::lex_ident_or_kw(std::size_t lo) {
    while (!eof()) {
        char c = peek();
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '_') ++pos_;
        else break;
    }
    std::string text(src_.begin() + lo, src_.begin() + pos_);
    auto& kw = keyword_map();
    auto it = kw.find(text);
    Token t;
    t.span = Span{(uint32_t)lo, (uint32_t)pos_};
    if (it != kw.end()) {
        t.kind = it->second;
    } else if (text == "_") {
        t.kind = Tok::Underscore;
    } else {
        t.kind = Tok::Ident;
    }
    t.ident = interner_.intern(text);
    return t;
}

Token Lexer::lex_number(std::size_t lo) {
    bool is_float = false;
    int base = 10;
    if (peek() == '0' && (peek(1) == 'x' || peek(1) == 'X')) {
        base = 16; pos_ += 2;
        while (std::isxdigit((unsigned char)peek()) || peek() == '_') ++pos_;
    } else if (peek() == '0' && (peek(1) == 'o' || peek(1) == 'O')) {
        base = 8; pos_ += 2;
        while ((peek() >= '0' && peek() <= '7') || peek() == '_') ++pos_;
    } else if (peek() == '0' && (peek(1) == 'b' || peek(1) == 'B')) {
        base = 2; pos_ += 2;
        while (peek() == '0' || peek() == '1' || peek() == '_') ++pos_;
    } else {
        while (std::isdigit((unsigned char)peek()) || peek() == '_') ++pos_;
        if (peek() == '.' && std::isdigit((unsigned char)peek(1))) {
            is_float = true;
            ++pos_;
            while (std::isdigit((unsigned char)peek()) || peek() == '_') ++pos_;
        }
        if (peek() == 'e' || peek() == 'E') {
            is_float = true;
            ++pos_;
            if (peek() == '+' || peek() == '-') ++pos_;
            while (std::isdigit((unsigned char)peek())) ++pos_;
        }
    }
    std::size_t num_end = pos_;

    // Optional suffix: i32/i64/u32/u64/isize/usize/f32/f64
    std::size_t suf_start = pos_;
    if (std::isalpha((unsigned char)peek())) {
        while (std::isalnum((unsigned char)peek()) || peek() == '_') ++pos_;
    }

    Token t;
    t.span = Span{(uint32_t)lo, (uint32_t)pos_};
    std::string num(src_.begin() + lo + (base != 10 ? 2 : 0),
                    src_.begin() + num_end);
    // Strip underscores.
    std::string clean; clean.reserve(num.size());
    for (char c : num) if (c != '_') clean.push_back(c);
    std::string suffix(src_.begin() + suf_start, src_.begin() + pos_);

    if (is_float) {
        t.kind = Tok::FloatLit;
        try { t.float_val = std::stod(clean); }
        catch (...) { sink_.error(t.span, "invalid float literal"); }
        t.float_suffix = interner_.intern(suffix);
    } else {
        t.kind = Tok::IntLit;
        try { t.int_val = std::stoll(clean, nullptr, base); }
        catch (...) { sink_.error(t.span, "integer literal out of range"); }
        t.int_suffix = interner_.intern(suffix);
        t.int_unsigned = !suffix.empty() && suffix.front() == 'u';
    }
    return t;
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + c - 'a';
    if (c >= 'A' && c <= 'F') return 10 + c - 'A';
    return -1;
}

Token Lexer::lex_string(std::size_t lo) {
    advance(); // opening "
    std::string out;
    while (!eof() && peek() != '"') {
        char c = advance();
        if (c == '\\') {
            char e = advance();
            switch (e) {
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case '\\': out.push_back('\\'); break;
                case '\'': out.push_back('\''); break;
                case '"': out.push_back('"'); break;
                case '0': out.push_back('\0'); break;
                case 'x': {
                    int h1 = hex_val(advance());
                    int h2 = hex_val(advance());
                    if (h1 < 0 || h2 < 0) {
                        sink_.error(Span{(uint32_t)lo, (uint32_t)pos_},
                                    "invalid \\x escape");
                    } else {
                        out.push_back(static_cast<char>(h1 * 16 + h2));
                    }
                    break;
                }
                default:
                    sink_.error(Span{(uint32_t)(pos_-2), (uint32_t)pos_},
                                "unknown escape sequence");
            }
        } else {
            out.push_back(c);
        }
    }
    if (peek() != '"') {
        sink_.error(Span{(uint32_t)lo, (uint32_t)pos_},
                    "unterminated string literal");
    } else {
        ++pos_;
    }
    Token t = make(Tok::StrLit, lo);
    t.str_val = std::move(out);
    return t;
}

Token Lexer::lex_raw_string(std::size_t lo) {
    // r"..." or r#"..."# (we accept #-counts up to 16)
    ++pos_; // 'r'
    int hashes = 0;
    while (peek() == '#' && hashes < 16) { ++pos_; ++hashes; }
    if (peek() != '"') {
        sink_.error(Span{(uint32_t)lo, (uint32_t)pos_}, "expected `\"` in raw string");
        return make(Tok::Error, lo);
    }
    ++pos_;
    std::string out;
    while (!eof()) {
        if (peek() == '"') {
            std::size_t save = pos_;
            ++pos_;
            int n = 0;
            while (n < hashes && peek() == '#') { ++pos_; ++n; }
            if (n == hashes) break;
            pos_ = save;
            out.push_back(advance());
        } else {
            out.push_back(advance());
        }
    }
    Token t = make(Tok::RawStrLit, lo);
    t.str_val = std::move(out);
    return t;
}

Token Lexer::lex_char_or_lifetime(std::size_t lo) {
    // After a single quote we either have:
    //   - a char literal:  'a', '\n', '\xFF'
    //   - a lifetime:      'static, 'a   (identifier, no closing ')
    advance(); // consume '
    // Lifetime if next looks like an identifier and is followed by a non-quote.
    if ((std::isalpha((unsigned char)peek()) || peek() == '_')
        && peek(1) != '\'' && peek(2) != '\'') {
        // Could still be a single-char literal like 'a'. Distinguish by the
        // closing quote: if src[pos+1] == '\'' it's a char.
        std::size_t save = pos_;
        std::size_t end = pos_;
        while (std::isalnum((unsigned char)src_[end]) || src_[end] == '_') ++end;
        if (end < src_.size() && src_[end] == '\'') {
            // Char literal with single ASCII char
            // fall through
        } else {
            // Lifetime
            pos_ = save;
            std::size_t start = pos_;
            while (std::isalnum((unsigned char)peek()) || peek() == '_') ++pos_;
            std::string name(src_.begin() + start, src_.begin() + pos_);
            Token t = make(Tok::Lifetime, lo);
            t.ident = interner_.intern(name);
            return t;
        }
    }
    // Char literal
    std::string out;
    if (peek() == '\\') {
        advance();
        char e = advance();
        switch (e) {
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case '\\': out.push_back('\\'); break;
            case '\'': out.push_back('\''); break;
            case '"': out.push_back('"'); break;
            case '0': out.push_back('\0'); break;
            default:
                sink_.error(Span{(uint32_t)lo, (uint32_t)pos_},
                            "unknown escape sequence");
        }
    } else if (!eof()) {
        out.push_back(advance());
    }
    if (peek() != '\'') {
        sink_.error(Span{(uint32_t)lo, (uint32_t)pos_}, "unterminated char literal");
    } else {
        ++pos_;
    }
    Token t = make(Tok::CharLit, lo);
    t.str_val = std::move(out);
    return t;
}

Token Lexer::lex_one() {
    skip_trivia();
    std::size_t lo = pos_;
    if (eof()) return make(Tok::Eof, lo);

    char c = peek();
    // r"..." raw strings
    if (c == 'r' && (peek(1) == '"' || peek(1) == '#')) {
        return lex_raw_string(lo);
    }
    if (std::isalpha((unsigned char)c) || c == '_') {
        return lex_ident_or_kw(lo);
    }
    if (std::isdigit((unsigned char)c)) {
        return lex_number(lo);
    }
    if (c == '"') return lex_string(lo);
    if (c == '\'') return lex_char_or_lifetime(lo);

    // Punctuation
    advance();
    switch (c) {
        case '(': return make(Tok::LParen, lo);
        case ')': return make(Tok::RParen, lo);
        case '{': return make(Tok::LBrace, lo);
        case '}': return make(Tok::RBrace, lo);
        case '[': return make(Tok::LBracket, lo);
        case ']': return make(Tok::RBracket, lo);
        case ',': return make(Tok::Comma, lo);
        case ';': return make(Tok::Semi, lo);
        case '@': return make(Tok::At, lo);
        case '#': return make(Tok::Pound, lo);
        case '$': return make(Tok::Dollar, lo);
        case '?': return make(Tok::Question, lo);
        case '~': return make(Tok::Tilde, lo);
        case ':':
            if (match(':')) return make(Tok::ColonColon, lo);
            return make(Tok::Colon, lo);
        case '.':
            if (match('.')) {
                if (match('=')) return make(Tok::DotDotEq, lo);
                if (match('.')) return make(Tok::DotDotDot, lo);
                return make(Tok::DotDot, lo);
            }
            return make(Tok::Dot, lo);
        case '=':
            if (match('=')) return make(Tok::EqEq, lo);
            if (match('>')) return make(Tok::FatArrow, lo);
            return make(Tok::Eq, lo);
        case '!':
            if (match('=')) return make(Tok::Ne, lo);
            return make(Tok::Bang, lo);
        case '<':
            if (match('=')) return make(Tok::Le, lo);
            if (match('<')) {
                if (match('=')) return make(Tok::ShlEq, lo);
                return make(Tok::Shl, lo);
            }
            return make(Tok::Lt, lo);
        case '>':
            if (match('=')) return make(Tok::Ge, lo);
            if (match('>')) {
                if (match('=')) return make(Tok::ShrEq, lo);
                return make(Tok::Shr, lo);
            }
            return make(Tok::Gt, lo);
        case '+':
            if (match('=')) return make(Tok::PlusEq, lo);
            return make(Tok::Plus, lo);
        case '-':
            if (match('=')) return make(Tok::MinusEq, lo);
            if (match('>')) return make(Tok::Arrow, lo);
            return make(Tok::Minus, lo);
        case '*':
            if (match('=')) return make(Tok::StarEq, lo);
            return make(Tok::Star, lo);
        case '/':
            if (match('=')) return make(Tok::SlashEq, lo);
            return make(Tok::Slash, lo);
        case '%':
            if (match('=')) return make(Tok::PercentEq, lo);
            return make(Tok::Percent, lo);
        case '&':
            if (match('&')) return make(Tok::AmpAmp, lo);
            if (match('=')) return make(Tok::AmpEq, lo);
            return make(Tok::Amp, lo);
        case '|':
            if (match('|')) return make(Tok::PipePipe, lo);
            if (match('=')) return make(Tok::PipeEq, lo);
            return make(Tok::Pipe, lo);
        case '^':
            if (match('=')) return make(Tok::CaretEq, lo);
            return make(Tok::Caret, lo);
    }
    sink_.error(Span{(uint32_t)lo, (uint32_t)pos_},
                std::string("unexpected character '") + c + "'");
    return make(Tok::Error, lo);
}

std::vector<Token> Lexer::tokenize() {
    std::vector<Token> out;
    while (true) {
        Token t = lex_one();
        if (t.kind == Tok::Error) continue;
        bool last = (t.kind == Tok::Eof);
        out.push_back(std::move(t));
        if (last) break;
    }
    return out;
}

} // namespace rc
