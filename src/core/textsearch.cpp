#include "textsearch.h"
#include "wordeditor.h"

#include <QRegularExpression>

namespace yagf::core {
namespace {
const QChar kBarrier(0x1);	// what no search matches: a structured item, a new block

// The page's words as they read, and where each starts in that text.
QString joined(const OcrPage &page, QVector<int> &starts)
{
    QString text;
    starts.clear();
    for (int i = 0; i < page.words.size(); ++i) {
        const OcrWord &word = page.words[i];
        if (i > 0) text += page.words[i - 1].block == word.block ? QChar(' ') : kBarrier;
        starts.append(int(text.size()));
        text += word.layoutBlock ? QString(word.text.size(), kBarrier) : word.text;
    }
    return text;
}

QRegularExpression expression(const TextSearch &search)
{
    static const QRegularExpression spaces(QStringLiteral("\\s+"));
    QStringList parts;
    for (const auto &part : search.pattern.split(spaces, Qt::SkipEmptyParts))
        parts.append(QRegularExpression::escape(part));
    QString body = parts.join(QChar(' '));
    if (search.wholeWords)
        body = QStringLiteral("(?<![\\p{L}\\p{N}_])") + body + QStringLiteral("(?![\\p{L}\\p{N}_])");
    QRegularExpression::PatternOptions options = QRegularExpression::UseUnicodePropertiesOption;
    if (!search.matchCase) options |= QRegularExpression::CaseInsensitiveOption;
    return QRegularExpression(body, options);
}
}

QVector<TextMatch> findAll(const OcrPage &page, int pageNumber, const TextSearch &search)
{
    QVector<TextMatch> found;
    if (search.pattern.trimmed().isEmpty() || page.words.isEmpty()) return found;
    QVector<int> starts;
    const QString text = joined(page, starts);
    const QRegularExpression pattern = expression(search);
    if (!pattern.isValid()) return found;
    auto matches = pattern.globalMatch(text);
    while (matches.hasNext()) {
        const auto m = matches.next();
        const int from = int(m.capturedStart()), to = int(m.capturedEnd());
        if (to <= from) continue;
        // the words it starts and ends in
        const int first = int(std::upper_bound(starts.begin(), starts.end(), from) - starts.begin()) - 1;
        const int last = int(std::upper_bound(starts.begin(), starts.end(), to - 1) - starts.begin()) - 1;
        if (first < 0 || last < first) continue;
        TextMatch match{pageNumber, {}, from - starts[first], to - starts[last]};
        for (int i = first; i <= last; ++i) match.words.append(i);
        if (match.startInFirst >= page.words[first].text.size()) continue;	// starts on the space after a word
        found.append(match);
    }
    return found;
}

std::optional<TextMatch> findText(const OcrDocument &document, int pageCount, const TextSearch &search,
                                  int fromPage, int fromWord, bool forward)
{
    if (pageCount < 1 || search.pattern.trimmed().isEmpty()) return std::nullopt;
    fromPage = std::clamp(fromPage, 1, pageCount);
    const auto onPage = [&](int number) {
        const OcrPage *page = document.page(number);
        return page ? findAll(*page, number, search) : QVector<TextMatch>{};
    };
    // this page from the word on, the other pages in turn, then this page before the word
    for (int step = 0; step <= pageCount; ++step) {
        const int number = forward ? (fromPage - 1 + step) % pageCount + 1
                                   : ((fromPage - 1 - step) % pageCount + pageCount) % pageCount + 1;
        const auto found = onPage(number);
        if (found.isEmpty()) continue;
        if (step == 0 || step == pageCount) {
            const bool after = step == 0;	// first visit: the part after the word (going on)
            QVector<TextMatch> part;
            for (const auto &match : found) {
                const bool later = match.words.first() >= fromWord;
                if (forward ? later == after : later != after) part.append(match);
            }
            if (!part.isEmpty()) return forward ? part.first() : part.last();
            continue;
        }
        return forward ? found.first() : found.last();
    }
    return std::nullopt;
}

std::expected<OcrPage, QString> replaceText(const OcrPage &page, int pageNumber, const TextSearch &search,
                                            const QString &replacement, const std::optional<TextMatch> &match,
                                            int *count)
{
    if (count) *count = 0;
    QVector<TextMatch> matches = findAll(page, pageNumber, search);
    if (match) {
        // still there, as it was found
        const auto same = std::ranges::find_if(matches, [&](const TextMatch &m) {
            return m.words == match->words && m.startInFirst == match->startInFirst && m.endInLast == match->endInLast;
        });
        if (same == matches.end()) return std::unexpected(QStringLiteral("The text found has changed; search again."));
        matches = {*same};
    }
    OcrPage updated = page;
    // from the last, so earlier word indices stay as they were
    for (qsizetype k = matches.size(); k-- > 0;) {
        const TextMatch &m = matches[k];
        const OcrWord &first = updated.words[m.words.first()];
        const OcrWord &last = updated.words[m.words.last()];
        const QString text = first.text.left(m.startInFirst) + replacement + last.text.mid(m.endInLast);
        QVector<EditedWord> words;
        static const QRegularExpression spaces(QStringLiteral("\\s+"));
        for (const auto &part : text.split(spaces, Qt::SkipEmptyParts))
            words.append(EditedWord{part, first.bold, first.italic, first.fontSizePt, first.fontFamily, false});
        auto result = WordEditor::apply(updated, m.words, words);
        if (!result) return std::unexpected(result.error());
        updated = std::move(*result);
        if (count) ++*count;
    }
    return updated;
}

} // namespace yagf::core
