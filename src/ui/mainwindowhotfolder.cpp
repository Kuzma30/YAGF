// Tools > Watched folder: every scan, PDF or DjVu that lands in a folder is
// recognized with the current recognition settings and exported to another
// folder, in the background, while the window's own document stays as it is.
#include "mainwindow.h"
#include "ocrservices.h"
#include "tesseractengine.h"

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QStatusBar>
#include <QTime>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace yagf::ui {

namespace {
QSettings hotFolderSettings() { return QSettings(QStringLiteral("YAGF"), QStringLiteral("YAGF Revival")); }
}

void MainWindow::startHotFolder(const processing::HotFolder::Settings &settings, bool quiet)
{
    if (!hotFolder) {
        hotFolder = std::make_unique<processing::HotFolder>();
        // the recognition settings in force when each file starts
        hotFolder->setEngineFactory([this]() -> std::unique_ptr<processing::IOcrEngine> {
            auto engine = processing::makeOcrServiceEngine(processor.primaryOcrService());
            if (engine) return std::move(*engine);
            return std::make_unique<processing::TesseractEngine>();
        });
        connect(hotFolder.get(), &processing::HotFolder::fileStarted, this, [this](const QString &path) {
            statusBar()->showMessage(tr("Watched folder: reading %1…").arg(QFileInfo(path).fileName()), 5000);
        });
        connect(hotFolder.get(), &processing::HotFolder::fileFinished, this,
                [this](const QString &path, const QStringList &outputs, const QString &error) {
            const QString name = QFileInfo(path).fileName();
            QStringList written;
            for (const auto &output : outputs) written.append(QFileInfo(output).fileName());
            QString line = QTime::currentTime().toString(QStringLiteral("HH:mm:ss ")) +
                (outputs.isEmpty() ? tr("%1 failed: %2").arg(name, error)
                                   : tr("%1 → %2").arg(name, written.join(QStringLiteral(", "))));
            if (!outputs.isEmpty() && !error.isEmpty()) line += QStringLiteral(" (") + error + QLatin1Char(')');
            hotFolderLog.append(line.replace(QLatin1Char('\n'), QStringLiteral("; ")));
            while (hotFolderLog.size() > 200) hotFolderLog.removeFirst();
            statusBar()->showMessage(tr("Watched folder: %1").arg(hotFolderLog.last()), 8000);
            if (auto *log = findChild<QPlainTextEdit *>(QStringLiteral("hotFolderLog"))) log->appendPlainText(hotFolderLog.last());
        });
        connect(hotFolder.get(), &processing::HotFolder::runningChanged, this, [this](bool running) {
            const QSignalBlocker blocker(hotFolderAction);
            hotFolderAction->setChecked(running);
        });
    }
    const auto started = hotFolder->start(settings);
    auto stored = hotFolderSettings();
    if (!started) {
        stored.setValue(QStringLiteral("hotfolder/enabled"), false);
        if (quiet) statusBar()->showMessage(tr("Watched folder not resumed: %1").arg(started.error()), 8000);
        else showError(started.error());
        return;
    }
    stored.setValue(QStringLiteral("hotfolder/enabled"), true);
    statusBar()->showMessage(tr("Watching %1").arg(settings.input), 5000);
}

