#include "rustc/common/Diag.h"
#include <ostream>

namespace rc {

void DiagSink::error(Span s, std::string msg) {
    diags_.push_back({Diag::Level::Error, s, std::move(msg)});
    ++errors_;
}
void DiagSink::warn(Span s, std::string msg) {
    diags_.push_back({Diag::Level::Warn, s, std::move(msg)});
}
void DiagSink::note(Span s, std::string msg) {
    diags_.push_back({Diag::Level::Note, s, std::move(msg)});
}

static void render_one(std::ostream& os,
                       const std::string& filename,
                       const std::string& src,
                       const Diag& d) {
    // Find line number / column for d.span.lo
    std::size_t line = 1, col = 1, line_start = 0;
    for (std::size_t i = 0; i < d.span.lo && i < src.size(); ++i) {
        if (src[i] == '\n') { ++line; col = 1; line_start = i + 1; }
        else { ++col; }
    }
    std::size_t line_end = line_start;
    while (line_end < src.size() && src[line_end] != '\n') ++line_end;

    const char* tag = d.level == Diag::Level::Error ? "error"
                    : d.level == Diag::Level::Warn  ? "warning"
                                                    : "note";
    os << filename << ":" << line << ":" << col << ": " << tag << ": "
       << d.msg << "\n";
    if (line_start < src.size()) {
        os << "  " << std::string(src.begin() + line_start,
                                  src.begin() + line_end) << "\n";
        os << "  ";
        for (std::size_t i = line_start; i < d.span.lo && i < src.size(); ++i) {
            os << (src[i] == '\t' ? '\t' : ' ');
        }
        std::size_t span_len = d.span.hi > d.span.lo ? d.span.hi - d.span.lo : 1;
        for (std::size_t i = 0; i < span_len; ++i) os << '^';
        os << "\n";
    }
}

void DiagSink::render(std::ostream& os,
                      const std::string& filename,
                      const std::string& src) const {
    for (const auto& d : diags_) render_one(os, filename, src, d);
}

} // namespace rc
