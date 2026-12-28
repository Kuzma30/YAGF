#pragma once

#include "exporttypes.h"
#include "ocrdocument.h"
#include <atomic>

namespace yagf::processing {

// The document as an office file or e-book, through Pandoc from the LaTeX
// LatexDocumentExporter writes: Word, OpenDocument text, RTF or EPUB.
class DocxExporter {
public:
    enum class Format : quint8 { Docx, Odt, Rtf, Epub };
    static ExportResult write(const core::OcrDocument &document, const QString &destination,
                              const std::atomic_bool &cancelled, const ExportProgress &progress = {},
                              Format format = Format::Docx);
    static QString suffix(Format format);
};

} // namespace yagf::processing
