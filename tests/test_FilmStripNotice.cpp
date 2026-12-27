#include "support/ListingGate.h"
#include "support/TempDir.h"
#include "ui/FilmStrip.h"

#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QItemSelectionModel>
#include <QLabel>
#include <QListView>
#include <QMenu>
#include <QTest>
#include <QTimer>
#include <QToolButton>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <memory>
#include <system_error>

using namespace arraw;
using namespace arraw::app;

/// The strip's notice of folders that are not watched, and its ways to refresh the folder
/// (incremental-refresh plan, step 5).

namespace {

namespace fs = std::filesystem;

/// Thumbnails go to a folder of the test's own, not the user's cache.
struct Strip {
    test::TempDir cache;
    FilmStrip strip{nullptr, ThumbnailCache(cache.path())};
};

void touch(const fs::path& path) {
    fs::create_directories(path.parent_path());
    std::ofstream(path) << "x";
}

bool listed(const FilmStrip& strip) {
    return QTest::qWaitFor([&] { return !strip.isListing(); }, 10000);
}

QToolButton* notice(const FilmStrip& strip) {
    return strip.titleBar()->findChild<QToolButton*>("filmStripNotice");
}

/// A root with a shot, and three subfolders with one each; the strip includes them.
struct Tree {
    test::TempDir folder;

    Tree() {
        for (const char* name : {"a.jpg", "sub1/b.jpg", "sub2/c.jpg", "sub3/d.jpg"}) {
            touch(folder.file(name));
        }
    }
};

bool hasShot(const FilmStrip& strip, const fs::path& file) {
    return strip.shotContaining(file).has_value();
}

} // namespace

TEST_CASE("The notice counts the folders that are not watched, and a click refreshes",
          "[app][filmstrip][notice]") {
    Tree tree;
    Strip holder;
    FilmStrip& strip = holder.strip;
    auto* button = notice(strip);
    REQUIRE(button);
    REQUIRE_FALSE(strip.hasWatchNotice());

    strip.setMaxWatchedFolders(2);
    strip.setIncludeSubfolders(true);
    strip.setFolder(tree.folder.path());
    REQUIRE(listed(strip));
    REQUIRE(QTest::qWaitFor([&] { return strip.hasWatchNotice(); }, 10000));
    CHECK(button->text() == "2 folders not watched");
    CHECK(button->toolTip().contains("2 of the 4 folders"));
    CHECK(button->toolTip().contains("at most 2 folders"));
    CHECK(button->toolTip().contains("refresh"));

    // A file in a folder without a watch is not seen; the click walks everything again.
    touch(tree.folder.file("sub3/e.jpg"));
    touch(tree.folder.file("a2.jpg"));
    REQUIRE(QTest::qWaitFor([&] { return hasShot(strip, tree.folder.file("a2.jpg")); }, 10000));
    CHECK_FALSE(hasShot(strip, tree.folder.file("sub3/e.jpg")));
    button->click();
    REQUIRE(QTest::qWaitFor([&] { return hasShot(strip, tree.folder.file("sub3/e.jpg")); }, 10000));

    // A folder that goes takes its place in the count; the places go to those that waited.
    fs::remove_all(tree.folder.file("sub3"));
    REQUIRE(QTest::qWaitFor([&] { return button->text() == "1 folder not watched"; }, 10000));
    fs::remove_all(tree.folder.file("sub2"));
    REQUIRE(QTest::qWaitFor([&] { return !strip.hasWatchNotice(); }, 10000));
    CHECK(button->isHidden());
}

TEST_CASE("The notice stays hidden when every folder is watched, and clears with a new folder",
          "[app][filmstrip][notice]") {
    Tree tree;
    const Tree other;
    Strip holder;
    FilmStrip& strip = holder.strip;
    strip.setMaxWatchedFolders(2);
    strip.setIncludeSubfolders(true);
    strip.setFolder(tree.folder.path());
    REQUIRE(listed(strip));
    REQUIRE(QTest::qWaitFor([&] { return strip.hasWatchNotice(); }, 10000));

    // Another folder, with room for all of it: the old notice goes at once, and stays away.
    strip.setMaxWatchedFolders(100);
    strip.setFolder(other.folder.path());
    CHECK_FALSE(strip.hasWatchNotice());
    REQUIRE(listed(strip));
    REQUIRE(
        QTest::qWaitFor([&] { return hasShot(strip, other.folder.file("sub3/d.jpg")); }, 10000));
    CHECK_FALSE(strip.hasWatchNotice());
}

