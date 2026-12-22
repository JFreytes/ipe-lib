#include "IpeLibraryCore.h"
#include "DrawingTable.h"
#include "LibraryWindow.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QDir>
#include <QDesktopServices>
#include <QFile>
#include <QFileDialog>
#include <QHeaderView>
#include <QIcon>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QProcess>
#include <QPushButton>
#include <QSpinBox>
#include <QDrag>
#include <QSplitter>
#include <QStandardPaths>
#include <QFileInfo>
#include <QUuid>
#include <QTableWidget>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QWidget>
#include <QPixmap>
#include <QScrollArea>
#include <QShortcut>
#include <QKeyEvent>
#include <QResizeEvent>
#include <QSignalBlocker>
#include <QTimer>
#include <QDateTime>
#include <QFileSystemWatcher>
#include <QFutureWatcher>
#include <QHash>
#include <QQueue>
#include <QSet>
#include <QXmlStreamReader>
#include <QtConcurrentRun>

#include <cstdlib>
#include <filesystem>
#include <algorithm>
#include <utility>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace {
constexpr int kConcurrentPdfValidations = 2;
constexpr char kCopyToIpeText[] = "Copy to IPE";
constexpr char kClipboardToIpeText[] = "Clipboard to IPE";
constexpr char kCopiedButtonStyle[] =
    "QPushButton { background-color: #2e7d32; color: white; border: 1px solid #1b5e20;"
    " border-radius: 3px; padding: 4px 12px; }"
    "QPushButton:hover { background-color: #276b2b; }"
    "QPushButton:pressed { background-color: #1b5e20; }"
    "QPushButton:focus { border: 2px solid #0b2e0e; padding: 3px 11px; }";

struct PageCountResult {
    int pages = 0;
    QString error;
};

struct PdfValidationEntry {
    qint64 size = -1;
    QDateTime modified;
    bool compatible = false;
    int pages = 0;
};

enum class PdfListingState {
    Compatible,
    Pending,
    Unsupported,
};

PageCountResult countIpePages(const QString& path, bool removeAfter) {
    PageCountResult result;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        result.error = file.errorString();
    } else {
        QXmlStreamReader xml(&file);
        int depth = 0;
        bool rootIsIpe = false;
        while (!xml.atEnd()) {
            xml.readNext();
            if (xml.isStartElement()) {
                ++depth;
                if (depth == 1) rootIsIpe = xml.name() == QLatin1String("ipe");
                if (depth == 2 && xml.name() == QLatin1String("page")) ++result.pages;
            } else if (xml.isEndElement()) {
                --depth;
            }
        }
        if (xml.hasError()) result.error = xml.errorString();
        else if (!rootIsIpe) result.error = "Not an Ipe document.";
        else if (result.pages == 0) result.error = "The drawing has no pages.";
        file.close();
    }
    if (removeAfter && !QFile::remove(path)) {
        qWarning("Could not remove temporary page-count file");
    }
    return result;
}
}

class PrototypeWindow : public QWidget {
public:
    PrototypeWindow(ProcessStarter starter, const QString& configFile)
        : processStarter(std::move(starter)),
          ipeConfigFile(configFile.isEmpty()
              ? QDir(QCoreApplication::applicationDirPath()).filePath("ipe-library.ini")
              : configFile) {
        setWindowTitle("Ipe Library");
        setWindowIcon(QIcon(":/branding/ipe-library.ico"));
        resize(960, 620);
        initializeSettings();
        initializeUi();
        refreshLibraries();

        QString root = QApplication::arguments().size() > 1
            ? QApplication::arguments().at(1)
            : qEnvironmentVariable("IPE_LIBRARY_ROOT");
        if (!root.isEmpty()) {
            openRoot(root);
        }
    }

protected:
    void keyPressEvent(QKeyEvent* event) override {
        if (drawings && drawings->hasFocus() &&
            (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)) {
            event->accept();
            return;
        }
        if (drawings && drawings->hasFocus() && event->key() == Qt::Key_Escape) {
            event->accept();
            return;
        }
        QWidget::keyPressEvent(event);
    }

    void resizeEvent(QResizeEvent* event) override {
        QWidget::resizeEvent(event);
        layoutPreview();
    }

    bool eventFilter(QObject* watched, QEvent* event) override {
        if (previewScroll && watched == previewScroll->viewport() && event->type() == QEvent::Resize) {
            layoutPreview();
        }
        return QWidget::eventFilter(watched, event);
    }

    ~PrototypeWindow() override {
        for (QProcess* process : findChildren<QProcess*>(QString(), Qt::FindDirectChildrenOnly)) {
            disconnect(process, nullptr, this, nullptr);
            if (process->state() != QProcess::NotRunning) {
                process->kill();
                if (!process->waitForFinished(3000)) {
                    qWarning("Could not stop preview renderer before closing");
                }
            }
            QFile::remove(process->property("previewOutput").toString());
        }
    }

private:
    ProcessStarter processStarter;
    QLineEdit* searchInput;
    QSpinBox* scale;
    QCheckBox* matchReference;
    QPushButton* copyButton = nullptr;
    QAction* copyAction = nullptr;
    QPushButton* openIpeButton = nullptr;
    QAction* ipeInstallationStatusAction = nullptr;
    QAction* openIpeAction = nullptr;
    QAction* installIpeletAction = nullptr;
    QString ipeletStatus;
    QUrl copiedPacket;
    QSpinBox* page;
    QLabel* pageCount;
    QTreeWidget* folders;
    DrawingTable* drawings;
    QMenu* favorites;
    QMenu* recents;
    QAction* favoriteAction;
    QLabel* preview;
    QScrollArea* previewScroll = nullptr;
    QLabel* status = nullptr;
    QLabel* warnings;
    std::string settingsFile;
    std::string settingsError;
    const QString ipeConfigFile;
    QString rendererConfigError;
    std::string renderer;
    std::string activeRoot;
    std::vector<ipe_library::LibraryRoot> libraries;
    std::vector<std::pair<ipe_library::LibraryRoot, std::string>> drawingCandidates;
    std::vector<std::string> drawingProblems;
    std::uint64_t previewVersion = 0;
    QProcess* previewProcess = nullptr;
    QProcess* pageCountProcess = nullptr;
    QHash<QString, PdfValidationEntry> pdfValidationCache;
    QQueue<QString> pdfValidationQueue;
    QSet<QString> queuedPdfValidation;
    QSet<QString> activePdfValidations;
    QSet<QProcess*> pdfValidationProcesses;
    std::uint64_t selectionVersion = 0;
    bool pageCountValid = false;
    QFileSystemWatcher* drawingWatcher;
    QString countedDrawing;
    QDateTime countedModified;
    qint64 countedSize = -1;
    QPixmap previewPixmap;
    bool fitPreview = true;
    double previewZoom = 1.0;
    double minPreviewZoom = 0.1;
    double maxPreviewZoom = 10.0;

    void initializeSettings() {
        QString local = qEnvironmentVariable("LOCALAPPDATA");
        if (local.isEmpty()) {
            local = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        }
        settingsFile = QDir(local).filePath("IpeLibrary/libraries.xml").toStdString();
        try {
            libraries = ipe_library::loadLibraries(settingsFile);
        } catch (const std::exception& error) {
            libraries.clear();
            settingsError =
                "Cannot load library settings; changes are session-only and will not be saved: " +
                std::string(error.what());
        }

        const QString environmentBin = qEnvironmentVariable("IPE_BIN_DIR");
        QString ipeBin = environmentBin;
        if (ipeBin.isEmpty()) {
            try {
                ipeBin = QString::fromStdString(ipe_library::readIpeBinDirectory(ipeConfigFile.toStdString()));
            } catch (const std::exception& error) {
                rendererConfigError = QString::fromUtf8(error.what());
            }
        }
        const QStringList path = qEnvironmentVariable("PATH").split(';', Qt::SkipEmptyParts);
        std::vector<std::string> directories;
        for (const QString& directory : path) {
            directories.push_back(directory.toStdString());
        }
        if (!ipeBin.isEmpty() && !ipe_library::findIpeRenderer(ipeBin.toStdString(), {})) {
            rendererConfigError = environmentBin.isEmpty()
                ? "The Ipe installation in ipe-library.ini is unavailable."
                : "IPE_BIN_DIR does not point to a valid Ipe installation. "
                  "Correct it or unset it to use ipe-library.ini.";
        }
        auto found = ipe_library::findIpeRenderer(ipeBin.toStdString(), directories);
        if (found) {
            renderer = *found;
            if (!rendererConfigError.isEmpty()) rendererConfigError += " Using Ipe from PATH.";
        }
    }

