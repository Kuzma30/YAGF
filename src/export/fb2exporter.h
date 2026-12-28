#pragma once

#include "exporttypes.h"
#include "ocrdocument.h"

#include <atomic>

namespace yagf::processing {

// The document as a FictionBook 2 e-book: a section a page, in the reviewed
// reading order; headings as subtitles, paragraphs reflowed (a word broken
// at a line's end joined again), tables with their merged cells, figures
// embedded as PNG, formulas as their text.
class Fb2Exporter {
public:
    static ExportResult write(const core::OcrDocument &document, const QString &destination,
                              const std::atomic_bool &cancelled, const ExportProgress &progress = {});
    // A paragraph's lines as one: joined by spaces, a hyphen at a line's end
    // before a lower-case letter taken away.
    static QString reflow(const QString &lines);
};

} // namespace yagf::processing