TEST_CASE("Refresh Folder is in the strip's context menu", "[app][filmstrip][notice]") {
    Tree tree;
    Strip holder;
    FilmStrip& strip = holder.strip;
    strip.setMaxWatchedFolders(1);
    strip.setIncludeSubfolders(true);
    strip.resize(700, 160);
    strip.setFolder(tree.folder.path());
    strip.show();
    REQUIRE(QTest::qWaitForWindowExposed(&strip));
    REQUIRE(listed(strip));
    auto* list = strip.findChild<QListView*>();
    REQUIRE(list);
    REQUIRE(QTest::qWaitFor([&] { return list->model()->rowCount() == 4; }, 10000));

    touch(tree.folder.file("sub2/f.jpg"));
    // Opens on a shot and on the empty part of the strip; the timer picks the action from the
    // menu that is open and closes it.
    const auto chooseRefresh = [&](const QPoint& at) {
        bool chosen = false;
        QTimer pick;
        QObject::connect(&pick, &QTimer::timeout, &pick, [&] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (menu == nullptr) {
                return;
            }
            for (QAction* action : menu->actions()) {
                if (action->text() == "Refresh Folder") {
                    chosen = true;
                    action->trigger();
                }
            }
            menu->close();
        });
        pick.start(10);
        QContextMenuEvent event(QContextMenuEvent::Mouse, at, list->viewport()->mapToGlobal(at));
        QApplication::sendEvent(list->viewport(), &event);
        return chosen;
    };
    REQUIRE(chooseRefresh(list->visualRect(list->model()->index(0, 0)).center()));
    REQUIRE(QTest::qWaitFor([&] { return hasShot(strip, tree.folder.file("sub2/f.jpg")); }, 10000));
    // A press while that refresh runs would be taken in by it.
    REQUIRE(QTest::qWaitFor([&] { return !strip.isRefreshing(); }, 10000));

    touch(tree.folder.file("sub3/g.jpg"));
    const QPoint empty(list->viewport()->width() - 4, list->viewport()->height() / 2);
    REQUIRE_FALSE(list->indexAt(empty).isValid());
    REQUIRE(chooseRefresh(empty));
    REQUIRE(QTest::qWaitFor([&] { return hasShot(strip, tree.folder.file("sub3/g.jpg")); }, 10000));
}

TEST_CASE("Refresh Folder says that it runs, and a press during a walk is taken in",
          "[app][filmstrip][notice]") {
    // Review R6.
    Tree tree;
    Strip holder;
    FilmStrip& strip = holder.strip;
    const auto& label = *strip.titleBar()->findChild<QLabel*>("filmStripFolderLabel");
    strip.setIncludeSubfolders(true);

    // During the first listing, which reads everything anyway: no walk after it.
    const test::ListingGate listing(tree.folder.file("sub2"));
    strip.setListingHook(listing.hook());
    strip.setFolder(tree.folder.path());
    REQUIRE(QTest::qWaitFor([&] { return listing.reached(); }, 10000));
    strip.refreshFolder();
    CHECK_FALSE(strip.isRefreshing());
    listing.release();
    REQUIRE(listed(strip));
    CHECK_FALSE(strip.isRefreshing());

    // A refresh held in its walk: the folder label says so.
    const test::ListingGate refresh(tree.folder.file("sub2"));
    strip.setListingHook(refresh.hook());
    strip.refreshFolder();
    REQUIRE(strip.isRefreshing());
    REQUIRE(QTest::qWaitFor([&] { return refresh.reached(); }, 10000));
    REQUIRE(QTest::qWaitFor([&] { return label.text().contains("refreshing… 4 shots"); }, 10000));
    CHECK_FALSE(label.text().contains("listing…"));
    // A second press is folded into it.
    strip.refreshFolder();
    refresh.release();
    REQUIRE(QTest::qWaitFor([&] { return !strip.isRefreshing(); }, 10000));
    // Ended for good, not followed by a second walk; the note goes with it.
    QApplication::processEvents();
    CHECK_FALSE(strip.isRefreshing());
    CHECK_FALSE(label.text().contains("refreshing"));
    const std::vector<fs::path> read = refresh.read();
    CHECK(std::ranges::count(read, tree.folder.path()) == 1);
}