    QString bundledIpeletPath() const {
        const QString applicationDirectory = QCoreApplication::applicationDirPath();
        for (const QString& candidate : {
                QDir(applicationDirectory).filePath("ipelet/ipe_library_bridge.lua"),
                QDir(applicationDirectory).filePath("../ipelet/ipe_library_bridge.lua"),
                QDir(applicationDirectory).filePath("../../ipelet/ipe_library_bridge.lua"),
                QDir(applicationDirectory).filePath("../../../../ipelet/ipe_library_bridge.lua")}) {
            if (QFileInfo(candidate).isFile()) return candidate;
        }
        return QDir(applicationDirectory).filePath("ipelet/ipe_library_bridge.lua");
    }

    bool configureIpeInstallation(const QString& folder) {
        const auto selected = ipe_library::findIpeRenderer(folder.toStdString(), {});
        if (!selected) {
            const QString error = "Ipe was not found in that folder. Choose the Ipe installation folder or its bin folder.";
            if (auto* message = findChild<QLabel*>("ipeBinMessage"); message && message->isVisible()) {
                message->setText(error);
            } else {
                rendererConfigError = error;
                refreshDrawings();
            }
            return false;
        }
        renderer = *selected;
        const QString binFolder = QFileInfo(QString::fromUtf8(renderer.c_str())).absolutePath();
        rendererConfigError.clear();
        ipeletStatus.clear();

        try {
            ipe_library::saveIpeBinDirectory(ipeConfigFile.toStdString(), binFolder.toStdString());
        } catch (const std::exception& error) {
            rendererConfigError = "Using the selected Ipe folder for this session only. " +
                QString::fromUtf8(error.what()) + " (" + QDir::toNativeSeparators(ipeConfigFile) + ")";
        }
        if (!qEnvironmentVariableIsEmpty("IPE_BIN_DIR")) {
            if (!rendererConfigError.isEmpty()) rendererConfigError += '\n';
            rendererConfigError += "IPE_BIN_DIR overrides ipe-library.ini. "
                "Correct or unset it before restarting Ipe Library.";
        }

        try {
            const QString installed = QString::fromUtf8(
                ipe_library::installIpelet(
                    binFolder.toStdString(), bundledIpeletPath().toStdString()).c_str());
            ipeletStatus = "Ipelet installed: " + QDir::toNativeSeparators(installed);
        } catch (const std::exception& error) {
            ipeletStatus = "Ipelet installation failed: " + QString::fromUtf8(error.what());
            if (!rendererConfigError.isEmpty()) rendererConfigError += '\n';
            rendererConfigError += ipeletStatus;
        }

        if (auto* prompt = findChild<QWidget*>("ipeBinPrompt")) prompt->hide();
        if (ipeInstallationStatusAction) {
            ipeInstallationStatusAction->setText(
                "IPE installation: " + QDir::toNativeSeparators(binFolder));
        }
        if (openIpeButton) openIpeButton->setEnabled(true);
        if (openIpeAction) openIpeAction->setEnabled(true);
        if (installIpeletAction) installIpeletAction->setEnabled(true);
        refreshDrawings();
        if (pageCountValid) updatePreview();
        if (status) status->setText(ipeletStatus);
        return true;
    }

    void addIpePrompt(QVBoxLayout* layout) {
        auto* prompt = new QWidget(this);
        prompt->setObjectName("ipeBinPrompt");
        prompt->setStyleSheet(
            "QWidget#ipeBinPrompt { background-color: #ffdfb3; }"
            "QLabel#ipeBinMessage { color: #482700; }");
        auto* row = new QHBoxLayout(prompt);
        row->setContentsMargins(12, 8, 12, 8);
        auto* message = new QLabel(
            "Configure your Ipe installation to enable previews and open Ipe. "
            "You can choose the installation folder or its bin folder.", prompt);
        message->setObjectName("ipeBinMessage");
        message->setWordWrap(true);
        auto* choose = new QPushButton("Configure IPE installation folder...", prompt);
        choose->setObjectName("chooseIpeBin");
        row->addWidget(message, 1);
        row->addWidget(choose);
        layout->addWidget(prompt);
        connect(choose, &QPushButton::clicked, this, [this]() {
            const QString folder = QFileDialog::getExistingDirectory(this, "Configure IPE installation folder");
            if (folder.isEmpty()) return;
            configureIpeInstallation(folder);
        });
    }

