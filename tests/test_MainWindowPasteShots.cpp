#include "DebugLog.h"
#include "support/TempDir.h"
#include "ui/FilmStrip.h"
#include "ui/MainWindow.h"
#include "ui/PhotoView.h"
#include "ui/SettingSlider.h"
#include "ui/StatusLine.h"

#include <Photo.h>
#include <PhotoMarks.h>
#include <Sidecar.h>

#include <QAbstractItemModel>
#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QListView>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QTest>
#include <QThread>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace arraw;
using namespace arraw::app;

/// Copy Settings… and Paste Settings from the film strip, in the window (ADR 059).

namespace {

namespace fs = std::filesystem;

/// A window over a folder of three shots, a open, each with an exposure of its own.
struct Window {
    test::TempDir folder;
    DebugLog debugLog;
    /// Holds the paste writer before each shot while set; declared before the window so that
    /// the writer's hook never outlives it.
    std::atomic<bool> hold{false};
    MainWindow window{debugLog};
    std::size_t asked = 0;
    std::size_t askedOthers = 0;
    QString askedOpen;

    Window() {
        QSettings().remove("copySettings/sections");
        const fs::path fixtures(ARRAW_TEST_DATA_DIR);
        addShot(fixtures / "preview-32x24.dng", "a.dng", 0.5F, {});
        addShot(fixtures / "bayer-32x24.dng", "b.dng", 1.0F,
                PhotoMarks{.rating = 4, .label = ColorLabel::Green});
        addShot(fixtures / "bayer-32x24.dng", "c.dng", 2.0F, {});
        window.setPastePrompts({[this](std::size_t others, const QString& open) {
            ++asked;
            askedOthers = others;
            askedOpen = open;
            return answer;
        }});
        window.setPasteWriteHook([this](const fs::path&) {
            while (hold) {
                QThread::msleep(1);
            }
        });
        window.openInitialPath(folder.file("a.dng"));
        window.show();
        REQUIRE(QTest::qWaitForWindowExposed(&window));
        REQUIRE(waitForRender());
    }

    ~Window() {
        hold = false; // The writer carries out what is queued when the window goes.
    }
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    bool answer = true;

    void addShot(const fs::path& from, const char* name, float exposure,
                 const PhotoMarks& marks) const {
        const fs::path path = folder.file(name);
        fs::copy_file(from, path);
        const Photo bare = openPhoto(path);
        DevelopState state = bare.state();
        state.settings.tone.exposure = exposure;
        writeSidecar(Photo(path, bare.metadata(), state).with(marks));
    }

    [[nodiscard]] PhotoView& view() const {
        return *window.findChild<PhotoView*>();
    }

    [[nodiscard]] FilmStrip& strip() const {
        return *window.findChild<FilmStrip*>();
    }

    [[nodiscard]] StatusLine& status() const {
        return *window.findChild<StatusLine*>();
    }

    [[nodiscard]] QAction& action(const QString& name) const {
        for (QAction* candidate : window.findChildren<QAction*>()) {
            if (candidate->objectName() == name) {
                return *candidate;
            }
        }
        FAIL("no action " << name.toStdString());
        throw;
    }

    [[nodiscard]] bool waitForRender() const {
        return QTest::qWaitFor([this] { return !view().wholeFrameImage().isNull(); }, 20000);
    }

    [[nodiscard]] QString path(const char* name) const {
        return QString::fromStdU16String(folder.file(name).u16string());
    }

    [[nodiscard]] double panelExposure() const {
        for (auto* row : window.findChildren<SettingSlider*>()) {
            if (row->key() == "exposure") {
                return row->findChild<QDoubleSpinBox*>()->value();
            }
        }
        FAIL("no exposure row");
        throw;
    }

    /// Drags the exposure row as the pointer does.
    void dragExposure(double value) const {
        for (auto* row : window.findChildren<SettingSlider*>()) {
            if (row->key() == "exposure") {
                emit row->editStarted();
                emit row->valueEdited(value);
                emit row->editFinished();
                return;
            }
        }
        FAIL("no exposure row");
    }

    [[nodiscard]] float savedExposure(const char* name) const {
        return openPhoto(folder.file(name)).state().settings.tone.exposure;
    }

    [[nodiscard]] std::size_t historyRows() const {
        return static_cast<std::size_t>(
            window.findChild<QListView*>("historyList")->model()->rowCount());
    }

    /// Asks the strip for Copy Settings… on a shot and accepts the dialog.
    void copyFrom(const char* name) const {
        QDialog* seen = nullptr;
        QTimer::singleShot(0, [&seen] {
            seen = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (seen != nullptr) {
                seen->accept();
            }
        });
        emit strip().copySettingsRequested(path(name));
        REQUIRE(seen != nullptr);
    }

