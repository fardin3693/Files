// Files — Omarchy Linux architecture prototype (narrow shell slice)
// Stack: C++ + Qt6. See docs/OMARCHY-ARCHITECTURE-DECISION.md §7.
// Scope: tabs + omnibar + pinned & read-only Drives sidebar + Details view + status bar.
// Reference: docs/OMARCHY-BASELINE-INVENTORY.md §3, docs/OMARCHY-FS-WIRING-SLICE.md.
//
// SAFETY: starts in an ephemeral 1,000-file QTemporaryDir fixture, routes
// enumeration/watching/rename/trash through files-fs-foundation (`src/fs/`),
// restricts every browsed/renamed/trashed path to that fixture (including an
// isolated XDG_DATA_HOME Trash directory inside the fixture), and removes the
// fixture on normal exit. Do not use this prototype to manage personal files.
// Desktop/Wayland/Omarchy execution is deferred until after the full migration.

#include <QAbstractItemDelegate>
#include <QAbstractItemView>
#include <QApplication>
#include <QByteArray>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileDevice>
#include <QFont>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QMessageBox>
#include <QShortcut>
#include <QStatusBar>
#include <QStringList>
#include <QTabBar>
#include <QTabWidget>
#include <QTableView>
#include <QTemporaryDir>
#include <QVariant>
#include <QVBoxLayout>
#include <QWidget>

#include <unistd.h>

#include "core/fs_entry_model.h"
#include "core/name_order_proxy_model.h"
#include "fs/directory_enumeration.h"
#include "fs/entry_metadata.h"
#include "fs/file_operations.h"
#include "fs/mount_discovery.h"
#include "fs/path_semantics.h"

namespace {

bool createTemporaryFixture(const QString &rootPath, QString *error)
{
    QDir root(rootPath);
    for (const QString &name : {QStringLiteral("Folder A"), QStringLiteral("Folder B")}) {
        if (!root.mkpath(name)) {
            *error = QObject::tr("Could not create fixture folder: %1").arg(name);
            return false;
        }
    }

    // Representative dotfile and broken symlink inside the disposable fixture
    // so C3 (dotfiles + broken symlinks visible and dimmed) holds on launch as
    // well as in automated tests. Both stay strictly inside `rootPath`.
    {
        QFile dotfile(root.filePath(QStringLiteral(".fixture-hidden")));
        if (!dotfile.open(QIODevice::WriteOnly)
            || dotfile.write("hidden fixture note\n") < 0) {
            *error = QObject::tr("Could not create fixture dotfile.");
            return false;
        }
    }
    {
        const QByteArray target = QFile::encodeName(QStringLiteral("missing-fixture-target.txt"));
        const QByteArray linkPath = QFile::encodeName(root.filePath(QStringLiteral("broken-fixture-link")));
        if (::symlink(target.constData(), linkPath.constData()) != 0) {
            *error = QObject::tr("Could not create fixture broken symlink.");
            return false;
        }
    }

    // Different sizes and modification times make the prototype sort controls
    // useful without reading or copying any user files.
    const QDateTime now = QDateTime::currentDateTimeUtc();
    for (int i = 0; i < 1000; ++i) {
        const QString name = QStringLiteral("sample-%1.txt").arg(i, 4, 10, QLatin1Char('0'));
        QFile file(root.filePath(name));
        if (!file.open(QIODevice::WriteOnly)) {
            *error = QObject::tr("Could not create fixture file: %1").arg(file.fileName());
            return false;
        }

        const QByteArray contents((i % 64) * 64, static_cast<char>('a' + (i % 26)));
        if (file.write(contents) != contents.size()) {
            *error = QObject::tr("Could not write fixture file: %1").arg(file.fileName());
            return false;
        }
        // Flush before setting the time: a buffered write reaches the kernel
        // at close(), which would otherwise overwrite the timestamp just set
        // and leave every fixture file with essentially the same mtime.
        if (!file.flush()) {
            *error = QObject::tr("Could not flush fixture file: %1").arg(file.fileName());
            return false;
        }
        if (!file.setFileTime(now.addSecs(-i * 60), QFileDevice::FileModificationTime)) {
            *error = QObject::tr("Could not set fixture timestamp: %1").arg(file.fileName());
            return false;
        }
    }
    return true;
}

class ShellPane final : public QWidget {
    Q_OBJECT
public:
    explicit ShellPane(const QString &sandboxRoot, QWidget *parent = nullptr)
        : QWidget(parent),
          m_sandboxRoot(files::fs::canonicalPath(sandboxRoot))
    {
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);