    void initializeUi() {
        auto* layout = new QVBoxLayout(this);
        auto* menuBar = new QMenuBar(this);
        menuBar->setObjectName("menuBar");
        layout->setMenuBar(menuBar);
        auto* fileMenu = menuBar->addMenu("&File");
        fileMenu->setObjectName("fileMenu");
        auto* chooseAction = fileMenu->addAction("Open library folder...");
        chooseAction->setObjectName("openLibraryAction");
        chooseAction->setShortcut(QKeySequence::Open);
        auto* enterPathAction = fileMenu->addAction("Open library path...");
        enterPathAction->setObjectName("openLibraryPathAction");
        fileMenu->addSeparator();
        auto* quitAction = fileMenu->addAction("Quit");
        quitAction->setShortcut(QKeySequence::Quit);
        auto* editMenu = menuBar->addMenu("&Edit");
        editMenu->setObjectName("editMenu");
        copyAction = editMenu->addAction(kCopyToIpeText);
        copyAction->setObjectName("copyToIpeAction");
        copyAction->setShortcut(QKeySequence::Copy);
        auto* libraryMenu = menuBar->addMenu("&Library");
        auto* renameAction = libraryMenu->addAction("Rename selected library...");
        auto* removeAction = libraryMenu->addAction("Remove selected library");
        renameAction->setObjectName("renameLibraryAction");
        removeAction->setObjectName("removeLibraryAction");
        libraryMenu->addSeparator();
        favoriteAction = libraryMenu->addAction("Add favorite");
        favoriteAction->setObjectName("favoriteLibraryAction");
        favorites = menuBar->addMenu("&Favorites");
        favorites->setObjectName("favorites");
        recents = menuBar->addMenu("&Recent libraries");
        recents->setObjectName("recents");
        auto* viewMenu = menuBar->addMenu("&View");
        auto* fitAction = viewMenu->addAction("Fit preview");
        auto* zoomOutAction = viewMenu->addAction("Zoom out");
        auto* zoomInAction = viewMenu->addAction("Zoom in");
        fitAction->setObjectName("fitPreviewAction");
        zoomOutAction->setObjectName("zoomOutAction");
        zoomInAction->setObjectName("zoomInAction");
        auto* ipeMenu = menuBar->addMenu("&IPE installation");
        ipeMenu->setObjectName("ipeInstallationMenu");
        ipeInstallationStatusAction = ipeMenu->addAction("IPE installation: not configured");
        ipeInstallationStatusAction->setObjectName("ipeInstallationStatus");
        ipeInstallationStatusAction->setEnabled(false);
        ipeMenu->addSeparator();
        auto* chooseIpeInstallationAction = ipeMenu->addAction("Configure IPE installation folder...");
        chooseIpeInstallationAction->setObjectName("chooseIpeInstallationAction");
        openIpeAction = ipeMenu->addAction("Open IPE");
        openIpeAction->setObjectName("openIpeAction");
        openIpeAction->setEnabled(!renderer.empty());
        if (!renderer.empty()) {
            ipeInstallationStatusAction->setText(
                "IPE installation: " +
                QDir::toNativeSeparators(QFileInfo(QString::fromUtf8(renderer.c_str())).dir().absolutePath()));
        }
        installIpeletAction = ipeMenu->addAction("Install Ipelet");
        installIpeletAction->setObjectName("installIpeletAction");
        installIpeletAction->setEnabled(!renderer.empty());
        connect(chooseIpeInstallationAction, &QAction::triggered, this, [this]() {
            const QString folder = QFileDialog::getExistingDirectory(this, "Configure IPE installation folder");
            if (folder.isEmpty()) return;
            configureIpeInstallation(folder);
        });
        connect(openIpeAction, &QAction::triggered, this, [this]() { openIpeApplication(); });
        connect(installIpeletAction, &QAction::triggered, this, [this]() {
            if (renderer.empty()) {
                status->setText("Cannot install Ipelet: no Ipe bin folder is configured.");
                return;
            }
            const QString folder = QFileInfo(QString::fromUtf8(renderer.c_str())).dir().absolutePath();
            try {
                const QString installed = QString::fromUtf8(
                    ipe_library::installIpelet(folder.toStdString(), bundledIpeletPath().toStdString()).c_str());
                ipeletStatus = "Ipelet installed: " + QDir::toNativeSeparators(installed);
                status->setText(ipeletStatus);
            } catch (const std::exception& error) {
                ipeletStatus = "Ipelet installation failed: " + QString::fromUtf8(error.what());
                status->setText(ipeletStatus);
            }
        });
        auto* aboutAction = menuBar->addAction("&About");
        aboutAction->setObjectName("aboutAction");
        drawingWatcher = new QFileSystemWatcher(this);
        connect(drawingWatcher, &QFileSystemWatcher::fileChanged, this,
            [this](const QString&) { drawingSelectionChanged(); });
        connect(drawingWatcher, &QFileSystemWatcher::directoryChanged, this,
            [this](const QString&) {
                if (!countedDrawing.isEmpty() &&
                    (!drawingWatcher->files().contains(countedDrawing) || !drawingUnchanged())) {
                    drawingSelectionChanged();
                }
            });

        auto* toolbar = new QHBoxLayout();
        openIpeButton = new QPushButton("Open IPE", this);
        openIpeButton->setObjectName("openIpe");
        openIpeButton->setToolTip("Open the configured Ipe installation");
        openIpeButton->setStyleSheet(
            "QPushButton { background-color: #cce8f8; color: #12344a; border: 1px solid #78a8c2;"
            " border-radius: 4px; padding: 4px 12px; }"
            "QPushButton:hover { background-color: #b7dff4; }"
            "QPushButton:pressed { background-color: #9dcce5; }"
            "QPushButton:focus { border: 2px solid #14567a; padding: 3px 11px; }");
        connect(openIpeButton, &QPushButton::clicked, this, [this]() { openIpeApplication(); });
        toolbar->addWidget(openIpeButton);
        toolbar->addStretch();
        layout->addLayout(toolbar);
        if (renderer.empty()) addIpePrompt(layout);
        auto* split = new QSplitter(Qt::Horizontal, this);
        split->setObjectName("librarySplitter");
        split->setChildrenCollapsible(false);
        auto* left = new QWidget(this);
        auto* leftLayout = new QVBoxLayout(left);
        leftLayout->setContentsMargins(0, 0, 0, 0);
        auto* libraryHeading = new QLabel("IPE Figures Libraries", this);
        libraryHeading->setObjectName("libraryHeading");
        leftLayout->addWidget(libraryHeading);
        folders = new QTreeWidget(this);
        folders->setObjectName("folders");
        folders->setAccessibleName("IPE Figures Libraries");
        folders->setHeaderHidden(true);
        leftLayout->addWidget(folders, 1);
        split->addWidget(left);

        auto* right = new QWidget(this);
        auto* rightLayout = new QVBoxLayout(right);
        rightLayout->setContentsMargins(0, 0, 0, 0);
        auto* searchLayout = new QHBoxLayout();
        searchLayout->addWidget(new QLabel("Search all libraries:", this));
        searchInput = new QLineEdit(this);
        searchInput->setObjectName("search");
        searchInput->setAccessibleName("Search all libraries");
        searchLayout->addWidget(searchInput, 1);
        rightLayout->addLayout(searchLayout);

        auto* contentSplit = new QSplitter(Qt::Vertical, this);
        contentSplit->setObjectName("contentSplitter");
        contentSplit->setChildrenCollapsible(false);
        auto* resultsPane = new QWidget(this);
        auto* resultsLayout = new QVBoxLayout(resultsPane);
        resultsLayout->setContentsMargins(0, 0, 0, 0);
        auto* figuresHeading = new QLabel("IPE Figures", this);
        figuresHeading->setObjectName("figuresHeading");
        resultsLayout->addWidget(figuresHeading);

        drawings = new DrawingTable(this);
        drawings->setObjectName("drawings");
        drawings->setAccessibleName("IPE Figures");
        drawings->setColumnCount(3);
        drawings->setHorizontalHeaderLabels({"Drawing", "Library", "Folder"});
        drawings->setSelectionBehavior(QAbstractItemView::SelectRows);
        drawings->setSelectionMode(QAbstractItemView::SingleSelection);
        drawings->setEditTriggers(QAbstractItemView::NoEditTriggers);
        drawings->setDragDropMode(QAbstractItemView::DragOnly);
        drawings->setDragEnabled(false);
        drawings->setDefaultDropAction(Qt::CopyAction);
        drawings->dragSelected = [this]() { startDrag(); };
        drawings->setContextMenuPolicy(Qt::CustomContextMenu);
        auto* drawingContextMenu = new QMenu(drawings);
        drawingContextMenu->setObjectName("drawingContextMenu");
        connect(drawings, &QTableWidget::itemDoubleClicked, this,
            [this](QTableWidgetItem* item) {
                openDrawing(drawings->item(item->row(), 0)->data(Qt::UserRole).toString());
            });
        connect(drawings, &QWidget::customContextMenuRequested, this,
            [this, drawingContextMenu](const QPoint& position) {
                QTableWidgetItem* item = drawings->itemAt(position);
                if (!item) return;
                const int row = item->row();
                drawings->setCurrentCell(row, 0);
                drawings->selectRow(row);
                const QString file = drawings->item(row, 0)->data(Qt::UserRole).toString();
                drawingContextMenu->clear();
                QAction* openWithIpe = drawingContextMenu->addAction("Open with IPE");
                openWithIpe->setObjectName("openWithIpeAction");
                connect(openWithIpe, &QAction::triggered, this,
                    [this, file]() { openWithIpeApplication(file); });
                if (QFileInfo(file).suffix().compare("pdf", Qt::CaseInsensitive) == 0) {
                    QAction* openWithPdf = drawingContextMenu->addAction("Open with PDF viewer");
                    openWithPdf->setObjectName("openWithPdfViewerAction");
                    connect(openWithPdf, &QAction::triggered, this,
                        [this, file]() { openWithPdfViewer(file); });
                }
                QAction* openLocation = drawingContextMenu->addAction("Open file location");
                openLocation->setObjectName("openFileLocationAction");
                connect(openLocation, &QAction::triggered, this, [this, file]() {
                    openFileLocation(file);
                });
                drawingContextMenu->popup(drawings->viewport()->mapToGlobal(position));
            });
        drawings->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Interactive);
        drawings->horizontalHeader()->resizeSection(0, 180);
        drawings->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
        drawings->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
        resultsLayout->addWidget(drawings, 1);
        contentSplit->addWidget(resultsPane);

        auto* previewPane = new QWidget(this);
        auto* previewLayout = new QVBoxLayout(previewPane);
        previewLayout->setContentsMargins(0, 0, 0, 0);
        auto* zoomLayout = new QHBoxLayout();
        zoomLayout->addWidget(new QLabel("Preview", this));
        zoomLayout->addStretch();
        auto* fitButton = new QPushButton("Fit", this);
        auto* zoomOutButton = new QPushButton("-", this);
        auto* zoomInButton = new QPushButton("+", this);
        fitButton->setObjectName("fitPreview");
        zoomOutButton->setObjectName("zoomOut");
        zoomOutButton->setAccessibleName("Zoom out");
        zoomInButton->setObjectName("zoomIn");
        zoomInButton->setAccessibleName("Zoom in");
        zoomLayout->addWidget(fitButton);
        zoomLayout->addWidget(zoomOutButton);
        zoomLayout->addWidget(zoomInButton);
        previewLayout->addLayout(zoomLayout);