TEST_CASE("The notice says that the folder is unavailable while its rows stay, and clears",
          "[app][filmstrip][notice][failure]") {
    Tree tree;
    Strip holder;
    FilmStrip& strip = holder.strip;
    strip.setIncludeSubfolders(true);
    strip.setFolder(tree.folder.path());
    REQUIRE(listed(strip));
    REQUIRE_FALSE(strip.hasWatchNotice());
    const auto root = tree.folder.path();

    // A share that is asleep: the hook has the root's read fail as an I/O error does.
    auto asleep = std::make_shared<std::atomic<bool>>(true);
    strip.setListingHook([asleep, root](const fs::path& directory) {
        if (*asleep && directory == root) {
            throw fs::filesystem_error("simulated", directory,
                                       std::make_error_code(std::errc::io_error));
        }
    });
    strip.refreshFolder();
    auto* button = notice(strip);
    REQUIRE(QTest::qWaitFor([&] { return strip.hasWatchNotice(); }, 10000));
    CHECK(button->text() == "Folder unavailable");
    CHECK(button->toolTip().contains("cannot be read"));
    REQUIRE(QTest::qWaitFor([&] { return !strip.isRefreshing(); }, 10000));
    // Nothing is lost.
    CHECK(hasShot(strip, tree.folder.file("a.jpg")));
    CHECK(hasShot(strip, tree.folder.file("sub3/d.jpg")));

    // Back: the next refresh merges it, and the notice goes.
    *asleep = false;
    touch(tree.folder.file("b2.jpg"));
    strip.refreshFolder();
    REQUIRE(QTest::qWaitFor([&] { return hasShot(strip, tree.folder.file("b2.jpg")); }, 10000));
    REQUIRE(QTest::qWaitFor([&] { return !strip.hasWatchNotice(); }, 10000));
}

TEST_CASE("The notice counts the folders that could not be read, with the unwatched ones",
          "[app][filmstrip][notice][failure]") {
    Tree tree;
    Strip holder;
    FilmStrip& strip = holder.strip;
    strip.setMaxWatchedFolders(2);
    strip.setIncludeSubfolders(true);
    strip.setFolder(tree.folder.path());
    REQUIRE(listed(strip));
    auto* button = notice(strip);
    REQUIRE(QTest::qWaitFor([&] { return button->text() == "2 folders not watched"; }, 10000));

    // Two subfolders with an I/O error: kept, counted, and said together with the other note.
    auto failing = std::make_shared<std::atomic<bool>>(true);
    const auto sub1 = tree.folder.file("sub1");
    const auto sub2 = tree.folder.file("sub2");
    strip.setListingHook([failing, sub1, sub2](const fs::path& directory) {
        if (*failing && (directory == sub1 || directory == sub2)) {
            throw fs::filesystem_error("simulated", directory,
                                       std::make_error_code(std::errc::io_error));
        }
    });
    strip.refreshFolder();
    REQUIRE(QTest::qWaitFor(
        [&] { return button->text() == "2 folders could not be read · 2 folders not watched"; },
        10000));
    CHECK(button->toolTip().contains(QString::fromStdString(sub1.string())));
    REQUIRE(QTest::qWaitFor([&] { return !strip.isRefreshing(); }, 10000));
    CHECK(hasShot(strip, tree.folder.file("sub1/b.jpg")));
    CHECK(hasShot(strip, tree.folder.file("sub2/c.jpg")));

    *failing = false;
    strip.refreshFolder();
    REQUIRE(QTest::qWaitFor([&] { return button->text() == "2 folders not watched"; }, 10000));
}