        m_model = new files::core::FsEntryModel(m_sandboxRoot, this);
        m_proxy = new files::core::NameOrderProxyModel(this);
        m_proxy->setNameProviders(
            [this](const QModelIndex &index) { return m_model->fileName(index); },
            [this](const QModelIndex &index) { return m_model->isDir(index); });
        // Sort keys come from raw EntryMetadata fields, never from localized
        // Size/Date display cells. Directories are pinned to size 0 inside the
        // core (the reference reports FileSizeBytes = 0 for folders).
        m_proxy->setSortKeyProviders(
            [this](const QModelIndex &index) { return m_model->sizeBytes(index); },
            [this](const QModelIndex &index) { return m_model->lastModified(index); });
        m_proxy->setSourceModel(m_model);

        connect(m_model, &files::core::FsEntryModel::renameFailed, this,
                [this](const files::fs::ItemResult &result) {
                    QMessageBox::warning(
                        this, tr("Rename failed"),
                        tr("Could not rename item:\n%1").arg(result.error.message));
                });

        connect(m_model, &files::core::FsEntryModel::watchErrorOccurred, this,
                [this](const files::fs::WatchError &error) {
                    statusMessage(tr("Directory watch warning: %1").arg(error.message));
                });

        m_view = new QTableView(this);
        m_view->setAccessibleName(tr("Folder contents"));
        m_view->setModel(m_proxy);
        m_view->setSortingEnabled(true);
        m_view->setSelectionBehavior(QAbstractItemView::SelectRows);
        m_view->setSelectionMode(QAbstractItemView::ExtendedSelection);
        m_view->setEditTriggers(QAbstractItemView::EditKeyPressed);
        m_view->setAlternatingRowColors(true);
        m_view->setColumnHidden(0, false); // Name
        m_view->setColumnHidden(1, false); // Size
        m_view->setColumnHidden(2, false); // Type
        m_view->setColumnHidden(3, false); // Date modified
        m_view->horizontalHeader()->setStretchLastSection(true);
        m_view->setColumnWidth(0, 420);
        m_view->setColumnWidth(1, 100);
        m_view->setColumnWidth(2, 150);
        m_view->setColumnWidth(3, 190);
        m_view->sortByColumn(0, Qt::AscendingOrder);

        connect(m_view, &QAbstractItemView::activated, this, [this](const QModelIndex &index) {
            activate(index);
        });
        connect(m_view->itemDelegate(), &QAbstractItemDelegate::closeEditor, this,
                [this](QWidget *, QAbstractItemDelegate::EndEditHint) {
                    m_model->cancelRename();
                });

        auto *deleteShortcut = new QShortcut(QKeySequence(Qt::Key_Delete), m_view);
        deleteShortcut->setContext(Qt::WidgetWithChildrenShortcut);
        connect(deleteShortcut, &QShortcut::activated, this, &ShellPane::deleteSelected);

        auto *renameShortcut = new QShortcut(QKeySequence(Qt::Key_F2), m_view);
        renameShortcut->setContext(Qt::WidgetWithChildrenShortcut);
        connect(renameShortcut, &QShortcut::activated, this, &ShellPane::renameSelected);

        auto *parentShortcut = new QShortcut(QKeySequence(QStringLiteral("Alt+Up")), m_view);
        parentShortcut->setContext(Qt::WidgetWithChildrenShortcut);
        connect(parentShortcut, &QShortcut::activated, this, &ShellPane::navigateToParent);

        layout->addWidget(m_view);
        navigateTo(m_sandboxRoot);
    }

    QString currentPath() const
    {
        const QString path = m_model->rootPath();
        return path.isEmpty() ? m_sandboxRoot : path;
    }