        preview = new QLabel("Select a drawing to preview.", this);
        preview->setObjectName("preview");
        preview->setAccessibleName("Drawing preview");
        preview->setMinimumSize(1, 1);
        preview->setAlignment(Qt::AlignCenter);
        preview->setWordWrap(true);
        previewScroll = new QScrollArea(this);
        previewScroll->setObjectName("previewScroll");
        previewScroll->setWidget(preview);
        previewScroll->setWidgetResizable(false);
        previewScroll->setAlignment(Qt::AlignCenter);
        previewScroll->setMinimumHeight(120);
        previewScroll->viewport()->installEventFilter(this);
        previewLayout->addWidget(previewScroll, 1);

        auto* optionsLayout = new QHBoxLayout();
        optionsLayout->addWidget(new QLabel("Page:", this));
        page = new QSpinBox(this);
        page->setObjectName("page");
        page->setAccessibleName("Page");
        page->setRange(1, 1);
        page->setValue(1);
        page->setEnabled(false);
        optionsLayout->addWidget(page);
        pageCount = new QLabel("/ ?", this);
        pageCount->setObjectName("pageCount");
        optionsLayout->addWidget(pageCount);
        optionsLayout->addWidget(new QLabel("Scale (%):", this));
        scale = new QSpinBox(this);
        scale->setObjectName("scale");
        scale->setAccessibleName("Scale percent");
        scale->setRange(1, 1000);
        scale->setValue(100);
        optionsLayout->addWidget(scale);
        matchReference = new QCheckBox("Match selected Ipe reference", this);
        matchReference->setObjectName("matchReference");
        matchReference->setToolTip(
            "Select one visible object in Ipe before dragging or pasting. The manual scale is used if matching is unavailable.");
        optionsLayout->addStretch();
        copyButton = new QPushButton(kCopyToIpeText, this);
        copyButton->setObjectName("copyToIpe");
        copyButton->setMinimumWidth(
            copyButton->fontMetrics().horizontalAdvance(kClipboardToIpeText) + 32);
        copyButton->setEnabled(false);
        updateCopyButton();
        optionsLayout->addWidget(copyButton);
        previewLayout->addLayout(optionsLayout);
        previewLayout->addWidget(matchReference);
        contentSplit->addWidget(previewPane);
        contentSplit->setSizes({280, 280});
        rightLayout->addWidget(contentSplit, 1);
        split->addWidget(right);
        split->setSizes({260, 700});
        layout->addWidget(split, 1);

        status = new QLabel(this);
        status->setObjectName("status");
        warnings = new QLabel(this);
        warnings->setObjectName("warnings");
        warnings->setTextFormat(Qt::PlainText);
        warnings->setWordWrap(true);
        layout->addWidget(status);
        layout->addWidget(warnings);