TEST_CASE("A listing past the large-folder size says so once, softly", "[app][filmstrip][notice]") {
    // A real listing of a hundred thousand shots is too slow for a test: the size is lowered.
    CHECK(FilmStrip::defaultLargeFolderShots == 100000);
    Tree tree;
    const Tree other;
    Strip holder;
    FilmStrip& strip = holder.strip;
    strip.setIncludeSubfolders(true);
    strip.setLargeFolderShots(4);
    strip.setFolder(tree.folder.path());
    REQUIRE(listed(strip));
    REQUIRE(QTest::qWaitFor([&] { return strip.hasWatchNotice(); }, 10000));
    // Nothing to try again: a plain label, not the button that refreshes (review N3).
    const auto* note = strip.titleBar()->findChild<QLabel*>("filmStripLargeNote");
    REQUIRE(note);
    CHECK(note->text() == "Large folder: 4 shots; the strip may be slow");
    CHECK_FALSE(note->isHidden());
    CHECK(notice(strip)->isHidden());

    // It never blocks: the strip goes on, and the note follows the count while it is past.
    touch(tree.folder.file("e.jpg"));
    REQUIRE(QTest::qWaitFor([&] { return hasShot(strip, tree.folder.file("e.jpg")); }, 10000));
    strip.setIncludeSubfolders(false);
    CHECK_FALSE(strip.hasWatchNotice());

    // A new folder starts afresh.
    strip.setIncludeSubfolders(true);
    strip.setFolder(other.folder.path());
    CHECK_FALSE(strip.hasWatchNotice());
    REQUIRE(listed(strip));
    REQUIRE(QTest::qWaitFor([&] { return strip.hasWatchNotice(); }, 10000));
    strip.setLargeFolderShots(5);
    strip.setFolder(other.folder.path());
    REQUIRE(listed(strip));
    CHECK_FALSE(strip.hasWatchNotice());
}

TEST_CASE("The notice's tooltip shows a folder's path as it is, never as markup",
          "[app][filmstrip][notice][failure]") {
#ifdef _WIN32
    SKIP("Windows does not allow < and > in a name");
#else
    // Review N1.
    const test::TempDir parent;
    const fs::path root = parent.file("<b>2026</b>");
    touch(root / "a.jpg");
    Strip holder;
    FilmStrip& strip = holder.strip;
    strip.setFolder(root);
    REQUIRE(listed(strip));
    strip.setListingHook([root](const fs::path& directory) {
        if (directory == root) {
            throw fs::filesystem_error("simulated", directory,
                                       std::make_error_code(std::errc::io_error));
        }
    });
    strip.refreshFolder();
    REQUIRE(QTest::qWaitFor([&] { return strip.hasWatchNotice(); }, 10000));
    const QString tip = notice(strip)->toolTip();
    CHECK(tip.contains("&lt;b&gt;2026&lt;/b&gt;"));
    CHECK_FALSE(tip.contains("<b>2026</b>"));
#endif
}

TEST_CASE("Export is in the strip's context menu for one shot and for a selection",
          "[app][filmstrip][export]") {
    Tree tree;
    Strip holder;
    FilmStrip& strip = holder.strip;
    strip.resize(700, 160);
    strip.setFolder(tree.folder.path());
    strip.show();
    REQUIRE(QTest::qWaitForWindowExposed(&strip));
    REQUIRE(listed(strip));
    auto* list = strip.findChild<QListView*>();
    REQUIRE(list);
    REQUIRE(QTest::qWaitFor([&] { return list->model()->rowCount() == 1; }, 10000));
    touch(tree.folder.file("b.jpg"));
    touch(tree.folder.file("c.jpg"));
    strip.refreshFolder();
    REQUIRE(QTest::qWaitFor([&] { return list->model()->rowCount() == 3; }, 10000));

    QStringList asked;
    QObject::connect(&strip, &FilmStrip::exportRequested, &strip,
                     [&](const QStringList& primaries) { asked = primaries; });
    const auto chooseExport = [&](const QModelIndex& at) {
        bool chosen = false;
        QTimer pick;
        QObject::connect(&pick, &QTimer::timeout, &pick, [&] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (menu == nullptr) {
                return;
            }
            for (QAction* action : menu->actions()) {
                if (action->text() == "Export…") {
                    chosen = true;
                    action->trigger();
                }
            }
            menu->close();
        });
        pick.start(10);
        const QPoint where = list->visualRect(at).center();
        QContextMenuEvent event(QContextMenuEvent::Mouse, where,
                                list->viewport()->mapToGlobal(where));
        QApplication::sendEvent(list->viewport(), &event);
        return chosen;
    };
    const auto name = [&](int row) {
        return QString::fromStdU16String(
            tree.folder.file(row == 0   ? "a.jpg"
                             : row == 1 ? "b.jpg"
                                        : "c.jpg")
                .u16string());
    };
    const auto rowOf = [&](const QString& path) {
        for (int row = 0; row < list->model()->rowCount(); ++row) {
            if (list->model()->index(row, 0).data(Qt::DisplayRole).toString() ==
                QFileInfo(path).fileName()) {
                return row;
            }
        }
        return -1;
    };
    REQUIRE(rowOf(name(1)) >= 0);

    // One shot, outside any selection.
    REQUIRE(chooseExport(list->model()->index(rowOf(name(1)), 0)));
    CHECK(asked == QStringList{name(1)});

    // Several selected: the menu acts on all of them.
    list->selectionModel()->select(list->model()->index(rowOf(name(0)), 0),
                                   QItemSelectionModel::ClearAndSelect);
    list->selectionModel()->select(list->model()->index(rowOf(name(2)), 0),
                                   QItemSelectionModel::Select);
    asked.clear();
    REQUIRE(chooseExport(list->model()->index(rowOf(name(2)), 0)));
    CHECK(asked.size() == 2);
    CHECK(asked.contains(name(0)));
    CHECK(asked.contains(name(2)));
}