    bool navigateTo(const QString &path)
    {
        if (path.isEmpty() || !files::fs::isDirectoryPath(path)) {
            QMessageBox::warning(this, tr("Cannot navigate"), tr("Folder not found:\n%1").arg(path));
            return false;
        }
        if (!m_model->isWithinSandbox(path)) {
            QMessageBox::warning(this, tr("Prototype sandbox"),
                                 tr("Navigation is limited to the temporary test fixture."));
            return false;
        }

        files::fs::DirectoryError dirError;
        if (!m_model->setRootPath(path, &dirError)) {
            QMessageBox::warning(this, tr("Cannot open folder"),
                                 tr("Could not list folder:\n%1\n\n%2")
                                     .arg(path, dirError.message));
            return false;
        }

        emit navigated(m_model->rootPath());
        return true;
    }

signals:
    void navigated(const QString &path);
    void temporaryMessage(const QString &message);

private:
    void activate(const QModelIndex &proxyIndex)
    {
        const QModelIndex index = toSource(proxyIndex);
        if (m_model->isDir(index)) {
            navigateTo(m_model->filePath(index));
            return;
        }
        if (m_model->isBrokenLink(index)) {
            statusMessage(tr("Broken symbolic link target does not exist."));
            return;
        }
        statusMessage(tr("Opening files is outside this prototype's scope."));
    }

    void renameSelected()
    {
        const QModelIndex current = m_view->currentIndex();
        if (!current.isValid())
            return;

        const QModelIndex nameIndex = current.siblingAtColumn(0);
        if (!m_model->armRename(toSource(nameIndex))) {
            QMessageBox::warning(this, tr("Rename unavailable"),
                                 tr("Only items in the temporary test fixture can be renamed."));
            return;
        }
        m_view->setCurrentIndex(nameIndex);
        m_view->edit(nameIndex);
    }

    void deleteSelected()
    {
        const QModelIndexList rows = m_view->selectionModel()->selectedRows(0);
        if (rows.isEmpty())
            return;

        const int answer = QMessageBox::question(
            this, tr("Move to trash?"),
            tr("Move %n fixture item(s) to the sandbox trash?", nullptr, rows.size()),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes)
            return;

        QStringList selectedPaths;
        selectedPaths.reserve(rows.size());
        for (const QModelIndex &proxyIndex : rows)
            selectedPaths.append(m_model->filePath(toSource(proxyIndex)));

        files::fs::OperationOptions opOptions;
        opOptions.sandboxRoot = m_sandboxRoot;
        const files::fs::OperationResult result =
            files::fs::trashItems(selectedPaths, opOptions);

        if (result.anyFailed()) {
            QString firstFailedPath;
            QString firstFailedReason;
            for (const files::fs::ItemResult &item : result.items) {
                if (!item.succeeded()) {
                    firstFailedPath = item.sourcePath;
                    firstFailedReason = item.error.message;
                    break;
                }
            }
            QMessageBox::warning(
                this, tr("Trash unavailable"),
                tr("Could not move %n item(s) to the trash. No permanent-delete fallback was used.\n\nFirst item:\n%1\n(%2)",
                   nullptr, result.failedCount + result.conflictCount)
                    .arg(firstFailedPath, firstFailedReason));
        }
    }

    void navigateToParent()
    {
        const QString current = currentPath();
        if (files::fs::samePath(current, m_sandboxRoot))
            return;
        navigateTo(files::fs::parentPath(current));
    }

    void statusMessage(const QString &message)
    {
        emit temporaryMessage(message);
    }

    QModelIndex toSource(const QModelIndex &proxyIndex) const
    {
        return m_proxy->mapToSource(proxyIndex);
    }

    QString m_sandboxRoot;
    files::core::FsEntryModel *m_model = nullptr;
    files::core::NameOrderProxyModel *m_proxy = nullptr;
    QTableView *m_view = nullptr;
};

