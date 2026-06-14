// DiagSink — collects diagnostics and renders them with source context.
// Every phase takes a DiagSink& and reports errors there instead of throwing.
// has_errors() gates the next phase from running on a poisoned IR.
#pragma once
#include "rustc/common/Span.h"
#include <iosfwd>
#include <string>
#include <vector>

namespace rc {

struct Diag {
    enum class Level { Note, Warn, Error };
    Level level;
    Span span;
    std::string msg;
};

class DiagSink {
public:
    void error(Span s, std::string msg);
    void warn(Span s, std::string msg);
    void note(Span s, std::string msg);

    bool has_errors() const { return errors_ > 0; }
    std::size_t error_count() const { return errors_; }
    const std::vector<Diag>& diags() const { return diags_; }

    // Pretty-print all collected diagnostics with source line + caret.
    void render(std::ostream& os,
                const std::string& filename,
                const std::string& source) const;

private:
    std::vector<Diag> diags_;
    std::size_t errors_ = 0;
};

} // namespace rc