TEST_CASE("Copy and Paste Settings are in the strip's context menu", "[app][filmstrip][copy]") {
    Tree tree;
    Strip holder;
    FilmStrip& strip = holder.strip;
    strip.resize(700, 160);
    strip.setFolder(tree.folder.path());
    strip.show();
    REQUIRE(QTest::qWaitForWindowExposed(&strip));
    REQUIRE(listed(strip));
    auto* list = strip.findChild<QListView*>();
    REQUIRE(list);
    REQUIRE(QTest::qWaitFor([&] { return list->model()->rowCount() == 1; }, 10000));
    touch(tree.folder.file("b.jpg"));
    touch(tree.folder.file("c.jpg"));
    strip.refreshFolder();
    REQUIRE(QTest::qWaitFor([&] { return list->model()->rowCount() == 3; }, 10000));

    QStringList copied;
    QList<QStringList> pasted;
    QObject::connect(&strip, &FilmStrip::copySettingsRequested, &strip,
                     [&](const QString& primary) { copied << primary; });
    QObject::connect(&strip, &FilmStrip::pasteSettingsRequested, &strip,
                     [&](const QStringList& primaries) { pasted << primaries; });
    const auto choose = [&](const QModelIndex& at, const QString& text) {
        QTimer pick;
        QObject::connect(&pick, &QTimer::timeout, &pick, [&] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (menu == nullptr) {
                return;
            }
            for (QAction* action : menu->actions()) {
                if (action->text() == text) {
                    action->trigger();
                }
            }
            menu->close();
        });
        pick.start(10);
        const QPoint where = list->visualRect(at).center();
        QContextMenuEvent event(QContextMenuEvent::Mouse, where,
                                list->viewport()->mapToGlobal(where));
        QApplication::sendEvent(list->viewport(), &event);
    };
    const auto name = [&](const char* file) {
        return QString::fromStdU16String(tree.folder.file(file).u16string());
    };
    const auto at = [&](const char* file) {
        for (int row = 0; row < list->model()->rowCount(); ++row) {
            if (list->model()->index(row, 0).data(Qt::DisplayRole).toString() == QString(file)) {
                return list->model()->index(row, 0);
            }
        }
        return QModelIndex();
    };
    REQUIRE(at("a.jpg").isValid());
    REQUIRE(at("b.jpg").isValid());
    REQUIRE(at("c.jpg").isValid());

    // Copy asks for the clicked shot only, selected shots or not.
    list->selectionModel()->select(at("a.jpg"), QItemSelectionModel::ClearAndSelect);
    list->selectionModel()->select(at("c.jpg"), QItemSelectionModel::Select);
    choose(at("b.jpg"), "Copy Settings…");
    REQUIRE(copied.size() == 1);
    CHECK(copied.back() == name("b.jpg"));
    choose(at("a.jpg"), "Copy Settings…");
    REQUIRE(copied.size() == 2);
    CHECK(copied.back() == name("a.jpg"));

    // Paste is disabled until settings are held.
    CHECK_FALSE(strip.pasteEnabled());
    choose(at("a.jpg"), "Paste Settings");
    CHECK(pasted.isEmpty());

    strip.setPasteEnabled(true);
    choose(at("a.jpg"), "Paste Settings");
    REQUIRE(pasted.size() == 1);
    CHECK(pasted.back().size() == 2);
    CHECK(pasted.back().contains(name("a.jpg")));
    CHECK(pasted.back().contains(name("c.jpg")));
    choose(at("b.jpg"), "Paste Settings");
    REQUIRE(pasted.size() == 2);
    CHECK(pasted.back() == QStringList{name("b.jpg")});
}