class MainWindow final : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(const QString &fixtureRoot)
        : m_fixtureRoot(files::fs::canonicalPath(fixtureRoot))
    {
        setWindowTitle(tr("Files — prototype"));
        setAccessibleName(tr("Files prototype window"));
        resize(1280, 800);

        auto *central = new QWidget(this);
        auto *root = new QVBoxLayout(central);
        root->setContentsMargins(0, 0, 0, 0);
        root->setSpacing(0);

        // Prototype omnibar: a single path field, Enter navigates within fixture.
        m_omnibar = new QLineEdit(this);
        m_omnibar->setAccessibleName(tr("Location"));
        m_omnibar->setPlaceholderText(tr("Enter a folder path in the test fixture"));
        connect(m_omnibar, &QLineEdit::returnPressed, this, [this] {
            if (ShellPane *pane = activePane()) {
                if (!pane->navigateTo(m_omnibar->text()))
                    m_omnibar->setText(pane->currentPath());
            }
        });
        root->addWidget(m_omnibar);

        auto *body = new QHBoxLayout();
        body->setContentsMargins(0, 0, 0, 0);
        body->setSpacing(0);

        auto *sidebarPane = new QWidget(this);
        sidebarPane->setMaximumWidth(260);
        sidebarPane->setMinimumWidth(190);
        auto *sidebarLayout = new QVBoxLayout(sidebarPane);
        sidebarLayout->setContentsMargins(6, 6, 6, 6);
        sidebarLayout->setSpacing(4);

        auto *pinnedLabel = new QLabel(tr("Pinned"), sidebarPane);
        QFont sectionFont = pinnedLabel->font();
        sectionFont.setBold(true);
        pinnedLabel->setFont(sectionFont);
        sidebarLayout->addWidget(pinnedLabel);

        m_sidebar = new QListWidget(sidebarPane);
        m_sidebar->setAccessibleName(tr("Pinned test folders"));
        addPinnedLocation(tr("Fixture root"), m_fixtureRoot);
        addPinnedLocation(tr("Folder A"), files::fs::joinPath(m_fixtureRoot, QStringLiteral("Folder A")));
        addPinnedLocation(tr("Folder B"), files::fs::joinPath(m_fixtureRoot, QStringLiteral("Folder B")));
        m_sidebar->setCurrentRow(0);
        connect(m_sidebar, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
            if (ShellPane *pane = activePane())
                pane->navigateTo(item->data(Qt::UserRole).toString());
        });
        sidebarLayout->addWidget(m_sidebar, 1);

        auto *drivesLabel = new QLabel(tr("Drives (read-only)"), sidebarPane);
        drivesLabel->setFont(sectionFont);
        sidebarLayout->addWidget(drivesLabel);

        m_drivesList = new QListWidget(sidebarPane);
        m_drivesList->setAccessibleName(tr("Discovered drives"));
        m_drivesList->setSelectionMode(QAbstractItemView::SingleSelection);
        populateDrivesSidebar();
        connect(m_drivesList, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
            const QString mountPoint = item->data(Qt::UserRole).toString();
            if (!mountPoint.isEmpty()) {
                statusBar()->showMessage(
                    tr("Read-only Drives preview (%1): prototype navigation stays inside the temporary fixture.")
                        .arg(mountPoint),
                    5000);
            }
        });
        sidebarLayout->addWidget(m_drivesList, 1);

        body->addWidget(sidebarPane);

        m_tabs = new QTabWidget(this);
        m_tabs->setAccessibleName(tr("Open folders"));
        m_tabs->setTabsClosable(true);
        m_tabs->setMovable(true);
        connect(m_tabs, &QTabWidget::tabCloseRequested, this, &MainWindow::closeTab);
        connect(m_tabs, &QTabWidget::currentChanged, this, [this](int) { syncLocation(); });
        body->addWidget(m_tabs, 1);
        root->addLayout(body, 1);

        setCentralWidget(central);
        statusBar()->showMessage(tr("Temporary fixture ready — 1,000 files"));

        auto *newTabShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+T")), this);
        connect(newTabShortcut, &QShortcut::activated, this, [this] {
            const ShellPane *pane = activePane();
            addTab(pane ? pane->currentPath() : m_fixtureRoot);
        });

        auto *closeTabShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+W")), this);
        connect(closeTabShortcut, &QShortcut::activated, this, [this] {
            closeTab(m_tabs->currentIndex());
        });

        auto *locationShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+L")), this);
        connect(locationShortcut, &QShortcut::activated, this, [this] {
            m_omnibar->setFocus();
            m_omnibar->selectAll();
        });

        for (int number = 1; number <= 9; ++number) {
            auto *shortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+%1").arg(number)), this);
            connect(shortcut, &QShortcut::activated, this, [this, number] {
                if (number <= m_tabs->count())
                    m_tabs->setCurrentIndex(number - 1);
            });
        }

        addTab(m_fixtureRoot);
    }

