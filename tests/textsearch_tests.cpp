// Find and replace over the recognized words of a document.
#include "textsearch.h"

#include <cstdio>

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>

using namespace yagf::core;

namespace {
OcrPage page(int number, const QStringList &lines)
{
    OcrPage p;
    p.number = number;
    p.width = p.sourceWidth = 600;
    p.height = p.sourceHeight = 400;
    p.language = QStringLiteral("eng");
    int y = 10, line = 0;
    for (const auto &text : lines) {
        int x = 10;
        ++line;
        for (const auto &word : text.split(' ')) {
            p.words.append({number, 1, 1, line, QRect(x, y, 12 * int(word.size()), 14), word, word, 90});
            x += 12 * int(word.size()) + 10;
        }
        y += 24;
    }
    return p;
}
QString text(const OcrPage &p)
{
    QStringList words;
    for (const auto &w : p.words) words.append(w.text);
    return words.join(' ');
}
}

int main()
{
    OcrDocument doc;
    doc.totalPages = 3;
    doc.replacePage(page(1, {"The cat sat on the mat.", "Concatenate cats"}));
    doc.replacePage(page(3, {"A black Cat and a white cat"}));	// page 2 not recognized

    TextSearch cat{QStringLiteral("cat")};
    assert(findAll(*doc.page(1), 1, cat).size() == 3);	// cat, Concatenate, cats
    cat.wholeWords = true;
    assert(findAll(*doc.page(1), 1, cat).size() == 1);
    cat.matchCase = true;
    assert(findAll(*doc.page(3), 3, cat).size() == 1);
    cat.matchCase = false;

    // going on from a word, over pages and round again
    auto found = findText(doc, 3, cat, 1, 0);
    assert(found && found->page == 1 && found->words == QVector<int>{1});
    found = findText(doc, 3, cat, 1, 2);
    assert(found && found->page == 3 && found->words == QVector<int>{2});
    found = findText(doc, 3, cat, 3, 3);
    assert(found && found->page == 3 && found->words == QVector<int>{6});
    found = findText(doc, 3, cat, 3, 7);
    assert(found && found->page == 1 && found->words == QVector<int>{1});	// came round
    found = findText(doc, 3, cat, 3, 2, false);	// backwards: before word 2 of page 3
    assert(found && found->page == 1 && found->words == QVector<int>{1});
    assert(!findText(doc, 3, TextSearch{QStringLiteral("dog")}, 1, 0));

    // a phrase over words, part of a word
    TextSearch phrase{QStringLiteral("on   THE")};
    found = findText(doc, 3, phrase, 1, 0);
    assert(found && found->words == (QVector<int>{3, 4}) && found->startInFirst == 0 && found->endInLast == 3);
    TextSearch inner{QStringLiteral("cat")};
    const auto all = findAll(*doc.page(1), 1, inner);
    assert(all[1].words == QVector<int>{6} && all[1].startInFirst == 3 && all[1].endInLast == 6);

    // one replaced, the text round it kept
    int count = 0;
    auto replaced = replaceText(*doc.page(1), 1, inner, QStringLiteral("dog"), all[1], &count);
    assert(replaced && count == 1 && text(*replaced) == "The cat sat on the mat. Condogenate cats");
    // all of them, a replacement of two words, and its words keep their boxes
    replaced = replaceText(*doc.page(1), 1, cat, QStringLiteral("big dog"), std::nullopt, &count);
    assert(replaced && count == 1 && text(*replaced) == "The big dog sat on the mat. Concatenate cats");
    replaced = replaceText(*doc.page(3), 3, TextSearch{QStringLiteral("cat")}, QStringLiteral("dog"), std::nullopt, &count);
    assert(replaced && count == 2 && text(*replaced) == "A black dog and a white dog");
    assert(replaced->words[2].bounds == doc.page(3)->words[2].bounds);
    // a phrase replaced by one word, and deleted
    replaced = replaceText(*doc.page(1), 1, phrase, QStringLiteral("upon"), std::nullopt, &count);
    assert(replaced && text(*replaced) == "The cat sat upon mat. Concatenate cats");
    replaced = replaceText(*doc.page(1), 1, TextSearch{QStringLiteral("the mat.")}, QString(), std::nullopt, &count);
    assert(replaced && count == 1 && text(*replaced) == "The cat sat on Concatenate cats");
    // a match that is no longer there
    auto stale = all[1];
    stale.startInFirst = 1;
    assert(!replaceText(*doc.page(1), 1, inner, QStringLiteral("x"), stale));
    // structured items are not searched
    OcrPage table = page(1, {"cat in a table"});
    table.words[0].layoutBlock = true;
    assert(findAll(table, 1, TextSearch{QStringLiteral("cat")}).isEmpty());
    std::puts("textsearch tests passed");
    return 0;
}