    [[nodiscard]] bool summaryShown() const {
        return QTest::qWaitFor(
            [this] { return status().message().contains("Pasted settings onto"); }, 20000);
    }
};

std::string slurp(const fs::path& file) {
    std::ifstream stream(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(stream), {}};
}

} // namespace

TEST_CASE("Copy from a shot that is not open uses its saved settings",
          "[app][window][copy][filmstrip]") {
    Window w;
    CHECK_FALSE(w.strip().pasteEnabled());
    w.copyFrom("b.dng");
    CHECK(w.strip().pasteEnabled());
    const std::size_t before = w.historyRows();
    w.action("pasteSettingsAction").trigger();
    CHECK(w.panelExposure() == 1.0);
    CHECK(w.historyRows() == before + 1);
}

TEST_CASE("Copy remembers the sections of its dialog", "[app][window][copy][filmstrip]") {
    Window w;
    w.copyFrom("b.dng");
    CHECK(QSettings().contains("copySettings/sections"));
}

TEST_CASE("Copy from the open shot includes its unsaved edits", "[app][window][copy][filmstrip]") {
    Window w;
    w.dragExposure(1.5); // a is 1.5 now, unsaved
    REQUIRE(w.panelExposure() == 1.5);
    REQUIRE(w.savedExposure("a.dng") == 0.5F);
    w.copyFrom("a.dng");
    emit w.strip().pasteSettingsRequested({w.path("c.dng")});
    REQUIRE(w.summaryShown());
    CHECK(w.savedExposure("c.dng") == 1.5F);
}

TEST_CASE("Pasting onto a shot that is not open writes it at once, after asking",
          "[app][window][copy][filmstrip]") {
    Window w;
    w.copyFrom("a.dng");
    const std::size_t before = w.historyRows();
    emit w.strip().pasteSettingsRequested({w.path("b.dng")});
    REQUIRE(w.summaryShown());
    CHECK(w.asked == 1);
    CHECK(w.askedOthers == 1);
    CHECK(w.askedOpen.isEmpty());
    CHECK(w.savedExposure("b.dng") == 0.5F);
    const Photo b = openPhoto(w.folder.file("b.dng"));
    CHECK(b.marks().rating == 4);
    CHECK(b.marks().label == ColorLabel::Green);
    CHECK(w.historyRows() == before);
}

TEST_CASE("Cancelling the question writes nothing", "[app][window][copy][filmstrip]") {
    Window w;
    w.copyFrom("a.dng");
    const std::string bytes = slurp(sidecarPath(w.folder.file("b.dng")));
    w.answer = false;
    w.status().clearMessage();
    emit w.strip().pasteSettingsRequested({w.path("b.dng")});
    QTest::qWait(300);
    CHECK(w.asked == 1);
    CHECK(slurp(sidecarPath(w.folder.file("b.dng"))) == bytes);
    CHECK_FALSE(w.status().message().contains("Pasted settings onto"));
}

TEST_CASE("A selection with the open shot pastes the open one as an edit",
          "[app][window][copy][filmstrip]") {
    Window w;
    w.copyFrom("c.dng");
    const std::size_t before = w.historyRows();
    emit w.strip().pasteSettingsRequested({w.path("a.dng"), w.path("b.dng")});
    REQUIRE(w.summaryShown());
    CHECK(w.askedOthers == 1);
    CHECK(w.askedOpen == "a.dng");
    CHECK(w.historyRows() == before + 1);
    CHECK(w.panelExposure() == 2.0);
    CHECK(w.savedExposure("a.dng") == 0.5F); // unsaved until Save
    CHECK(w.savedExposure("b.dng") == 2.0F);
    CHECK(w.status().message().contains("a.dng is open"));
}

TEST_CASE("Only the open shot is pasted without a question", "[app][window][copy][filmstrip]") {
    Window w;
    w.copyFrom("b.dng");
    const std::size_t before = w.historyRows();
    emit w.strip().pasteSettingsRequested({w.path("a.dng")});
    CHECK(w.asked == 0);
    CHECK(w.historyRows() == before + 1);
    CHECK(w.panelExposure() == 1.0);
}

