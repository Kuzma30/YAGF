#pragma once

#include "exporttypes.h"
#include "ocrdocument.h"

#include <atomic>

namespace yagf::processing {

// A table of the document laid on its grid: each cell at its row and
// column, a merged cell at its top left with its spans.
struct ExportTable {
    struct Cell {
        int row = 0, column = 0, rows = 1, columns = 1;
        QString text;
        bool header = false;
    };
    int page = 0, index = 0;	// the page, and which of its tables (from 1)
    int rowCount = 0, columnCount = 0;
    QVector<Cell> cells;
};

// The tables of the recognized pages, in reading order.
QVector<ExportTable> documentTables(const core::OcrDocument &document);

// The tables to a spreadsheet: CSV (one after another, a blank line between)
// or XLSX (a sheet each, merged cells kept, numbers as numbers).
class TableExporter {
public:
    enum class Format : quint8 { Csv, Xlsx };
    static ExportResult write(const core::OcrDocument &document, const QString &destination, Format format,
                              const std::atomic_bool &cancelled);
};

} // namespace yagf::processing
