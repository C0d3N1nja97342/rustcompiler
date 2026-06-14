// Token kinds + literal payload. Lexer produces a vector of these.
#pragma once
#include "rustc/common/Span.h"
#include "rustc/common/Symbol.h"
#include <string>

namespace rc {

enum class Tok {
    // Punctuation & operators
    LParen, RParen, LBrace, RBrace, LBracket, RBracket,
    Comma, Semi, Colon, ColonColon, Dot, DotDot, DotDotEq, DotDotDot,
    Arrow, FatArrow, At, Pound, Dollar, Question,

    Eq, EqEq, Ne, Lt, Le, Gt, Ge,
    Plus, Minus, Star, Slash, Percent,
    Amp, AmpAmp, Pipe, PipePipe, Caret, Bang, Tilde,
    Shl, Shr,
    PlusEq, MinusEq, StarEq, SlashEq, PercentEq,
    AmpEq, PipeEq, CaretEq, ShlEq, ShrEq,

    Underscore,

    // Literals + identifiers
    Ident, IntLit, FloatLit, StrLit, ByteStrLit, CharLit, ByteLit, RawStrLit,
    Lifetime, // 'a

    // Keywords (the subset we recognise)
    KwFn, KwLet, KwMut, KwIf, KwElse, KwWhile, KwLoop, KwFor, KwIn,
    KwReturn, KwBreak, KwContinue,
    KwTrue, KwFalse,
    KwStruct, KwEnum, KwTrait, KwImpl, KwUse, KwMod, KwPub, KwSelf, KwSelfTy,
    KwSuper, KwCrate, KwAs, KwMatch, KwType, KwConst, KwStatic,
    KwRef, KwMove, KwDyn, KwUnsafe, KwWhere, KwAsync, KwAwait, KwBox,

    Eof,
    Error,
};

const char* tok_name(Tok t);

struct Token {
    Tok kind = Tok::Eof;
    Span span;
    // Payloads — only the relevant one is set per kind.
    Symbol ident;       // Ident, Lifetime, keywords (we still record the name)
    long long int_val = 0;
    bool int_unsigned = false;
    Symbol int_suffix; // i64/u32/usize/...
    double float_val = 0.0;
    Symbol float_suffix;
    std::string str_val; // StrLit, CharLit (single char as string), RawStrLit
};

} // namespace rc
