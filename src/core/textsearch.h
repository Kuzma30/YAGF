#pragma once

#include "ocrdocument.h"

#include <expected>
#include <optional>

namespace yagf::core {

// Find and replace over the recognized text. A page's words are searched as
// they read, one space between them, so a phrase can run over several words;
// structured items (tables, display formulas) are not searched.
struct TextSearch {
    QString pattern;	// plain text; any run of spaces in it matches the one between words
    bool matchCase = false;
    bool wholeWords = false;
};

struct TextMatch {
    int page = 0;
    QVector<int> words;	// consecutive words the match covers
    int startInFirst = 0;	// where it starts in the first of them
    int endInLast = 0;	// and ends (one past) in the last
};

// The next match on or after word 'fromWord' of 'fromPage' (before it, going
// backwards), over pages 1..pageCount, coming round once. Nothing when none.
std::optional<TextMatch> findText(const OcrDocument &document, int pageCount, const TextSearch &search,
                                  int fromPage, int fromWord, bool forward = true);
// Every match on the page.
QVector<TextMatch> findAll(const OcrPage &page, int pageNumber, const TextSearch &search);
// The page with 'match' replaced (or, when 'match' is null, every match):
// the text around it in its first and last words is kept, and the words of
// the replacement keep the first word's style. 'count' gets the number made.
std::expected<OcrPage, QString> replaceText(const OcrPage &page, int pageNumber, const TextSearch &search,
                                            const QString &replacement, const std::optional<TextMatch> &match,
                                            int *count = nullptr);

} // namespace yagf::core