        connect(chooseAction, &QAction::triggered, this, &PrototypeWindow::chooseFolder);
        connect(enterPathAction, &QAction::triggered, this, [this]() {
            bool accepted = false;
            const QString path = QInputDialog::getText(this, "Open library path", "Library folder:",
                QLineEdit::Normal, QString::fromUtf8(activeRoot.c_str()), &accepted);
            if (accepted && !path.trimmed().isEmpty()) openRoot(path);
        });
        connect(quitAction, &QAction::triggered, this, &QWidget::close);
        connect(renameAction, &QAction::triggered, this, &PrototypeWindow::renameLibrary);
        connect(removeAction, &QAction::triggered, this, &PrototypeWindow::removeLibrary);
        connect(favoriteAction, &QAction::triggered, this, &PrototypeWindow::toggleFavorite);
        const auto openShortcut = [this](QAction* action) {
            const QString path = action->data().toString();
            QTimer::singleShot(0, this, [this, path]() { openRoot(path); });
        };
        connect(favorites, &QMenu::triggered, this, openShortcut);
        connect(recents, &QMenu::triggered, this, openShortcut);
        connect(searchInput, &QLineEdit::textChanged, this, &PrototypeWindow::refreshDrawings);
        connect(page, qOverload<int>(&QSpinBox::valueChanged), this, &PrototypeWindow::updatePreview);
        connect(page, qOverload<int>(&QSpinBox::valueChanged), this,
            [this]() { resetCopyState(); });
        connect(scale, qOverload<int>(&QSpinBox::valueChanged), this,
            [this]() { resetCopyState(); });
        connect(matchReference, &QCheckBox::toggled, this, [this]() { resetCopyState(); });
        connect(copyButton, &QPushButton::clicked, this, &PrototypeWindow::copyToIpe);
        connect(copyAction, &QAction::triggered, this, &PrototypeWindow::copyToIpe);
        connect(QGuiApplication::clipboard(), &QClipboard::dataChanged, this,
            &PrototypeWindow::clipboardChanged);
        connect(drawings, &QTableWidget::itemSelectionChanged, this, &PrototypeWindow::drawingSelectionChanged);
        connect(folders, &QTreeWidget::itemSelectionChanged, this, &PrototypeWindow::refreshDrawings);
        connect(searchInput, &QLineEdit::returnPressed, this, [this]() {
            if (drawings->rowCount() > 0) {
                drawings->setCurrentCell(0, 0);
                drawings->setFocus();
            }
        });
        connect(fitButton, &QPushButton::clicked, this, [this]() {
            fitPreview = true;
            layoutPreview();
        });
        connect(zoomOutButton, &QPushButton::clicked, this, [this]() {
            changeZoom(1.0 / 1.25);
        });
        connect(zoomInButton, &QPushButton::clicked, this, [this]() {
            changeZoom(1.25);
        });
        connect(fitAction, &QAction::triggered, fitButton, &QPushButton::click);
        connect(zoomOutAction, &QAction::triggered, zoomOutButton, &QPushButton::click);
        connect(zoomInAction, &QAction::triggered, zoomInButton, &QPushButton::click);
        connect(aboutAction, &QAction::triggered, this, &PrototypeWindow::showAbout);
        auto* alt1 = new QShortcut(QKeySequence("Alt+1"), this);
        connect(alt1, &QShortcut::activated, folders, qOverload<>(&QWidget::setFocus));
        auto* alt2 = new QShortcut(QKeySequence("Alt+2"), this);
        connect(alt2, &QShortcut::activated, searchInput, qOverload<>(&QWidget::setFocus));
        auto* alt3 = new QShortcut(QKeySequence("Alt+3"), this);
        connect(alt3, &QShortcut::activated, this, [this]() {
            drawings->setFocus();
            if (drawings->rowCount() > 0 && drawings->currentRow() < 0) {
                drawings->setCurrentCell(0, 0);
            }
        });
        auto* alt4 = new QShortcut(QKeySequence("Alt+4"), this);
        connect(alt4, &QShortcut::activated, page, qOverload<>(&QWidget::setFocus));
    }

    void showAbout() {
        auto* dialog = new QMessageBox(this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setOption(QMessageBox::Option::DontUseNativeDialog);
        dialog->setWindowTitle("About Ipe Library");
        dialog->setIconPixmap(windowIcon().pixmap(64, 64));
        dialog->setTextFormat(Qt::RichText);
        dialog->setTextInteractionFlags(Qt::TextBrowserInteraction | Qt::TextSelectableByMouse);
        dialog->setText(
            "<p><b>Ipe Library</b><br>Version " IPE_LIBRARY_VERSION "<br>Built " __DATE__ "</p>"
            "<p>Developed by Julian Freytes with GitHub Copilot.</p>"
            "<p><a href=\"https://github.com/JFreytes/ipe-lib\">View the public repository on GitHub</a></p>");
        dialog->setStandardButtons(QMessageBox::Close);
        dialog->open();
    }

    ipe_library::LibraryRoot* selectedLibrary() {
        QTreeWidgetItem* item = folders->currentItem();
        while (item && item->parent()) {
            item = item->parent();
        }
        if (!item || item->data(0, Qt::UserRole).isNull()) {
            return nullptr;
        }
        std::string path = item->data(0, Qt::UserRole).toString().toStdString();
        for (ipe_library::LibraryRoot& library : libraries) {
            if (ipe_library::normalizeLibraryPath(library.path) ==
                ipe_library::normalizeLibraryPath(path)) {
                return &library;
            }
        }
        return nullptr;
    }

    std::string settingsDirectory() const {
        return std::filesystem::path(settingsFile).parent_path().u8string();
    }

    bool saveLibraries(std::vector<ipe_library::LibraryRoot> updated) {
        if (!settingsError.empty()) {
            libraries = std::move(updated);
            return true;
        }
        try {
            ipe_library::saveLibraries(settingsFile, updated);
            libraries = std::move(updated);
            return true;
        } catch (const std::exception& error) {
            QMessageBox::warning(this, "Cannot save libraries",
                QString::fromUtf8(error.what()));
            return false;
        }
    }

    void openRoot(const QString& value) {
        try {
            QString trimmed = value.trimmed();
            if (trimmed.startsWith('"') && trimmed.endsWith('"')) {
                trimmed = trimmed.mid(1, trimmed.size() - 2).trimmed();
            }
            std::string normalized = ipe_library::normalizeLibraryPath(trimmed.toStdString());
            if (!std::filesystem::is_directory(std::filesystem::u8path(normalized))) {
                QMessageBox::warning(this, "Cannot open library",
                    "Folder does not exist or cannot be accessed: " + QString::fromUtf8(normalized.c_str()));
                return;
            }

            ipe_library::LibraryRoot* existing = nullptr;
            for (ipe_library::LibraryRoot& library : libraries) {
                if (library.path == normalized) {
                    existing = &library;
                    break;
                }
            }
            std::vector<ipe_library::LibraryRoot> updated = libraries;
            ipe_library::LibraryRoot* opened = nullptr;
            if (!existing) {
                std::filesystem::path path = std::filesystem::u8path(normalized);
                std::string name = path.filename().u8string();
                if (name.empty()) {
                    name = normalized;
                }
                updated.push_back({ name, normalized, false, 0 });
                opened = &updated.back();
            } else {
                opened = &updated[std::distance(libraries.data(),
                    existing)];
            }
            std::vector<ipe_library::LibraryRoot*> recentLibraries;
            for (ipe_library::LibraryRoot& library : updated) {
                if (&library != opened && library.recentOrder > 0) {
                    recentLibraries.push_back(&library);
                }
            }
            std::stable_sort(recentLibraries.begin(), recentLibraries.end(),
                [](const auto* left, const auto* right) {
                    return left->recentOrder < right->recentOrder;
                });
            int order = 0;
            for (auto* library : recentLibraries) {
                library->recentOrder = ++order;
            }
            opened->recentOrder = ++order;
            if (!saveLibraries(updated)) {
                return;
            }
            activeRoot = normalized;
            refreshLibraries(normalized);
        } catch (const std::exception& error) {
            QMessageBox::warning(this, "Cannot open library",
                QString::fromUtf8(error.what()));
        }
    }

    void chooseFolder() {
        QString selected = QFileDialog::getExistingDirectory(
            this, "Select the folder containing Ipe drawings",
            QString::fromUtf8(activeRoot.c_str()));
        if (!selected.isEmpty()) {
            openRoot(selected);
        }
    }

    void addFolderChildren(QTreeWidgetItem* parent, const std::filesystem::path& root) {
        std::error_code error;
        std::vector<std::filesystem::path> children;
        for (std::filesystem::directory_iterator iterator(root, error), end;
             !error && iterator != end; iterator.increment(error)) {
            std::error_code statusError;
            const auto child = iterator->path();
            if (iterator->is_symlink(statusError) || statusError ||
                !iterator->is_directory(statusError) || statusError) {
                continue;
            }
            const std::string name = child.filename().u8string();
            if (!name.empty() && name[0] != '.') children.push_back(child);
        }
        std::sort(children.begin(), children.end());
        for (const auto& child : children) {
            auto* item = new QTreeWidgetItem(parent,
                {QString::fromUtf8(child.filename().u8string().c_str())});
            item->setData(0, Qt::UserRole, QString::fromUtf8(child.u8string().c_str()));
            addFolderChildren(item, child);
        }
    }

    void refreshLibraries(const std::string& selectedPath = {}) {
        folders->clear();
        auto* all = new QTreeWidgetItem(folders, {"All libraries"});
        all->setData(0, Qt::UserRole, {});
        QTreeWidgetItem* selection = all;
        favorites->clear();
        recents->clear();

        for (const ipe_library::LibraryRoot& library : libraries) {
            QString label = QString::fromUtf8(library.name.c_str()) + " [" +
                QString::fromUtf8(library.path.c_str()) + "]";
            auto* item = new QTreeWidgetItem(folders, { label });
            item->setData(0, Qt::UserRole, QString::fromUtf8(library.path.c_str()));
            if (!selectedPath.empty() && library.path == selectedPath) selection = item;
            std::error_code error;
            std::filesystem::path root = std::filesystem::u8path(library.path);
            if (std::filesystem::is_directory(root, error)) {
                addFolderChildren(item, root);
            }
            if (library.favorite) {
                favorites->addAction(QString(label).replace("&", "&&"))
                    ->setData(QString::fromUtf8(library.path.c_str()));
            }
        }
        std::vector<const ipe_library::LibraryRoot*> recentLibraries;
        for (const auto& library : libraries) {
            if (library.recentOrder > 0) recentLibraries.push_back(&library);
        }
        std::stable_sort(recentLibraries.begin(), recentLibraries.end(),
            [](const auto* left, const auto* right) {
                return left->recentOrder > right->recentOrder;
            });
        for (const auto* library : recentLibraries) {
            QString path = QString::fromUtf8(library->path.c_str());
            QString label = QString::fromUtf8(library->name.c_str()) + " [" + path + "]";
            recents->addAction(label.replace("&", "&&"))->setData(path);
        }
        favorites->setEnabled(!favorites->actions().isEmpty());
        recents->setEnabled(!recents->actions().isEmpty());
        folders->setCurrentItem(selection);
        updateFavoriteButton();
        refreshDrawings();
    }

    void renameLibrary() {
        ipe_library::LibraryRoot* library = selectedLibrary();
        if (!library) {
            status->setText("Select a library to rename.");
            return;
        }
        bool accepted = false;
        QString name = QInputDialog::getText(this, "Rename library", "Library name:",
            QLineEdit::Normal, QString::fromUtf8(library->name.c_str()), &accepted);
        name = name.trimmed();
        if (!accepted || name.isEmpty()) {
            return;
        }
        std::vector<ipe_library::LibraryRoot> updated = libraries;
        for (ipe_library::LibraryRoot& replacement : updated) {
            if (replacement.path == library->path) {
                replacement.name = name.toStdString();
                break;
            }
        }
        if (saveLibraries(updated)) {
            refreshLibraries();
        }
    }

    void removeLibrary() {
        ipe_library::LibraryRoot* library = selectedLibrary();
        if (!library) {
            status->setText("Select a library to remove.");
            return;
        }
        std::vector<ipe_library::LibraryRoot> updated;
        for (const ipe_library::LibraryRoot& root : libraries) {
            if (root.path != library->path) {
                updated.push_back(root);
            }
        }
        if (saveLibraries(updated)) {
            activeRoot.clear();
            refreshLibraries();
        }
    }

    void toggleFavorite() {
        ipe_library::LibraryRoot* library = selectedLibrary();
        if (!library) {
            status->setText("Select a library to favorite.");
            return;
        }
        std::vector<ipe_library::LibraryRoot> updated = libraries;
        for (ipe_library::LibraryRoot& root : updated) {
            if (root.path == library->path) {
                root.favorite = !root.favorite;
                break;
            }
        }
        if (saveLibraries(updated)) {
            refreshLibraries();
        }
    }

    void updateFavoriteButton() {
        ipe_library::LibraryRoot* library = selectedLibrary();
        favoriteAction->setEnabled(library != nullptr);
        favoriteAction->setText(library && library->favorite
            ? "Remove favorite" : "Add favorite");
    }

    void pageCountFailed(const QString& message) {
        pageCountValid = false;
        page->setEnabled(false);
        setInsertionAvailable(false);
        pageCount->setText("/ ?");
        showPreviewMessage(message);
        status->setText(message);
    }

    void setInsertionAvailable(bool available) {
        drawings->setDragEnabled(available);
        copyButton->setEnabled(available);
        if (!available) resetCopyState();
    }

    bool drawingUnchanged() const {
        const QFileInfo current(countedDrawing);
        return current.isFile() && current.size() == countedSize &&
            current.lastModified() == countedModified;
    }

    QString pdfConverterPath() const {
        if (renderer.empty()) return {};
        const QString converter = QFileInfo(QString::fromUtf8(renderer.c_str()))
            .dir().filePath("ipetoipe.exe");
        return QFileInfo(converter).isFile() ? converter : QString();
    }

    QString pdfCacheKey(const QString& file) const {
        const QFileInfo info(file);
        const QString canonical = info.canonicalFilePath();
        return canonical.isEmpty() ? info.absoluteFilePath() : canonical;
    }

    PdfListingState pdfListingState(const QString& file) {
        const QFileInfo info(file);
        if (!info.isFile()) return PdfListingState::Unsupported;
        const QString key = pdfCacheKey(file);
        if (pdfConverterPath().isEmpty()) {
            pdfValidationCache.remove(key);
            return PdfListingState::Unsupported;
        }
        const auto cached = pdfValidationCache.constFind(key);
        if (cached != pdfValidationCache.cend() &&
            cached->size == info.size() && cached->modified == info.lastModified()) {
            return cached->compatible
                ? PdfListingState::Compatible : PdfListingState::Unsupported;
        }
        pdfValidationCache.remove(key);
        if (!queuedPdfValidation.contains(key) && !activePdfValidations.contains(key)) {
            pdfValidationQueue.enqueue(key);
            queuedPdfValidation.insert(key);
        }
        return PdfListingState::Pending;
    }

    void startNextPdfValidation() {
        const QString converter = pdfConverterPath();
        if (converter.isEmpty()) {
            pdfValidationQueue.clear();
            queuedPdfValidation.clear();
            return;
        }

        while (pdfValidationProcesses.size() < kConcurrentPdfValidations &&
            !pdfValidationQueue.isEmpty()) {
            const QString file = pdfValidationQueue.dequeue();
            queuedPdfValidation.remove(file);
            const QFileInfo source(file);
            if (!source.isFile()) {
                refreshDrawings();
                return;
            }
            const qint64 size = source.size();
            const QDateTime modified = source.lastModified();
            const QString output = QDir::temp().filePath(
                "ipe-library-filter-" + QUuid::createUuid().toString(QUuid::WithoutBraces) + ".ipe");
            auto* process = new QProcess(this);
            pdfValidationProcesses.insert(process);
            activePdfValidations.insert(file);
            process->setProperty("previewOutput", output);
#ifdef Q_OS_WIN
            process->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* args) {
                args->flags |= CREATE_NO_WINDOW;
            });
#endif
            const auto finish = [this, process, file, size, modified, output](bool converted) {
                if (!pdfValidationProcesses.remove(process)) return;
                activePdfValidations.remove(file);
                bool compatible = false;
                int pages = 0;
                if (converted) {
                    const PageCountResult result = countIpePages(output, true);
                    compatible = result.error.isEmpty();
                    pages = result.pages;
                } else {
                    QFile::remove(output);
                }
                const QFileInfo current(file);
                if (current.isFile() && current.size() == size &&
                    current.lastModified() == modified) {
                    pdfValidationCache.insert(pdfCacheKey(file),
                        {size, modified, compatible, pages});
                }
                process->deleteLater();
                refreshDrawingRows();
            };
            connect(process, &QProcess::errorOccurred, this,
                [finish](QProcess::ProcessError error) {
                    if (error == QProcess::FailedToStart) finish(false);
                });
            connect(process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
                this, [finish](int exitCode, QProcess::ExitStatus exitStatus) {
                    finish(exitStatus == QProcess::NormalExit && exitCode == 0);
                });
            QTimer::singleShot(15000, process, [process]() {
                if (process->state() != QProcess::NotRunning) process->kill();
            });
            process->start(converter, {"-xml", file, output});
        }
    }

    void countPagesAsync(const QString& path, bool removeAfter, std::uint64_t version) {
        auto* watcher = new QFutureWatcher<PageCountResult>(this);
        connect(watcher, &QFutureWatcher<PageCountResult>::finished, this,
            [this, watcher, version]() {
            const PageCountResult result = watcher->result();
            watcher->deleteLater();
            if (version != selectionVersion) return;
            if (!drawingUnchanged()) {
                drawingSelectionChanged();
                return;
            }
            if (!result.error.isEmpty()) {
                pageCountFailed("Cannot determine page count: " + result.error);
                return;
            }
            {
                QSignalBlocker blocker(page);
                page->setRange(1, result.pages);
                page->setValue(1);
            }
            pageCount->setText("/ " + QString::number(result.pages));
            pageCountValid = true;
            page->setEnabled(true);
            setInsertionAvailable(true);
            updatePreview();
        });
        watcher->setFuture(QtConcurrent::run([path, removeAfter]() {
            return countIpePages(path, removeAfter);
        }));
    }

    void drawingSelectionChanged() {
        const auto version = ++selectionVersion;
        if (pageCountProcess) {
            QProcess* previous = pageCountProcess;
            pageCountProcess = nullptr;
            previous->kill();
        }
        pageCountValid = false;
        if (!drawingWatcher->files().isEmpty())
            drawingWatcher->removePaths(drawingWatcher->files());
        if (!drawingWatcher->directories().isEmpty())
            drawingWatcher->removePaths(drawingWatcher->directories());
        countedDrawing.clear();
        setInsertionAvailable(false);
        page->setEnabled(false);
        pageCount->setText("/ ?");
        {
            QSignalBlocker blocker(page);
            page->setRange(1, 1);
            page->setValue(1);
        }
        updatePreview();
        if (drawings->selectedItems().isEmpty() || drawings->currentRow() < 0 ||
            !drawings->item(drawings->currentRow(), 0)) return;
        const QString file = drawings->item(drawings->currentRow(), 0)
            ->data(Qt::UserRole).toString();
        countedDrawing = file;
        if (!drawingWatcher->addPath(QFileInfo(file).absolutePath())) {
            pageCountFailed("Cannot monitor the selected drawing's folder for changes.");
            return;
        }
        QFileInfo source(file);
        if (!source.isFile() || !drawingWatcher->addPath(file)) {
            pageCountFailed("Cannot monitor the selected drawing for changes.");
            return;
        }
        countedModified = source.lastModified();
        countedSize = source.size();
        if (QFileInfo(file).suffix().compare("pdf", Qt::CaseInsensitive) != 0) {
            countPagesAsync(file, false, version);
            return;
        }
        const QString converter = pdfConverterPath();
        if (converter.isEmpty()) {
            pageCountFailed("Cannot determine PDF page count: ipetoipe.exe was not found.");
            return;
        }
        const auto cached = pdfValidationCache.constFind(pdfCacheKey(file));
        if (cached != pdfValidationCache.cend() && cached->compatible &&
            cached->size == countedSize && cached->modified == countedModified) {
            {
                QSignalBlocker blocker(page);
                page->setRange(1, cached->pages);
                page->setValue(1);
            }
            pageCount->setText("/ " + QString::number(cached->pages));
            pageCountValid = true;
            page->setEnabled(true);
            setInsertionAvailable(true);
            updatePreview();
            return;
        }
        const QString output = QDir::temp().filePath(
            "ipe-library-pages-" + QUuid::createUuid().toString(QUuid::WithoutBraces) + ".ipe");
        auto* process = new QProcess(this);
        pageCountProcess = process;
        process->setProperty("previewOutput", output);
#ifdef Q_OS_WIN
        process->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* args) {
            args->flags |= CREATE_NO_WINDOW;
        });