TEST_CASE("A shot that cannot be written is counted and the rest go on",
          "[app][window][copy][filmstrip]") {
    Window w;
    {
        std::ofstream(sidecarPath(w.folder.file("c.dng")), std::ios::binary)
            << "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF "
               "xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\"><rdf:Description "
               "rdf:about=\"\" xmlns:arraw=\"http://ns.arraw.org/develop/\" arraw:version=\"99\"/>"
               "</rdf:RDF></x:xmpmeta>";
    }
    w.copyFrom("a.dng");
    emit w.strip().pasteSettingsRequested({w.path("b.dng"), w.path("c.dng")});
    REQUIRE(w.summaryShown());
    CHECK(w.status().message().contains("could not be changed"));
    bool named = false;
    for (const QLabel* label : w.status().findChildren<QLabel*>()) {
        named = named || label->toolTip().contains("c.dng");
    }
    CHECK(named);
    CHECK(w.savedExposure("b.dng") == 0.5F);
}

TEST_CASE("An open shot in the crop mode is refused before asking",
          "[app][window][copy][filmstrip][crop]") {
    Window w;
    w.copyFrom("b.dng");
    w.action("cropAction").trigger();
    REQUIRE(w.view().isCropMode());
    emit w.strip().pasteSettingsRequested({w.path("a.dng"), w.path("c.dng")});
    CHECK(w.asked == 0);
    CHECK(w.status().message().contains("a.dng"));
    CHECK(w.savedExposure("c.dng") == 2.0F);
}

TEST_CASE("The real question defaults to Cancel, so that Enter does not paste",
          "[app][window][copy][filmstrip]") {
    Window w;
    w.window.setPastePrompts({}); // The real dialog.
    w.copyFrom("a.dng");
    const std::string bytes = slurp(sidecarPath(w.folder.file("b.dng")));
    QString defaultText;
    QString escapeText;
    QTimer::singleShot(0, [&] {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            defaultText = box->defaultButton() != nullptr ? box->defaultButton()->text() : "";
            escapeText = box->escapeButton() != nullptr
                             ? static_cast<QPushButton*>(box->escapeButton())->text()
                             : "";
            // What Enter does.
            QTest::keyClick(box, Qt::Key_Return);
        }
    });
    emit w.strip().pasteSettingsRequested({w.path("b.dng")});
    CHECK(defaultText == escapeText);
    CHECK(defaultText != "Paste");
    QTest::qWait(300);
    CHECK(slurp(sidecarPath(w.folder.file("b.dng"))) == bytes);
    CHECK_FALSE(w.status().message().contains("Pasted settings onto"));
}

TEST_CASE("A shot opened while its paste is queued takes the pasted settings",
          "[app][window][copy][filmstrip]") {
    Window w;
    w.copyFrom("a.dng");
    w.hold = true;
    emit w.strip().pasteSettingsRequested({w.path("b.dng")});
    // The user opens the target after confirming, before the writer reaches it.
    emit w.strip().activationRequested(w.path("b.dng"));
    REQUIRE(QTest::qWaitFor([&] { return w.panelExposure() == 1.0; }, 20000));
    REQUIRE(w.waitForRender());
    w.hold = false;
    REQUIRE(w.summaryShown());
    CHECK(w.savedExposure("b.dng") == 0.5F);
    // The clean session reloaded the sidecar the writer wrote.
    CHECK(QTest::qWaitFor([&] { return w.panelExposure() == 0.5; }, 20000));
}

TEST_CASE("A paste refreshes the thumbnail of the shot it wrote",
          "[app][window][copy][filmstrip]") {
    Window w;
    const fs::path b = w.folder.file("b.dng");
    const auto thumbnail = [&] { return w.strip().thumbnail(b); };
    REQUIRE(QTest::qWaitFor([&] { return !thumbnail().isNull(); }, 20000));
    // The worker delivers the camera's preview first and the developed picture later: wait until
    // it has nothing left to do, so that "before" is the developed thumbnail.
    const auto settled = [&] {
        QCoreApplication::processEvents(); // Hands on results the worker has just made.
        return w.strip().pendingThumbnailJobs() == 0;
    };
    REQUIRE(QTest::qWaitFor(settled, 20000));
    QCoreApplication::processEvents();
    // b was developed at +1 EV; a is at +0.5 EV, so the developed picture changes.
    const QImage before = thumbnail();
    REQUIRE_FALSE(before.isNull());
    w.copyFrom("a.dng");
    emit w.strip().pasteSettingsRequested({w.path("b.dng")});
    REQUIRE(w.summaryShown());
    // Without a refresh the worker is never asked again and the thumbnail stays as it was.
    CHECK(QTest::qWaitFor([&] { return thumbnail() != before; }, 20000));
    REQUIRE(QTest::qWaitFor(settled, 20000));
    CHECK(thumbnail() != before);
}