void MainWindow::configureHotFolder()
{
    {
        const QSignalBlocker blocker(hotFolderAction);	// the check mark follows the folder, not the click
        hotFolderAction->setChecked(hotFolder && hotFolder->isRunning());
    }
    auto stored = hotFolderSettings();
    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("hotFolderDialog"));
    dialog.setWindowTitle(tr("Watched folder"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *about = new QLabel(tr("Scans, photos, PDF and DjVu files put in the input folder are recognized with the current "
                                "recognition settings and exported to the output folder. Each file is then moved to "
                                "\"processed\" (or \"failed\") inside the input folder. The open document is not touched."), &dialog);
    about->setWordWrap(true);
    layout->addWidget(about);
    auto *form = new QFormLayout;
    layout->addLayout(form);
    const auto folderRow = [&](const QString &name, const QString &value) {
        auto *row = new QHBoxLayout;
        auto *edit = new QLineEdit(value, &dialog);
        edit->setObjectName(name);
        auto *browse = new QToolButton(&dialog);
        browse->setText(QStringLiteral("…"));
        connect(browse, &QToolButton::clicked, &dialog, [&dialog, edit] {
            const QString chosen = QFileDialog::getExistingDirectory(&dialog, QString(), edit->text());
            if (!chosen.isEmpty()) edit->setText(chosen);
        });
        row->addWidget(edit);
        row->addWidget(browse);
        return std::pair{row, edit};
    };
    const auto current = hotFolder ? hotFolder->settings() : processing::HotFolder::Settings{};
    auto [inputRow, input] = folderRow(QStringLiteral("hotFolderInput"),
        hotFolder ? current.input : stored.value(QStringLiteral("hotfolder/input")).toString());
    auto [outputRow, output] = folderRow(QStringLiteral("hotFolderOutput"),
        hotFolder ? current.output : stored.value(QStringLiteral("hotfolder/output")).toString());
    form->addRow(tr("Input folder:"), inputRow);
    form->addRow(tr("Output folder:"), outputRow);
    auto *language = new QLineEdit(hotFolder ? current.language :
        stored.value(QStringLiteral("hotfolder/language"), languageEdit->text().trimmed()).toString(), &dialog);
    language->setObjectName(QStringLiteral("hotFolderLanguage"));
    language->setToolTip(tr("OCR language code or combination, for example ukr+eng"));
    form->addRow(tr("Language:"), language);
    const QStringList chosen = hotFolder ? current.formats :
        stored.value(QStringLiteral("hotfolder/formats"), QStringList{QStringLiteral("txt")}).toStringList();
    auto *formatsGrid = new QGridLayout;
    QVector<QCheckBox *> boxes;
    const QStringList formats = processing::HotFolder::formats();
    for (int i = 0; i < formats.size(); ++i) {
        auto *box = new QCheckBox(formats[i] == QStringLiteral("xlsx") || formats[i] == QStringLiteral("csv")
                                      ? tr("%1 (tables)").arg(formats[i].toUpper()) : formats[i].toUpper(), &dialog);
        box->setObjectName(QStringLiteral("hotFolderFormat_") + formats[i]);
        box->setProperty("format", formats[i]);
        box->setChecked(chosen.contains(formats[i]));
        formatsGrid->addWidget(box, i / 4, i % 4);
        boxes.append(box);
    }
    form->addRow(tr("Export as:"), formatsGrid);
    auto *log = new QPlainTextEdit(&dialog);
    log->setObjectName(QStringLiteral("hotFolderLog"));
    log->setReadOnly(true);
    log->setPlaceholderText(tr("Files read appear here."));
    log->setPlainText(hotFolderLog.join(QLatin1Char('\n')));
    log->setMinimumHeight(120);
    layout->addWidget(log);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    auto *toggle = buttons->addButton(QString(), QDialogButtonBox::ActionRole);
    toggle->setObjectName(QStringLiteral("hotFolderToggle"));
    const auto refresh = [this, toggle] {
        toggle->setText(hotFolder && hotFolder->isRunning() ? tr("Stop watching") : tr("Start watching"));
    };
    refresh();
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(toggle, &QPushButton::clicked, &dialog, [&, refresh] {
        if (hotFolder && hotFolder->isRunning()) {
            hotFolder->stop();
            hotFolderSettings().setValue(QStringLiteral("hotfolder/enabled"), false);
            statusBar()->showMessage(tr("Stopped watching the folder"), 5000);
        } else {
            processing::HotFolder::Settings settings;
            settings.input = input->text().trimmed();
            settings.output = output->text().trimmed();
            settings.language = language->text().trimmed();
            settings.formats.clear();
            for (auto *box : boxes) if (box->isChecked()) settings.formats.append(box->property("format").toString());
            auto keep = hotFolderSettings();
            keep.setValue(QStringLiteral("hotfolder/input"), settings.input);
            keep.setValue(QStringLiteral("hotfolder/output"), settings.output);
            keep.setValue(QStringLiteral("hotfolder/language"), settings.language);
            keep.setValue(QStringLiteral("hotfolder/formats"), settings.formats);
            startHotFolder(settings, false);
        }
        refresh();
    });
    layout->addWidget(buttons);
    dialog.resize(560, dialog.sizeHint().height());
    dialog.exec();
}

// at start: the folder watched when YAGF last closed is watched again
void MainWindow::resumeHotFolder()
{
    auto stored = hotFolderSettings();
    if (!stored.value(QStringLiteral("hotfolder/enabled"), false).toBool()) return;
    startHotFolder({.input = stored.value(QStringLiteral("hotfolder/input")).toString(),
                    .output = stored.value(QStringLiteral("hotfolder/output")).toString(),
                    .formats = stored.value(QStringLiteral("hotfolder/formats"), QStringList{QStringLiteral("txt")}).toStringList(),
                    .language = stored.value(QStringLiteral("hotfolder/language"), QStringLiteral("eng")).toString()},
                   true);
}

} // namespace yagf::ui
