// Proofing the recognized text: uncertain words marked in the editor (as
// FineReader marks them, beside the spelling underline), and find and replace
// over every page of the document.
#include "mainwindow.h"
#include "documentcommands.h"
#include "spellhighlighter.h"

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHelpEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QStatusBar>
#include <QTextEdit>
#include <QToolTip>
#include <QVBoxLayout>

#include <limits>
#include <numeric>

namespace yagf::ui {

using core::OcrPage;
using core::OcrWord;

bool MainWindow::isUncertain(const OcrWord &word)
{
    return !word.reviewed && word.confidence >= 0 && word.confidence < kUncertainConfidence;
}

void MainWindow::refreshUncertainText()
{
    QList<QTextEdit::ExtraSelection> marks;
    int uncertainWords = 0;
    if (uncertainAction && uncertainAction->isChecked()) {
        for (auto it = editorWordRanges.cbegin(); it != editorWordRanges.cend(); ++it) {
            if (it.key() < 0 || it.key() >= displayedWords.size() || it.value().second <= 0) continue;
            const OcrWord *word = displayedWords.at(it.key());
            if (!isUncertain(*word)) continue;
            const auto mark = [&](int from, int length, double confidence, bool letter) {
                QTextEdit::ExtraSelection m;
                m.cursor = QTextCursor(selectionEditor->document());
                m.cursor.setPosition(it.value().first + from);
                m.cursor.setPosition(it.value().first + from + length, QTextCursor::KeepAnchor);
                m.format.setBackground(QColor(255, 220, 150));
                m.format.setProperty(QTextFormat::UserProperty, confidence);
                m.format.setProperty(QTextFormat::UserProperty + 1, letter);
                m.format.setProperty(QTextFormat::UserProperty + 2, word->confidence);
                marks.append(m);
            };
            // its unsure letters when the engine rated each (cuneiform --char-confs), else all of it
            const auto letters = word->uncertainCharacters(kUncertainConfidence);
            if (letters.isEmpty()) mark(0, it.value().second, word->confidence, false);
            for (const auto &[at, confidence] : letters)
                mark(at, at + 1 < word->text.size() && word->text.at(at).isHighSurrogate() ? 2 : 1, confidence, true);
            ++uncertainWords;
        }
    }
    selectionEditor->setExtraSelections(marks);
    const QString base = selectionLabel->property("baseText").toString();
    if (!base.isEmpty())
        selectionLabel->setText(uncertainWords == 0 ? base : tr("%1 · %n uncertain", nullptr, uncertainWords).arg(base));
}

bool MainWindow::showEditorTip(QHelpEvent *event)
{
    const QTextCursor at = selectionEditor->cursorForPosition(event->pos());
    const int position = at.position();
    for (const auto &mark : selectionEditor->extraSelections()) {
        const QVariant confidence = mark.format.property(QTextFormat::UserProperty);
        if (!confidence.isValid() || position < mark.cursor.selectionStart() || position > mark.cursor.selectionEnd()) continue;
        QTextCursor word = mark.cursor;
        QString tip;
        if (mark.format.property(QTextFormat::UserProperty + 1).toBool()) {
            tip = tr("Uncertain letter \"%1\": confidence %2% (the word %3%)").arg(mark.cursor.selectedText())
                      .arg(qRound(confidence.toDouble())).arg(qRound(mark.format.property(QTextFormat::UserProperty + 2).toDouble()));
            word.select(QTextCursor::WordUnderCursor);
        } else tip = tr("Uncertain recognition: confidence %1%").arg(qRound(confidence.toDouble()));
        if (spellHighlighter->isMisspelled(word.selectedText()))
            tip += '\n' + tr("Not in the spelling dictionary: right-click for replacements.");
        else tip += '\n' + tr("Compare it with the page; Apply correction marks it checked.");
        QToolTip::showText(event->globalPos(), tip, selectionEditor->viewport());
        return true;
    }
    QToolTip::hideText();
    return false;
}

void MainWindow::showFindReplace(bool replace)
{
    if (!findDialog) {
        findDialog = new QDialog(this);
        findDialog->setObjectName(QStringLiteral("findReplaceDialog"));
        findDialog->setWindowTitle(tr("Find and replace"));
        auto *layout = new QVBoxLayout(findDialog);
        auto *form = new QFormLayout;
        findEdit = new QLineEdit(findDialog);
        findEdit->setObjectName(QStringLiteral("findText"));
        findEdit->setClearButtonEnabled(true);
        replaceEdit = new QLineEdit(findDialog);
        replaceEdit->setObjectName(QStringLiteral("replaceText"));
        replaceEdit->setClearButtonEnabled(true);
        form->addRow(tr("Find:"), findEdit);
        form->addRow(tr("Replace with:"), replaceEdit);
        layout->addLayout(form);
        findCase = new QCheckBox(tr("Match case"), findDialog);
        findCase->setObjectName(QStringLiteral("findMatchCase"));
        findWhole = new QCheckBox(tr("Whole words"), findDialog);
        findWhole->setObjectName(QStringLiteral("findWholeWords"));
        auto *options = new QHBoxLayout;
        options->addWidget(findCase);
        options->addWidget(findWhole);
        options->addStretch();
        layout->addLayout(options);
        findStatus = new QLabel(findDialog);
        findStatus->setObjectName(QStringLiteral("findStatus"));
        findStatus->setWordWrap(true);
        layout->addWidget(findStatus);
        auto *buttons = new QDialogButtonBox(findDialog);
        auto *previous = buttons->addButton(tr("Previous"), QDialogButtonBox::ActionRole);
        previous->setObjectName(QStringLiteral("findPrevious"));
        auto *next = buttons->addButton(tr("Find next"), QDialogButtonBox::ActionRole);
        next->setObjectName(QStringLiteral("findNext"));
        next->setDefault(true);
        auto *one = buttons->addButton(tr("Replace"), QDialogButtonBox::ActionRole);
        one->setObjectName(QStringLiteral("replaceOne"));
        auto *all = buttons->addButton(tr("Replace all"), QDialogButtonBox::ActionRole);
        all->setObjectName(QStringLiteral("replaceAll"));
        buttons->addButton(QDialogButtonBox::Close);
        layout->addWidget(buttons);
        connect(previous, &QPushButton::clicked, this, [this] { findNext(false); });
        connect(next, &QPushButton::clicked, this, [this] { findNext(true); });
        connect(one, &QPushButton::clicked, this, &MainWindow::replaceFound);
        connect(all, &QPushButton::clicked, this, &MainWindow::replaceAll);
        connect(buttons, &QDialogButtonBox::rejected, findDialog, &QDialog::hide);
        const auto changed = [this] { lastFound.reset(); findStatus->clear(); };
        connect(findEdit, &QLineEdit::textChanged, this, changed);
        connect(findCase, &QCheckBox::toggled, this, changed);
        connect(findWhole, &QCheckBox::toggled, this, changed);
    }
    // what is selected in the text, when it is a phrase
    const QString selected = selectionEditor->textCursor().selectedText();
    if (!selected.isEmpty() && selected.size() <= 80 && !selected.contains(QChar::ParagraphSeparator))
        findEdit->setText(selected);
    findDialog->show();
    findDialog->raise();
    findDialog->activateWindow();
    (replace && !findEdit->text().isEmpty() ? replaceEdit : findEdit)->setFocus();
    (replace && !findEdit->text().isEmpty() ? replaceEdit : findEdit)->selectAll();
}

core::TextSearch MainWindow::currentSearch() const
{
    return {findEdit ? findEdit->text() : QString(), findCase && findCase->isChecked(), findWhole && findWhole->isChecked()};
}

void MainWindow::findNext(bool forward)
{
    if (!findDialog || processor.isBusy() || exportBusy || !maybeApplyEditor()) return;
    const auto search = currentSearch();
    if (search.pattern.trimmed().isEmpty()) return;
    int fromWord = forward ? 0 : std::numeric_limits<int>::max();
    if (lastFound && lastFound->page == currentPage)
        fromWord = lastFound->words.value(0, -1) + (forward ? 1 : 0);
    else if (!selectedWords.isEmpty() && selectedWords.size() < displayedWords.size())
        fromWord = selectedWords.first();	// from the words chosen on the page
    const auto found = core::findText(document, pageCount, search, currentPage, fromWord, forward);
    if (!found) {
        lastFound.reset();
        findStatus->setText(document.wordCount() == 0 ? tr("Recognize the pages first: only recognized text is searched.")
                                                      : tr("\"%1\" was not found.").arg(search.pattern));
        return;
    }
    findStatus->setText(found->page != currentPage ? tr("Found on page %1.").arg(found->page) : QString());
    findTarget = found;
    if (found->page != currentPage || imagePath.isEmpty()) showPage(found->page);
    else finishFind();
}

void MainWindow::finishFind()
{
    if (!findTarget || findTarget->page != currentPage || imagePath.isEmpty()) return;
    const auto match = *findTarget;
    const OcrPage *page = document.page(currentPage);
    if (!page || displayedWords.size() != page->words.size()) return;	// its words are not shown yet
    findTarget.reset();
    if (match.words.isEmpty() || match.words.last() >= page->words.size()) return;
    // the match in its text: the chosen words when they hold it, else the page's
    const bool within = std::ranges::all_of(match.words, [this](int i) { return selectedWords.contains(i); });
    if (!within) {
        selectedRegionIds.clear();
        selectedImageRegion = -1;
        refreshImageRegionSelection(false);
        QVector<int> all(page->words.size());
        std::iota(all.begin(), all.end(), 0);
        updateSelection(all);
    }
    lastFound = match;
    const auto first = editorWordRanges.value(match.words.first(), {-1, 0});
    const auto last = editorWordRanges.value(match.words.last(), {-1, 0});
    if (first.first >= 0 && last.first >= 0) {
        QTextCursor cursor(selectionEditor->document());
        cursor.setPosition(first.first + match.startInFirst);
        cursor.setPosition(last.first + match.endInLast, QTextCursor::KeepAnchor);
        selectionEditor->setTextCursor(cursor);
        selectionEditor->ensureCursorVisible();
    }
    QRect bounds;
    for (int i : match.words) bounds |= page->words[i].bounds;
    if (!bounds.isEmpty()) view->centerOn(bounds.center());
}

void MainWindow::replaceFound()
{
    if (!findDialog || processor.isBusy() || exportBusy) return;
    if (editorPending || !lastFound || lastFound->page != currentPage) {
        // edits in the editor come first; then what to replace is found again
        if (!maybeApplyEditor()) return;
        lastFound.reset();
        findNext(true);
        return;
    }
    const OcrPage *page = document.page(currentPage);
    if (!page) return;
    const auto match = *lastFound;
    const auto search = currentSearch();
    int count = 0;
    auto result = core::replaceText(*page, currentPage, search, replaceEdit->text(), match, &count);
    if (!result) {
        lastFound.reset();
        findStatus->setText(result.error());
        return;
    }
    // go on after what was put in: the words the replaced ones became
    const QString made = page->words[match.words.first()].text.left(match.startInFirst) + replaceEdit->text()
        + page->words[match.words.last()].text.mid(match.endInLast);
    static const QRegularExpression spaces(QStringLiteral("\\s+"));
    const int words = int(made.split(spaces, Qt::SkipEmptyParts).size());
    undoStack.push(new ReplaceTextCommand(document, currentPage, std::move(*result)));
    lastFound = core::TextMatch{currentPage, {match.words.first() + words - 1}, 0, 0};
    findNext(true);
}

void MainWindow::replaceAll()
{
    if (!findDialog || processor.isBusy() || exportBusy || !maybeApplyEditor()) return;
    const auto search = currentSearch();
    if (search.pattern.trimmed().isEmpty()) return;
    int total = 0, pages = 0;
    QString failure;
    for (int number = 1; number <= pageCount; ++number) {
        const OcrPage *page = document.page(number);
        if (!page || core::findAll(*page, number, search).isEmpty()) continue;
        int count = 0;
        auto result = core::replaceText(*page, number, search, replaceEdit->text(), std::nullopt, &count);
        if (!result) { failure = result.error(); continue; }
        if (pages++ == 0) undoStack.beginMacro(tr("Replace all"));
        undoStack.push(new ReplaceTextCommand(document, number, std::move(*result)));
        total += count;
    }
    if (pages > 0) undoStack.endMacro();
    lastFound.reset();
    findStatus->setText(total == 0 ? (failure.isEmpty() ? tr("\"%1\" was not found.").arg(search.pattern) : failure)
                                   : tr("Replaced %n time(s) on %1 page(s).", nullptr, total).arg(pages));
    if (total > 0) statusBar()->showMessage(tr("Replaced %n time(s). Use Edit → Undo to reverse it.", nullptr, total));
}

} // namespace yagf::ui
