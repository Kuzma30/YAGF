#pragma once

#include "exporttypes.h"
#include "ocrdocument.h"

#include <atomic>
#include <optional>

namespace yagf::processing {

// Export through Cuneiform: the pages, oriented and preprocessed as in the
// editor, are recognized again by cuneiform, which writes the document
// with its own layout, fonts, tables and pictures (cuneiform -f pdf, docx
// or latex, from cuneiform-ai). Corrections made in YAGF are not in it.
class CuneiformExporter {
public:
    enum class Format : quint8 { Pdf, Docx, Latex };

    // The cuneiform on PATH, if it writes the format; else why not.
    static std::optional<QString> unavailable(Format format);
    // The Cuneiform language for the document: the language most of its
    // recognized pages have, else the document's.
    static QString language(const core::OcrDocument &document);
    static QString suffix(Format format);

    // All pages of the document, or only one.
    static ExportResult write(const core::OcrDocument &document, const QString &destination, Format format,
                              const std::atomic_bool &cancelled, const ExportProgress &progress = {},
                              std::optional<int> onlyPage = {});
};

} // namespace yagf::processing