private:
    void addPinnedLocation(const QString &label, const QString &path)
    {
        auto *item = new QListWidgetItem(label, m_sidebar);
        item->setData(Qt::UserRole, path);
    }

    void populateDrivesSidebar()
    {
        m_drivesList->clear();
        const files::fs::MountListing listing = files::fs::discoverMounts();
        if (listing.failed()) {
            auto *errItem = new QListWidgetItem(
                tr("Drives unavailable: %1").arg(listing.cause.message), m_drivesList);
            errItem->setFlags(Qt::ItemIsEnabled);
            return;
        }
        if (listing.isEmpty()) {
            auto *emptyItem = new QListWidgetItem(tr("No user-facing drives found"), m_drivesList);
            emptyItem->setFlags(Qt::ItemIsEnabled);
            return;
        }
        for (const files::fs::MountInfo &mount : listing.mounts) {
            auto *item = new QListWidgetItem(files::core::formatDriveSummary(mount), m_drivesList);
            item->setData(Qt::UserRole, mount.mountPoint);
            item->setToolTip(QStringLiteral("%1 (%2)").arg(mount.mountPoint, mount.mountSource));
        }
    }

    ShellPane *activePane() const
    {
        return qobject_cast<ShellPane *>(m_tabs->currentWidget());
    }

    void addTab(const QString &path)
    {
        auto *pane = new ShellPane(m_fixtureRoot, this);
        connect(pane, &ShellPane::navigated, this, [this, pane](const QString &newPath) {
            const int index = m_tabs->indexOf(pane);
            if (index >= 0) {
                const QString label = files::fs::samePath(newPath, m_fixtureRoot)
                    ? tr("Fixture")
                    : files::fs::baseName(newPath);
                m_tabs->setTabText(index, label.isEmpty() ? tr("Fixture") : label);
            }
            if (pane == activePane()) {
                m_omnibar->setText(newPath);
                statusBar()->showMessage(newPath);
            }
        });
        connect(pane, &ShellPane::temporaryMessage, this, [this](const QString &message) {
            statusBar()->showMessage(message, 5000);
        });

        const int index = m_tabs->addTab(pane, tr("Fixture"));
        m_tabs->setCurrentIndex(index);
        pane->navigateTo(path);
    }

    void closeTab(int index)
    {
        if (index < 0 || index >= m_tabs->count())
            return;
        QWidget *page = m_tabs->widget(index);
        m_tabs->removeTab(index);
        page->deleteLater();
        if (m_tabs->count() == 0)
            close();
    }

    void syncLocation()
    {
        if (ShellPane *pane = activePane()) {
            m_omnibar->setText(pane->currentPath());
            statusBar()->showMessage(pane->currentPath());
        }
    }

    QString m_fixtureRoot;
    QLineEdit *m_omnibar = nullptr;
    QListWidget *m_sidebar = nullptr;
    QListWidget *m_drivesList = nullptr;
    QTabWidget *m_tabs = nullptr;
};

} // namespace

int main(int argc, char *argv[])
{
    QTemporaryDir fixture(QDir::tempPath() + QStringLiteral("/files-linux-prototype-XXXXXX"));
    if (!fixture.isValid()) {
        QApplication app(argc, argv);
        QMessageBox::critical(nullptr, QObject::tr("Fixture error"),
                              QObject::tr("Could not create a temporary test fixture."));
        return 1;
    }

    // Isolate freedesktop Trash inside a sibling disposable QTemporaryDir on the
    // same filesystem BEFORE QApplication initializes QStandardPaths so Delete
    // in the prototype never touches the user's real ~/.local/share/Trash AND
    // never adds a `.xdg-data` folder into the listed fixture root.
    QTemporaryDir trashHome(QDir::tempPath() + QStringLiteral("/files-linux-trash-XXXXXX"));
    if (trashHome.isValid())
        qputenv("XDG_DATA_HOME", QFile::encodeName(trashHome.path()));

    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("Files Prototype"));
    app.setApplicationDisplayName(QStringLiteral("Files — prototype"));
    app.setOrganizationName(QStringLiteral("Files"));

    QString fixtureError;
    if (!createTemporaryFixture(fixture.path(), &fixtureError)) {
        QMessageBox::critical(nullptr, QObject::tr("Fixture error"), fixtureError);
        return 1;
    }

    MainWindow window(fixture.path());
    window.show();
    return app.exec();
}

#include "main.moc"
