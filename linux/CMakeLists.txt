# Files — Omarchy Linux architecture prototype (narrow shell slice)
# Stack: C++ + Qt6 (user decision: docs/OMARCHY-ARCHITECTURE-DECISION.md)
# Scope: tabs + omnibar + pinned sidebar + Details view + status bar.
# Not the full migration. See linux/README.md.
cmake_minimum_required(VERSION 3.16)
project(FilesLinuxPrototype VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

# QFile::moveToTrash is available from Qt 6.3. If the platform trash backend
# is unavailable at runtime, the app reports failure and never deletes instead.
find_package(Qt6 6.3 REQUIRED COMPONENTS Widgets)
# libarchive is used for ZIP parsing/writing rather than Qt private APIs or
# custom DEFLATE code. It exposes a public C API; review distribution and
# per-file licensing notices when packaging.
find_package(LibArchive 3.4 REQUIRED)
find_package(ZLIB REQUIRED)
if(NOT TARGET LibArchive::LibArchive)
    add_library(LibArchive::LibArchive UNKNOWN IMPORTED)
    set_target_properties(LibArchive::LibArchive PROPERTIES
        IMPORTED_LOCATION "${LibArchive_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${LibArchive_INCLUDE_DIRS}")
endif()

# Every target builds with the full warning set; the acceptance bar for this
# project is "configures and builds with -Wall -Wextra -Wpedantic and no
# warnings".
function(files_enable_warnings target)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endfunction()

# Name/Size/Date ordering core. It depends on Qt Core (and QtGui for
# QFileSystemModel in the tests) and is shared by the prototype and the
# focused tests, so the view and the tests exercise the same code.
add_library(files-name-sort-core STATIC
    src/core/name_comparison.cpp
    src/core/name_order_proxy_model.cpp
    # item_classification.h (the reference grouping predicate) is header-only.
)
target_link_libraries(files-name-sort-core PUBLIC Qt6::Core)
target_include_directories(files-name-sort-core PUBLIC src/core src)
files_enable_warnings(files-name-sort-core)

# Module 4 filesystem foundation: Linux path semantics, entry metadata,
# directory enumeration, safe file operations, inotify-based directory
# watching, and mount/volume discovery. Qt Core only (QFileInfo/QDir/QUrl/
# QSocketNotifier/QTimer plus POSIX inotify/statvfs), so the tests run headless
# with QCoreApplication and never need Gui.
add_library(files-fs-foundation STATIC
    src/fs/path_semantics.cpp
    src/fs/entry_metadata.cpp
    src/fs/directory_enumeration.cpp
    src/fs/file_operations.cpp
    src/fs/directory_watcher.cpp
    src/fs/mount_discovery.cpp
)
target_link_libraries(files-fs-foundation PUBLIC Qt6::Core)
target_include_directories(files-fs-foundation PUBLIC src/fs)
files_enable_warnings(files-fs-foundation)

# Module 4, slice 4 shell-model adapter: EntryMetadata + DirectoryWatcher table
# model and read-only Drives formatting, wired to NameOrderProxyModel in the
# prototype shell and headless offscreen tests.
add_library(files-shell-model STATIC
    src/core/fs_entry_model.cpp
)
target_link_libraries(files-shell-model PUBLIC Qt6::Widgets files-name-sort-core files-fs-foundation)
target_include_directories(files-shell-model PUBLIC src/core src/fs)
files_enable_warnings(files-shell-model)

# Module 5 settings core: injectable XDG roots, raw-preserving JSON tokens,
# the locked/atomic/recoverable SettingsStore, and typed preference adapters.
# Qt Core plus POSIX open/fsync/rename/xattr; tests use disposable roots and
# injected hooks. Headers are included as "settings/<name>.h" from src/.
add_library(files-settings-core STATIC
    src/settings/settings_roots.cpp
    src/settings/flat_json.cpp
    src/settings/raw_json_values.cpp
    src/settings/settings_store.cpp
    src/settings/preference_adapters.cpp
    src/settings/settings_archive.cpp
    src/settings/settings_archive_import.cpp
)
target_link_libraries(files-settings-core PUBLIC Qt6::Core LibArchive::LibArchive ZLIB::ZLIB)
target_include_directories(files-settings-core PUBLIC src)
files_enable_warnings(files-settings-core)

# Module 6, slices 1-3: headless desktop-integration capability detection.
# Slice 1 probes xdg-mime/gio against caller-injected executable search paths
# (never runs them) and resolves default handlers from caller-injected synthetic
# mimeapps.list files and desktop-entry roots. Slice 2 inspects injected Trash
# layouts. Slice 3 inspects an injected thumbnail cache root and reports supplied
# service facts without decoding, generating, or writing anything. None of these
# touches $HOME, XDG_*, a live D-Bus service, or the host desktop configuration.
# Qt Core only.
add_library(files-desktop-integrations STATIC
    src/integrations/mime_open_with.cpp
    src/integrations/trash_capability.cpp
    src/integrations/thumbnail_capability.cpp
)
target_link_libraries(files-desktop-integrations PUBLIC Qt6::Core)
target_include_directories(files-desktop-integrations PUBLIC src/integrations)
files_enable_warnings(files-desktop-integrations)

add_executable(files-linux-prototype
    src/main.cpp
)

target_link_libraries(files-linux-prototype PRIVATE Qt6::Widgets files-shell-model)
target_include_directories(files-linux-prototype PRIVATE src)
files_enable_warnings(files-linux-prototype)

# Leave QT_QPA_PLATFORM unset by default so Qt selects the active session.
# The README's test command explicitly selects Wayland to verify native use.

include(CTest)
if(BUILD_TESTING)
    # Pure standard-library test: needs no Qt at all.
    add_executable(deterministic-order-test tests/deterministic_order_test.cpp)
    files_enable_warnings(deterministic-order-test)
    add_test(NAME deterministic-order COMMAND deterministic-order-test)

    # Filesystem foundation (Module 4, slice 1). Fixture-only: every fixture
    # lives in a QTemporaryDir created and removed per test. Skip-with-note is
    # implemented inside the test for the cases that need a non-root user.
    add_executable(fs-foundation-test tests/fs_foundation_test.cpp)
    target_link_libraries(fs-foundation-test PRIVATE files-fs-foundation)
    target_include_directories(fs-foundation-test PRIVATE tests)
    files_enable_warnings(fs-foundation-test)
    add_test(NAME fs-foundation COMMAND fs-foundation-test)

    # Safe file operations (Module 4, slice 2): copy, move/rename (including
    # EXDEV fallback), trash vs permanent delete, conflict policies, between-item
    # cancellation, partial-failure accounting, and sandbox containment guards.
    # Headless QCoreApplication; disposable QTemporaryDir fixtures only.
    add_executable(fs-operations-test tests/fs_operations_test.cpp)
    target_link_libraries(fs-operations-test PRIVATE files-fs-foundation)
    target_include_directories(fs-operations-test PRIVATE tests)
    files_enable_warnings(fs-operations-test)
    add_test(NAME fs-operations COMMAND fs-operations-test)

    # Directory watching (Module 4, slice 3a): inotify create/modify/delete/
    # attrib, cookie-paired renames, move-in/out, burst coalescing and batching,
    # watched-directory invalidation, IN_Q_OVERFLOW -> rescanRequired, watch-add
    # error taxonomy, and teardown. Headless QCoreApplication on disposable
    # QTemporaryDir fixtures only.
    add_executable(fs-watcher-test tests/fs_watcher_test.cpp)
    target_link_libraries(fs-watcher-test PRIVATE files-fs-foundation)
    target_include_directories(fs-watcher-test PRIVATE tests)
    files_enable_warnings(fs-watcher-test)
    add_test(NAME fs-watcher COMMAND fs-watcher-test)

    # Mount/volume discovery (Module 4, slice 3b): /proc/self/mountinfo parsing,
    # classification and filtering, bind/subvolume identity, and statvfs(3)
    # capacity. Synthetic mountinfo fixtures plus one read-only live smoke check.
    add_executable(fs-mounts-test tests/fs_mounts_test.cpp)
    target_link_libraries(fs-mounts-test PRIVATE files-fs-foundation)
    target_include_directories(fs-mounts-test PRIVATE tests)
    files_enable_warnings(fs-mounts-test)
    add_test(NAME fs-mounts COMMAND fs-mounts-test)

    add_executable(name-comparison-test tests/name_comparison_test.cpp)
    target_link_libraries(name-comparison-test PRIVATE files-name-sort-core)
    files_enable_warnings(name-comparison-test)
    add_test(NAME name-comparison COMMAND name-comparison-test)

    # Batch-rank proxy behavior: ordering, async updates, and index mapping.
    # It uses QCoreApplication and an in-memory model, so it runs without a
    # display and never touches real files.
    add_executable(name-order-proxy-test tests/name_order_proxy_test.cpp)
    target_link_libraries(name-order-proxy-test PRIVATE files-name-sort-core)
    target_include_directories(name-order-proxy-test PRIVATE tests)
    files_enable_warnings(name-order-proxy-test)
    add_test(NAME name-order-proxy COMMAND name-order-proxy-test)

    # Sort parity for the non-name columns plus the classification predicate.
    # QCoreApplication + in-memory models, with one real QFileSystemModel on
    # a disposable QTemporaryDir (QFileSystemModel lives in QtGui; no display
    # is needed for these paths).
    add_executable(sort-parity-test tests/sort_parity_test.cpp)
    target_link_libraries(sort-parity-test PRIVATE files-name-sort-core Qt6::Gui)
    target_include_directories(sort-parity-test PRIVATE tests)
    files_enable_warnings(sort-parity-test)
    add_test(NAME sort-parity COMMAND sort-parity-test)

    # Widget-level end-to-end: QFileSystemModel + proxy + QTableView driven
    # through the header, headless on the offscreen platform with a
    # disposable temporary tree.
    add_executable(sort-parity-view-test
        tests/sort_parity_view_test.cpp
        tests/offscreen_platform_plugin.cpp
    )
    target_link_libraries(sort-parity-view-test PRIVATE files-name-sort-core Qt6::Widgets)
    target_include_directories(sort-parity-view-test PRIVATE tests)
    files_enable_warnings(sort-parity-view-test)
    add_test(NAME sort-parity-view COMMAND sort-parity-view-test)
    set_tests_properties(sort-parity-view PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    # Module 4, slice 4: end-to-end headless & offscreen widget verification for
    # FsEntryModel + NameOrderProxyModel + DirectoryWatcher + discoverMounts() +
    # sandboxed renameItem/trashItem on disposable QTemporaryDir fixtures.
    add_executable(fs-wiring-test
        tests/fs_wiring_test.cpp
        tests/offscreen_platform_plugin.cpp
    )
    target_link_libraries(fs-wiring-test PRIVATE files-shell-model Qt6::Widgets)
    target_include_directories(fs-wiring-test PRIVATE tests)
    files_enable_warnings(fs-wiring-test)
    add_test(NAME fs-wiring COMMAND fs-wiring-test)
    set_tests_properties(fs-wiring PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    # Module 5, slice 2: settings roots, flat JSON tokens, and SettingsStore.
    # Headless QCoreApplication; every root is a disposable QTemporaryDir and
    # the XDG resolution tests use a synthetic QProcessEnvironment, so no real
    # $HOME / XDG directory is read or written. Failure branches are driven by
    # the store's injectable FailureHook rather than by damaging real paths.
    add_executable(settings-store-test tests/settings_store_test.cpp)
    target_link_libraries(settings-store-test PRIVATE files-settings-core)
    target_include_directories(settings-store-test PRIVATE tests)
    files_enable_warnings(settings-store-test)
    add_test(NAME settings-store COMMAND settings-store-test)

    # Preference adapter coverage uses synthetic JSON and xattr hooks plus
    # disposable QTemporaryDir roots. Sort visibility is tested with an
    # in-memory source model; no live settings, user files, or mounts.
    add_executable(settings-adapters-test tests/settings_adapters_test.cpp)
    target_link_libraries(settings-adapters-test PRIVATE files-settings-core files-shell-model)
    target_include_directories(settings-adapters-test PRIVATE tests)
    files_enable_warnings(settings-adapters-test)
    add_test(NAME settings-adapters COMMAND settings-adapters-test)

    # Module 5, slice 4 archive boundary. ZIPs are synthesized entirely in
    # memory; JSON and migration inputs are synthetic and stores use disposable
    # injected QTemporaryDir roots only.
    add_executable(settings-archive-test tests/settings_archive_test.cpp)
    target_link_libraries(settings-archive-test PRIVATE files-settings-core)
    files_enable_warnings(settings-archive-test)
    add_test(NAME settings-archive COMMAND settings-archive-test)

    # Module 6, slice 1: MIME/open-with capability detection. Headless
    # QCoreApplication; every fixture is a disposable QTemporaryDir, nothing
    # is executed or installed, and no real HOME/XDG/PATH is consulted.
    add_executable(desktop-mime-test tests/mime_open_with_test.cpp)
    target_link_libraries(desktop-mime-test PRIVATE files-desktop-integrations)
    files_enable_warnings(desktop-mime-test)
    add_test(NAME desktop-mime COMMAND desktop-mime-test)

    # Read-only Trash detection against injected disposable roots and mount facts.
    add_executable(desktop-trash-test tests/trash_capability_test.cpp)
    target_link_libraries(desktop-trash-test PRIVATE files-desktop-integrations)
    files_enable_warnings(desktop-trash-test)
    add_test(NAME desktop-trash COMMAND desktop-trash-test)

    # Read-only thumbnail capability detection (Module 6, slice 3): injected
    # cache roots, synthetic service facts, and disposable fixtures only. The
    # detector never creates, decodes, launches, or writes; the suite hashes the
    # fixture tree before/after to prove it.
    add_executable(desktop-thumbnail-test tests/thumbnail_capability_test.cpp)
    target_link_libraries(desktop-thumbnail-test PRIVATE files-desktop-integrations)
    files_enable_warnings(desktop-thumbnail-test)
    add_test(NAME desktop-thumbnail COMMAND desktop-thumbnail-test)

    # A statically built Qt resolves platform plugins at build time; link the
    # offscreen plugin explicitly when the Qt we found is static (recipe in
    # docs/OMARCHY-NAME-SORT-SLICE.md). Shared Qt loads it at runtime and the
    # helper translation unit compiles to nothing.
    get_target_property(_files_qt_core_location Qt6::Core IMPORTED_LOCATION_RELEASE)
    if(NOT _files_qt_core_location)
        get_target_property(_files_qt_core_location Qt6::Core IMPORTED_LOCATION)
    endif()
    if(_files_qt_core_location MATCHES "\\.a$")
        get_filename_component(_files_qt_prefix "${_files_qt_core_location}" DIRECTORY)
        get_filename_component(_files_qt_prefix "${_files_qt_prefix}" DIRECTORY)
        find_library(FILES_QT_OFFSCREEN_PLUGIN qoffscreen
            HINTS "${_files_qt_prefix}/plugins/platforms"
            NO_DEFAULT_PATH)
        if(FILES_QT_OFFSCREEN_PLUGIN)
            foreach(_offscreen_target IN ITEMS sort-parity-view-test fs-wiring-test)
                target_compile_definitions(${_offscreen_target} PRIVATE FILES_STATIC_QT_OFFSCREEN=1)
                target_link_libraries(${_offscreen_target} PRIVATE ${FILES_QT_OFFSCREEN_PLUGIN})
            endforeach()
        else()
            message(WARNING "Static Qt found but libqoffscreen was not; "
                            "offscreen view tests may fail to start headlessly")
        endif()
    endif()
endif()