#endif
        connect(process, &QProcess::errorOccurred, this,
            [this, process, version, output](QProcess::ProcessError error) {
                if (error != QProcess::FailedToStart) return;
                if (version == selectionVersion) {
                    pageCountProcess = nullptr;
                    pageCountFailed("Cannot start ipetoipe: " + process->errorString());
                }
                QFile::remove(output);
                process->deleteLater();
            });
        connect(process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
            this, [this, process, version, output](int exitCode, QProcess::ExitStatus exitStatus) {
                if (version == selectionVersion) {
                    pageCountProcess = nullptr;
                    if (exitStatus == QProcess::NormalExit && exitCode == 0) {
                        countPagesAsync(output, true, version);
                    } else {
                        pageCountFailed("Cannot determine PDF page count: ipetoipe failed.");
                        QFile::remove(output);
                    }
                } else {
                    QFile::remove(output);
                }
                process->deleteLater();
            });
        QTimer::singleShot(15000, process, [process]() {
            if (process->state() != QProcess::NotRunning) process->kill();
        });
        process->start(converter, {"-xml", file, output});
    }

    void refreshDrawings() {
        updateFavoriteButton();
        drawingCandidates.clear();
        drawingProblems.clear();
        pdfValidationQueue.clear();
        queuedPdfValidation.clear();

        QTreeWidgetItem* selected = folders->currentItem();
        bool allLibraries = selected == nullptr ||
            selected->data(0, Qt::UserRole).isNull();
        bool searchAll = allLibraries || !searchInput->text().isEmpty();
        std::string selectedFolder = searchAll ? "" :
            selected->data(0, Qt::UserRole).toString().toStdString();

        for (const ipe_library::LibraryRoot& library : libraries) {
            if (!std::filesystem::is_directory(std::filesystem::u8path(library.path))) {
                drawingProblems.push_back(
                    library.name + " (" + library.path + "): missing or inaccessible");
                continue;
            }
            if (searchAll) {
                auto files = ipe_library::findDrawings(
                    library.path, library.path, searchInput->text().toStdString(), true);
                for (const std::string& file : files) {
                    drawingCandidates.emplace_back(library, file);
                }
            } else {
                std::filesystem::path libraryPath = std::filesystem::u8path(library.path);
                std::filesystem::path folderPath = std::filesystem::u8path(selectedFolder);
                std::error_code relativeError;
                std::filesystem::path relative = folderPath.lexically_relative(libraryPath);
                bool selectedInsideLibrary =
                    !relative.empty() &&
                    relative.is_relative() &&
                    relative.string().find("..") != 0 &&
                    std::filesystem::is_directory(folderPath, relativeError);
                if (!selectedInsideLibrary) {
                    continue;
                }
                auto files = ipe_library::findDrawings(
                    library.path, selectedFolder, searchInput->text().toStdString(), false);
                for (const std::string& file : files) {
                    drawingCandidates.emplace_back(library, file);
                }
            }
        }

        if (!settingsError.empty()) {
            drawingProblems.insert(drawingProblems.begin(), settingsError);
        }
        if (!rendererConfigError.isEmpty()) {
            drawingProblems.insert(drawingProblems.begin(), rendererConfigError.toStdString());
        }
        if (!renderer.empty() && ipeApplicationPath().isEmpty()) {
            drawingProblems.push_back("Open with IPE is unavailable because ipe.exe was not found.");
        }
        refreshDrawingRows();
    }

    void refreshDrawingRows() {
        QString selectedFile;
        if (!drawings->selectedItems().isEmpty() && drawings->currentRow() >= 0 &&
            drawings->item(drawings->currentRow(), 0)) {
            selectedFile = drawings->item(drawings->currentRow(), 0)
                ->data(Qt::UserRole).toString();
        }
        std::vector<std::pair<ipe_library::LibraryRoot, std::string>> results;
        int pendingPdfValidations = 0;
        const bool pdfConverterMissing = !renderer.empty() && pdfConverterPath().isEmpty();
        for (const auto& [library, file] : drawingCandidates) {
            if (QFileInfo(QString::fromUtf8(file.c_str())).suffix().compare(
                    "pdf", Qt::CaseInsensitive) == 0) {
                const QString path = QString::fromUtf8(file.c_str());
                const PdfListingState state = pdfListingState(path);
                if (state != PdfListingState::Compatible) {
                    if (state == PdfListingState::Pending) ++pendingPdfValidations;
                    continue;
                }
            }
            results.emplace_back(library, file);
        }

        bool selectionRestored = false;
        {
            QSignalBlocker blocker(drawings);
            drawings->clearSelection();
            drawings->setCurrentCell(-1, -1);
            drawings->setRowCount(0);
            for (const auto& [library, file] : results) {
                int row = drawings->rowCount();
                drawings->insertRow(row);
                std::filesystem::path path = std::filesystem::u8path(file);
                QString label = QString::fromUtf8(library.name.c_str()) + " [" +
                    QString::fromUtf8(library.path.c_str()) + "]";
                auto* drawingItem = new QTableWidgetItem(
                    QString::fromUtf8(path.filename().u8string().c_str()));
                drawingItem->setData(Qt::UserRole, QString::fromUtf8(file.c_str()));
                drawings->setItem(row, 0, drawingItem);
                drawings->setItem(row, 1, new QTableWidgetItem(label));
                drawings->setItem(row, 2,
                    new QTableWidgetItem(QString::fromUtf8(path.parent_path().u8string().c_str())));
                if (!selectedFile.isEmpty() &&
                    QString::fromUtf8(file.c_str()) == selectedFile) {
                    drawings->setCurrentCell(row, 0);
                    drawings->selectRow(row);
                    selectionRestored = true;
                }
            }
        }
        if (!selectionRestored) drawingSelectionChanged();
        std::vector<std::string> problems = drawingProblems;
        if (pdfConverterMissing) {
            problems.push_back(
                "PDFs are hidden because ipetoipe.exe was not found beside iperender.exe.");
        }
        QStringList warningLines;
        for (const std::string& problem : problems) {
            warningLines.append(QString::fromUtf8(problem.c_str()));
        }
        warnings->setText(warningLines.join('\n'));
        status->setText(results.size() == 1
            ? "1 drawing."
            : QString::number(static_cast<int>(results.size())) + " drawings.");
        if (pendingPdfValidations > 0 && !pdfConverterMissing) {
            status->setText(status->text() + " Checking PDF compatibility...");
        }
        startNextPdfValidation();
    }

    QUrl createInsertionPacket(const QString& errorTitle) {
        if (drawings->selectedItems().isEmpty() || drawings->currentRow() < 0 ||
            !drawings->item(drawings->currentRow(), 0)) {
            status->setText("Select a drawing first.");
            return {};
        }
        if (!pageCountValid) {
            status->setText("Cannot insert a drawing without a valid page count.");
            return {};
        }
        if (!drawingUnchanged()) {
            drawingSelectionChanged();
            status->setText("The drawing changed; wait for its page count to refresh.");
            return {};
        }
        QString file = drawings->item(drawings->currentRow(), 0)
            ->data(Qt::UserRole).toString();
        try {
            QString local = qEnvironmentVariable("LOCALAPPDATA");
            if (local.isEmpty()) {
                local = std::filesystem::path(settingsFile).parent_path().parent_path().u8string().c_str();
            }
            QString directory = QDir(local).filePath("IpeLibrary/Drops");
            ipe_library::DropPacket packet = ipe_library::createDropPacket(
                file.toStdString(), page->value(), scale->value(), directory.toStdString(),
                matchReference->isChecked()
                    ? ipe_library::DropScaleMode::FitReference
                    : ipe_library::DropScaleMode::Manual);
            return QUrl::fromLocalFile(QString::fromUtf8(packet.pngPath.c_str()));
        } catch (const std::exception& error) {
            QMessageBox::warning(this, errorTitle, QString::fromUtf8(error.what()));
            return {};
        }
    }

    void startDrag() {
        const QUrl packet = createInsertionPacket("Cannot start drag");
        if (packet.isEmpty()) return;
        auto* mime = new QMimeData();
        mime->setUrls({packet});
        auto* dragOperation = new QDrag(drawings);
        dragOperation->setMimeData(mime);
        Qt::DropAction result = dragOperation->exec(Qt::CopyAction);
        status->setText(result == Qt::CopyAction
            ? "Drop sent. In Ipe, move the mouse and click to place."
            : "Drag canceled or the target did not accept the item.");
    }

    void copyToIpe() {
        const QUrl packet = createInsertionPacket("Cannot copy drawing");
        if (packet.isEmpty()) return;
        auto* mime = new QMimeData();
        mime->setUrls({packet});
        // Set before writing: some platforms emit dataChanged synchronously.
        copiedPacket = packet;
        QGuiApplication::clipboard()->setMimeData(mime);
        clipboardChanged();
        updateCopyButton();
        status->setText(copiedPacket.isEmpty()
            ? "Cannot place the drawing on the clipboard."
            : "Copied. In Ipe, press Ctrl+V, move the mouse and click to place.");
    }

    void clipboardChanged() {
        if (copiedPacket.isEmpty()) return;
        const QMimeData* data = QGuiApplication::clipboard()->mimeData();
        if (!data || data->urls() != QList<QUrl>{copiedPacket}) resetCopyState();
    }

    void resetCopyState() {
        if (copiedPacket.isEmpty()) return;
        copiedPacket.clear();
        updateCopyButton();
    }

    void updateCopyButton() {
        const bool copied = !copiedPacket.isEmpty();
        copyButton->setText(copied ? kClipboardToIpeText : kCopyToIpeText);
        copyButton->setProperty("copied", copied);
        copyButton->setStyleSheet(copied ? QString(kCopiedButtonStyle) : QString());
        copyButton->setToolTip(copied
            ? "This drawing page is on the clipboard. In Ipe, press Ctrl+V, then click to place it."
            : "Copy the selected drawing page for pasting into Ipe (Ctrl+C).");
        copyButton->setAccessibleDescription(copyButton->toolTip());
    }

    void openDrawing(const QString& file) {
        if (QFileInfo(file).suffix().compare("pdf", Qt::CaseInsensitive) == 0) {
            openWithPdfViewer(file);
        } else {
            openWithIpeApplication(file);
        }
    }

    QString ipeApplicationPath() const {
        if (!renderer.empty()) {
            const QString executable = QFileInfo(QString::fromUtf8(renderer.c_str()))
                .dir().filePath("ipe.exe");
            if (QFileInfo(executable).isFile()) return executable;
        }
        return QStandardPaths::findExecutable("ipe.exe");
    }

    void openIpeApplication(const QString& file = {}) {
        if (!file.isEmpty() && !QFileInfo(file).isFile()) {
            status->setText("Cannot open drawing: the file no longer exists.");
            return;
        }
        const QString executable = ipeApplicationPath();
        if (executable.isEmpty()) {
            status->setText(file.isEmpty()
                ? "Cannot open IPE: ipe.exe was not found."
                : "Cannot open drawing with IPE: ipe.exe was not found.");
            return;
        }
        QProcess process;
        process.setProgram(executable);
        if (!file.isEmpty()) process.setArguments({file});
        if (!process.startDetached()) {
            status->setText(file.isEmpty()
                ? "Cannot open IPE: " + process.errorString()
                : "Cannot open drawing with IPE: " + process.errorString());
            return;
        }
        status->setText(file.isEmpty()
            ? "Opened IPE."
            : "Opened drawing with IPE.");
    }

    void openWithIpeApplication(const QString& file) {
        openIpeApplication(file);
    }

    void openWithPdfViewer(const QString& file) {
        if (!QFileInfo(file).isFile()) {
            status->setText("Cannot open drawing: the file no longer exists.");
            return;
        }
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(file))) {
            status->setText("Cannot open drawing with the PDF viewer.");
            return;
        }
        status->setText("Opened drawing with the PDF viewer.");
    }

    void openFileLocation(const QString& file) {
        const QFileInfo drawing(file);
        if (!drawing.isFile()) {
            status->setText("Cannot open file location: the file no longer exists.");
            return;
        }
#ifdef Q_OS_WIN
        wchar_t windowsDirectory[MAX_PATH + 1];
        const UINT length = GetWindowsDirectoryW(windowsDirectory, MAX_PATH + 1);
        if (length == 0 || length > MAX_PATH) {
            status->setText("Cannot open file location: the Windows directory was not found.");
            return;
        }
        const QString explorer = QDir(QString::fromWCharArray(windowsDirectory, length))
            .filePath("explorer.exe");
        const QStringList arguments = {
            "/select,", QDir::toNativeSeparators(drawing.absoluteFilePath())
        };
        const bool opened = processStarter
            ? processStarter(explorer, arguments)
            : QProcess::startDetached(explorer, arguments);
#else
        const bool opened = QDesktopServices::openUrl(
            QUrl::fromLocalFile(drawing.absoluteDir().absolutePath()));
#endif
        status->setText(opened ? "Opened file location." : "Cannot open file location.");
    }

    void changeZoom(double factor) {
        if (previewPixmap.isNull()) return;
        if (fitPreview) {
            QSize fitted = previewPixmap.size();
            fitted.scale(previewScroll->viewport()->size(), Qt::KeepAspectRatio);
            previewZoom = static_cast<double>(fitted.width()) / previewPixmap.width();
            minPreviewZoom = previewZoom * 0.1;
            maxPreviewZoom = previewZoom * 10.0;
        }
        previewZoom = std::clamp(previewZoom * factor, minPreviewZoom, maxPreviewZoom);
        fitPreview = false;
        layoutPreview();
    }

    void layoutPreview() {
        if (previewPixmap.isNull()) {
            preview->resize(previewScroll->viewport()->size());
            return;
        }
        QSize available = previewScroll->viewport()->size();
        if (fitPreview) {
            QSize fitted = previewPixmap.size();
            fitted.scale(available, Qt::KeepAspectRatio);
            preview->resize(fitted);
            preview->setPixmap(previewPixmap.scaled(fitted, Qt::KeepAspectRatio,
                Qt::SmoothTransformation));
            return;
        }
        QSize zoomed = previewPixmap.size() * previewZoom;
        preview->resize(zoomed);
        preview->setPixmap(previewPixmap.scaled(zoomed, Qt::KeepAspectRatio,
            Qt::SmoothTransformation));
    }

    void showPreviewMessage(const QString& message) {
        previewPixmap = QPixmap();
        preview->setText(message);
        layoutPreview();
    }

    void updatePreview() {
        ++previewVersion;
        if (previewProcess) {
            QProcess* previous = previewProcess;
            previewProcess = nullptr;
            previous->kill();
        }
        QList<QTableWidgetItem*> selected = drawings->selectedItems();
        if (selected.isEmpty()) {
            showPreviewMessage("Select a drawing to preview.");
            return;
        }
        if (!pageCountValid) {
            showPreviewMessage("Reading page count...");
            return;
        }
        if (!drawingUnchanged()) {
            drawingSelectionChanged();
            return;
        }
        if (renderer.empty()) {
            showPreviewMessage("Preview unavailable. Configure your Ipe installation.");
            return;
        }
        QString file = drawings->item(drawings->currentRow(), 0)
            ->data(Qt::UserRole).toString();
        QString output = QDir::temp().filePath(
            "ipe-library-preview-" + QUuid::createUuid().toString(QUuid::WithoutBraces) + ".png");
        showPreviewMessage("Rendering preview...");
        QProcess* process = new QProcess(this);
        previewProcess = process;
        process->setProperty("previewOutput", output);
#ifdef Q_OS_WIN
        process->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* args) {
            args->flags |= CREATE_NO_WINDOW;
        });