TEST_CASE("Copy Path and Delete Settings are in the strip's context menu",
          "[app][filmstrip][copy]") {
    Tree tree;
    Strip holder;
    FilmStrip& strip = holder.strip;
    strip.resize(700, 160);
    strip.setFolder(tree.folder.path());
    strip.show();
    REQUIRE(QTest::qWaitForWindowExposed(&strip));
    REQUIRE(listed(strip));
    auto* list = strip.findChild<QListView*>();
    REQUIRE(list);
    REQUIRE(QTest::qWaitFor([&] { return list->model()->rowCount() == 1; }, 10000));
    touch(tree.folder.file("b.jpg"));
    touch(tree.folder.file("c.jpg"));
    strip.refreshFolder();
    REQUIRE(QTest::qWaitFor([&] { return list->model()->rowCount() == 3; }, 10000));

    QList<QStringList> deleted;
    QObject::connect(&strip, &FilmStrip::deleteSettingsRequested, &strip,
                     [&](const QStringList& primaries) { deleted << primaries; });
    // Triggers the action with an object name and tells its text; empty when there is none.
    const auto choose = [&](const QModelIndex& at, const QString& objectName) {
        QString text;
        QTimer pick;
        QObject::connect(&pick, &QTimer::timeout, &pick, [&] {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (menu == nullptr) {
                return;
            }
            for (QAction* action : menu->actions()) {
                if (action->objectName() == objectName) {
                    text = action->text();
                    action->trigger();
                }
            }
            menu->close();
        });
        pick.start(10);
        const QPoint where = list->visualRect(at).center();
        QContextMenuEvent event(QContextMenuEvent::Mouse, where,
                                list->viewport()->mapToGlobal(where));
        QApplication::sendEvent(list->viewport(), &event);
        return text;
    };
    const auto at = [&](const char* file) {
        for (int row = 0; row < list->model()->rowCount(); ++row) {
            if (list->model()->index(row, 0).data(Qt::DisplayRole).toString() == QString(file)) {
                return list->model()->index(row, 0);
            }
        }
        return QModelIndex();
    };
    const auto native = [&](const char* file) {
        return QDir::toNativeSeparators(
            QFileInfo(QString::fromStdU16String(tree.folder.file(file).u16string()))
                .absoluteFilePath());
    };
    REQUIRE(at("a.jpg").isValid());
    REQUIRE(at("b.jpg").isValid());
    REQUIRE(at("c.jpg").isValid());

    // One shot: its path alone, no trailing newline.
    list->selectionModel()->select(at("a.jpg"), QItemSelectionModel::ClearAndSelect);
    CHECK(choose(at("b.jpg"), "filmStripCopyPathAction") == "Copy Path");
    CHECK(QGuiApplication::clipboard()->text() == native("b.jpg"));

    // A selection holding the clicked shot: every path, one per line.
    list->selectionModel()->select(at("c.jpg"), QItemSelectionModel::Select);
    CHECK(choose(at("a.jpg"), "filmStripCopyPathAction") == "Copy Paths");
    const QStringList lines = QGuiApplication::clipboard()->text().split('\n');
    CHECK(lines.size() == 2);
    CHECK(lines.contains(native("a.jpg")));
    CHECK(lines.contains(native("c.jpg")));
    CHECK_FALSE(QGuiApplication::clipboard()->text().endsWith('\n'));

    // Delete Settings asks for the same shots as Paste does.
    CHECK(choose(at("b.jpg"), "filmStripDeleteSettingsAction") == "Delete Settings…");
    REQUIRE(deleted.size() == 1);
    CHECK(deleted.back().size() == 1);
    CHECK(choose(at("c.jpg"), "filmStripDeleteSettingsAction") == "Delete Settings…");
    REQUIRE(deleted.size() == 2);
    CHECK(deleted.back().size() == 2);
}
