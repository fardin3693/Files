// Files — Omarchy Linux architecture prototype (narrow shell slice)
// Stack: C++ + Qt6. See docs/OMARCHY-ARCHITECTURE-DECISION.md §7.
// Scope: tabs + omnibar + pinned sidebar + Details view + status bar.
// Reference: docs/OMARCHY-BASELINE-INVENTORY.md §3.
//
// SAFETY: starts in an ephemeral 1,000-file QTemporaryDir fixture, restricts
// navigation/rename/trash operations to that fixture, and removes the fixture
// on normal exit. Do not use this prototype to manage personal files.
// Build/run must be verified by the user on Omarchy/Wayland; this sandbox has
// no Qt6, CMake, Hyprland, or Wayland session.

#include <QAbstractItemDelegate>
#include <QAbstractItemView>
#include <QApplication>
#include <QByteArray>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileDevice>
#include <QFileInfo>
#include <QFileSystemModel>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QKeySequence>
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

#include "core/name_order_proxy_model.h"

namespace {

// Name, Size, and Date modified sorting go through the reference-derived
// batch ordering instead of Qt's own comparator; the Type column keeps Qt's
// file-system-model sorting.

bool createTemporaryFixture(const QString &rootPath, QString *error)
{
    QDir root(rootPath);
    for (const QString &name : {QStringLiteral("Folder A"), QStringLiteral("Folder B")}) {
        if (!root.mkpath(name)) {
            *error = QObject::tr("Could not create fixture folder: %1").arg(name);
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

class SafeFileSystemModel final : public QFileSystemModel {
public:
    explicit SafeFileSystemModel(const QString &sandboxRoot, QObject *parent = nullptr)
        : QFileSystemModel(parent),
          m_sandboxRoot(QFileInfo(sandboxRoot).canonicalFilePath())
    {
        // Editing is granted only for the single row explicitly armed by F2.
        setReadOnly(false);
    }

    Qt::ItemFlags flags(const QModelIndex &index) const override
    {
        Qt::ItemFlags itemFlags = QFileSystemModel::flags(index);
        itemFlags &= ~Qt::ItemIsEditable;
        if (index.isValid() && filePath(index) == m_renameCandidate)
            itemFlags |= Qt::ItemIsEditable;
        return itemFlags;
    }

    bool setData(const QModelIndex &index, const QVariant &value, int role = Qt::EditRole) override
    {
        if (role != Qt::EditRole)
            return QFileSystemModel::setData(index, value, role);

        const QString path = filePath(index);
        if (path.isEmpty() || path != m_renameCandidate || !isWithinSandbox(path)) {
            m_renameCandidate.clear();
            return false;
        }

        const bool renamed = QFileSystemModel::setData(index, value, role);
        m_renameCandidate.clear();
        return renamed;
    }

    bool isWithinSandbox(const QString &path) const
    {
        if (m_sandboxRoot.isEmpty())
            return false;

        const QString canonicalPath = QFileInfo(path).canonicalFilePath();
        if (canonicalPath.isEmpty())
            return false;
        if (canonicalPath == m_sandboxRoot)
            return true;

        const QString rootPrefix = m_sandboxRoot.endsWith(QDir::separator())
            ? m_sandboxRoot
            : m_sandboxRoot + QDir::separator();
        return canonicalPath.startsWith(rootPrefix);
    }

    bool armRename(const QModelIndex &index)
    {
        const QString path = filePath(index);
        if (path.isEmpty() || !isWithinSandbox(path))
            return false;
        m_renameCandidate = path;
        return true;
    }

    void cancelRename() { m_renameCandidate.clear(); }
    QString sandboxRoot() const { return m_sandboxRoot; }

private:
    QString m_sandboxRoot;
    QString m_renameCandidate;
};

class ShellPane final : public QWidget {
    Q_OBJECT
public:
    explicit ShellPane(const QString &sandboxRoot, QWidget *parent = nullptr)
        : QWidget(parent),
          m_sandboxRoot(QFileInfo(sandboxRoot).canonicalFilePath())
    {
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);

        m_model = new SafeFileSystemModel(m_sandboxRoot, this);
        m_proxy = new files::core::NameOrderProxyModel(this);
        m_proxy->setNameProviders(
            [this](const QModelIndex &index) { return m_model->fileName(index); },
            [this](const QModelIndex &index) { return m_model->isDir(index); });
        // Sort keys come from raw file properties, never from the localized
        // Size/Date display cells. Directories are pinned to size 0 inside the
        // core (the reference reports FileSizeBytes = 0 for folders), so the
        // size provider is only consulted for file entries.
        m_proxy->setSortKeyProviders(
            [this](const QModelIndex &index) { return m_model->fileInfo(index).size(); },
            [this](const QModelIndex &index) { return m_model->lastModified(index); });
        m_proxy->setSourceModel(m_model);

        // QFileSystemModel's rename keeps the node where it is, emits only
        // fileRenamed, and its own sort() returns early when the column and
        // order are unchanged, so the view must trigger the re-rank itself.
        // A rename also changes the name tie-break used by Size/Date sorting.
        connect(m_model, &QFileSystemModel::fileRenamed, m_proxy,
                &files::core::NameOrderProxyModel::handleNamesChanged);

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
        const QModelIndex rootIndex = m_view->rootIndex();
        const QString path = rootIndex.isValid() ? m_model->filePath(toSource(rootIndex)) : QString();
        return path.isEmpty() ? m_sandboxRoot : path;
    }

    bool navigateTo(const QString &path)
    {
        const QFileInfo info(path);
        const QString canonicalPath = info.canonicalFilePath();
        if (!info.exists() || !info.isDir()) {
            QMessageBox::warning(this, tr("Cannot navigate"), tr("Folder not found:\n%1").arg(path));
            return false;
        }
        if (!m_model->isWithinSandbox(canonicalPath)) {
            QMessageBox::warning(this, tr("Prototype sandbox"),
                                 tr("Navigation is limited to the temporary test fixture."));
            return false;
        }

        const QModelIndex sourceRoot = m_model->setRootPath(canonicalPath);
        // The view always speaks proxy indexes, including for its root item.
        m_view->setRootIndex(toProxy(sourceRoot));
        emit navigated(canonicalPath);
        return true;
    }

signals:
    void navigated(const QString &path);

private:
    void activate(const QModelIndex &proxyIndex)
    {
        const QModelIndex index = toSource(proxyIndex);
        if (m_model->isDir(index)) {
            navigateTo(m_model->filePath(index));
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
        // armRename and edit both take indexes from the view's model, so the
        // model checks the name it will actually write to.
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
            tr("Move %n fixture item(s) to the system trash?", nullptr, rows.size()),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes)
            return;

        QStringList failures;
        for (const QModelIndex &proxyIndex : rows) {
            const QModelIndex index = toSource(proxyIndex);
            const QString path = m_model->filePath(index);
            QString pathInTrash;
            if (!m_model->isWithinSandbox(path) || !QFile::moveToTrash(path, &pathInTrash))
                failures.append(path);
        }
        if (!failures.isEmpty()) {
            QMessageBox::warning(
                this, tr("Trash unavailable"),
                tr("Could not move %n item(s) to the system trash. No permanent-delete fallback was used.\n\nFirst item:\n%1",
                   nullptr, failures.size()).arg(failures.constFirst()));
        }
    }

    void navigateToParent()
    {
        const QString current = currentPath();
        if (current == m_sandboxRoot)
            return;
        navigateTo(QFileInfo(current).absolutePath());
    }

    void statusMessage(const QString &message)
    {
        emit temporaryMessage(message);
    }

signals:
    void temporaryMessage(const QString &message);

private:
    // Every view-facing index is a proxy index; every model call takes a source
    // index. These two helpers are the only crossing points, so navigation,
    // rename, and trash cannot accidentally use one where the other is needed.
    QModelIndex toSource(const QModelIndex &proxyIndex) const
    {
        return m_proxy->mapToSource(proxyIndex);
    }

    QModelIndex toProxy(const QModelIndex &sourceIndex) const
    {
        return m_proxy->mapFromSource(sourceIndex);
    }

    QString m_sandboxRoot;
    SafeFileSystemModel *m_model = nullptr;
    files::core::NameOrderProxyModel *m_proxy = nullptr;
    QTableView *m_view = nullptr;
};

class MainWindow final : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(const QString &fixtureRoot)
        : m_fixtureRoot(QFileInfo(fixtureRoot).canonicalFilePath())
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

        m_sidebar = new QListWidget(this);
        m_sidebar->setAccessibleName(tr("Pinned test folders"));
        m_sidebar->setMaximumWidth(220);
        m_sidebar->setMinimumWidth(180);
        addPinnedLocation(tr("Fixture root"), m_fixtureRoot);
        addPinnedLocation(tr("Folder A"), QDir(m_fixtureRoot).filePath(QStringLiteral("Folder A")));
        addPinnedLocation(tr("Folder B"), QDir(m_fixtureRoot).filePath(QStringLiteral("Folder B")));
        m_sidebar->setCurrentRow(0);
        connect(m_sidebar, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
            if (ShellPane *pane = activePane())
                pane->navigateTo(item->data(Qt::UserRole).toString());
        });
        body->addWidget(m_sidebar);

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
                const QString label = QFileInfo(newPath).fileName();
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
    QTabWidget *m_tabs = nullptr;
};

} // namespace

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("Files Prototype"));
    app.setApplicationDisplayName(QStringLiteral("Files — prototype"));
    app.setOrganizationName(QStringLiteral("Files"));

    QTemporaryDir fixture(QDir::tempPath() + QStringLiteral("/files-linux-prototype-XXXXXX"));
    if (!fixture.isValid()) {
        QMessageBox::critical(nullptr, QObject::tr("Fixture error"),
                              QObject::tr("Could not create a temporary test fixture."));
        return 1;
    }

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