#endif
        std::uint64_t version = previewVersion;
        connect(process, &QProcess::errorOccurred, this,
            [this, process, version, output](QProcess::ProcessError error) {
                if (error == QProcess::FailedToStart) {
                    if (version == previewVersion) {
                        previewProcess = nullptr;
                        showPreviewMessage("Could not start iperender: " + process->errorString());
                    }
                    QFile::remove(output);
                    process->deleteLater();
                }
            });
        connect(process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished),
            this, [this, process, version, output](int exitCode, QProcess::ExitStatus exitStatus) {
                if (version == previewVersion) {
                    previewProcess = nullptr;
                    QPixmap pixmap;
                    if (exitStatus == QProcess::NormalExit && exitCode == 0) {
                        pixmap.load(output);
                    }
                    if (pixmap.isNull()) {
                        showPreviewMessage("Preview failed. Check that the file is an Ipe drawing and the page exists.");
                    } else {
                        previewPixmap = pixmap;
                        preview->setText("");
                        layoutPreview();
                        status->setText("Drag the selected drawing onto Ipe.");
                    }
                }
                QFile::remove(output);
                process->deleteLater();
            });
        process->start(QString::fromUtf8(renderer.c_str()),
            {"-png", "-page", QString::number(page->value()), "-view", "1",
             "-resolution", "72", file, output});
    }
};

QWidget* createLibraryWindow(ProcessStarter processStarter, const QString& configFile) {
    static const bool registered = [] {
        Q_INIT_RESOURCE(branding);
        return true;
    }();
    (void)registered;
    return new PrototypeWindow(std::move(processStarter), configFile);
}
