#include "ThumbnailCache.h"

#include <SettingsJson.h>

#include <QByteArray>
#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QSaveFile>
#include <QStandardPaths>
#include <QString>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <system_error>
#include <vector>

namespace arraw::app {

namespace {

namespace fs = std::filesystem;

/// @brief Converts a path to a string Qt takes.
QString qtString(const fs::path& path) {
    return QString::fromStdU16String(path.u16string());
}

/// @brief Hashes the file's identity, plus an optional extra, into a key.
/// @param kind One letter that keeps the two kinds of key apart.
std::optional<std::string> hashKey(char kind, const fs::path& file, const std::string& extra) {
    std::error_code error;
    const fs::path absolute = fs::absolute(file, error).lexically_normal();
    if (error) {
        return std::nullopt;
    }
    const auto size = fs::file_size(absolute, error);
    if (error) {
        return std::nullopt;
    }
    const auto time = fs::last_write_time(absolute, error);
    if (error) {
        return std::nullopt;
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    const auto add = [&hash](const QByteArray& part) {
        // Length-prefixed, so that no two ingredient lists run into the same bytes.
        hash.addData(QByteArray::number(part.size()) + ':');
        hash.addData(part);
    };
    add(QByteArray(1, kind));
    add(qtString(absolute).toUtf8());
    add(QByteArray::number(static_cast<qulonglong>(size)));
    add(QByteArray::number(static_cast<qlonglong>(time.time_since_epoch().count())));
    add(QByteArray::fromStdString(extra));
    return QString::fromLatin1(hash.result().toHex()).toStdString();
}

/// @brief Digests what a lens correction does to a picture: its tables, centre, fill scale and
/// the databases they came from.
std::string lensDigest(const LensCorrection& lens) {
    QCryptographicHash hash(QCryptographicHash::Sha256);
    const auto addTable = [&hash](const std::vector<float>& table) {
        hash.addData(QByteArray::number(static_cast<qulonglong>(table.size())) + ':');
        hash.addData(QByteArrayView(reinterpret_cast<const char*>(table.data()),
                                    static_cast<qsizetype>(table.size() * sizeof(float))));
    };
    addTable(lens.distortion);
    addTable(lens.redScale);
    addTable(lens.blueScale);
    addTable(lens.vignetting);
    for (const double number : {lens.centerU, lens.centerV, lens.aspect, lens.fill}) {
        hash.addData(QByteArrayView(reinterpret_cast<const char*>(&number), sizeof(number)));
    }
    for (const auto* from : {&lens.distortionFrom, &lens.lateralCaFrom, &lens.vignettingFrom}) {
        hash.addData(QByteArray::fromStdString(*from ? (*from)->database : std::string{}) + '|');
    }
    return QString::fromLatin1(hash.result().toHex()).toStdString();
}

/// @brief Sets a file's modification time to now; failure is of no consequence.
void touch(const QString& path) {
    QFile file(path);
    if (file.open(QIODevice::ReadWrite | QIODevice::ExistingOnly)) {
        file.setFileTime(QDateTime::currentDateTime(), QFileDevice::FileModificationTime);
    }
}

} // namespace

ThumbnailCache::ThumbnailCache(fs::path root, std::uint64_t capBytes)
    : root_(std::move(root)), capBytes_(capBytes) {}

fs::path ThumbnailCache::defaultRoot() {
    // Not CacheLocation, which would add the executable's name: the CLI may share this later.
    const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
    return fs::path(base.toStdU16String()) / "arraw" / "thumbnails";
}

std::optional<std::string> ThumbnailCache::embeddedKey(const fs::path& file) {
    return hashKey('e', file, {});
}

std::optional<std::string> ThumbnailCache::developedKey(const fs::path& file,
                                                        const DevelopState& state,
                                                        const NegativeSettings& negative,
                                                        const LensCorrection& lens) {
    // The one place that lists what a developed thumbnail depends on beyond the file.
    std::string ingredients = settingsToJson(state.settings);
    if (!state.localAdjustments.empty()) {
        // Only when there are masks, so the keys of mask-free photographs stay what they were.
        // The counter does not change the picture, so it is replaced by the smallest valid one.
        DevelopState masked = state;
        std::uint32_t next = 1;
        for (const LocalAdjustment& mask : masked.localAdjustments) {
            next = std::max(next, mask.id.value + 1);
        }
        masked.nextLocalAdjustmentId = LocalAdjustmentId{next};
        ingredients += localAdjustmentsToJson(masked, StrokeDetail::Digest);
    }
    if (!state.spots.empty()) {
        // Only when there are spots, so the keys of spot-free photographs stay what they were.
        // The counter does not change the picture, so it is replaced by the smallest valid one.
        DevelopState spotted = state;
        std::uint32_t nextSpot = 1;
        for (const Spot& spot : spotted.spots) {
            nextSpot = std::max(nextSpot, spot.id.value + 1);
        }
        spotted.nextSpotId = SpotId{nextSpot};
        ingredients += spotsToJson(spotted);
    }
    if (negative != NegativeSettings{}) {
        ingredients += negativeToJson(negative);
    }
    if (lens.active()) {
        ingredients += "lens:" + lensDigest(lens);
    }
    return hashKey('d', file, ingredients);
}

fs::path ThumbnailCache::pathOf(const std::string& key) const {
    return root_ / key.substr(0, 2) / (key + ".jpg");
}

QImage ThumbnailCache::load(const std::string& key) const {
    if (key.size() < 2) {
        return {};
    }
    const fs::path path = pathOf(key);
    const QString name = qtString(path);
    QImage image;
    if (!QFile::exists(name)) {
        return {};
    }
    if (!image.load(name, "JPEG") || image.isNull()) {
        std::error_code ignored;
        fs::remove(path, ignored);
        return {};
    }
    touch(name);
    return image;
}

bool ThumbnailCache::store(const std::string& key, const QImage& thumbnail) const {
    if (thumbnail.isNull() || key.size() < 2) {
        return false;
    }
    const fs::path path = pathOf(key);
    std::error_code error;
    fs::create_directories(path.parent_path(), error);
    if (error) {
        return false;
    }
    QImage image = thumbnail;
    if (image.width() > maxEdge || image.height() > maxEdge) {
        image = image.scaled(maxEdge, maxEdge, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    // JPEG has no alpha.
    image = image.convertToFormat(QImage::Format_RGB888);
    QSaveFile file(qtString(path));
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    if (!image.save(&file, "JPEG", jpegQuality)) {
        file.cancelWriting();
        return false;
    }
    return file.commit();
}

std::optional<SnapshotThumbnail> ThumbnailCache::loadSnapshot(const std::string& key) const {
    if (key.size() < 2) {
        return std::nullopt;
    }
    const fs::path path = pathOf(key);
    QFile file(qtString(path));
    if (!file.exists()) {
        return std::nullopt;
    }
    // Larger than the limit is damaged by definition; one byte more is read to tell.
    const QByteArray bytes = file.open(QIODevice::ReadOnly)
                                 ? file.read(maximumSnapshotThumbnailBytes + 1)
                                 : QByteArray{};
    file.close();
    SnapshotThumbnail thumbnail;
    const auto* begin = reinterpret_cast<const std::byte*>(bytes.constData());
    thumbnail.jpeg.assign(begin, begin + bytes.size());
    thumbnail.renderKey = key;
    try {
        validate(thumbnail);
        // The header alone does not tell a body that is cut off.
        if (QImage image; !image.loadFromData(bytes, "JPEG") || image.isNull()) {
            throw std::invalid_argument("The cached snapshot thumbnail does not decode");
        }
    } catch (const std::invalid_argument&) {
        std::error_code ignored;
        fs::remove(path, ignored);
        return std::nullopt;
    }
    touch(qtString(path));
    return thumbnail;
}

bool ThumbnailCache::storeSnapshot(const SnapshotThumbnail& thumbnail) const {
    try {
        validate(thumbnail);
    } catch (const std::invalid_argument&) {
        return false;
    }
    if (thumbnail.renderKey.size() < 2) {
        return false;
    }
    const fs::path path = pathOf(thumbnail.renderKey);
    std::error_code error;
    fs::create_directories(path.parent_path(), error);
    if (error) {
        return false;
    }
    QSaveFile file(qtString(path));
    if (!file.open(QIODevice::WriteOnly) ||
        file.write(reinterpret_cast<const char*>(thumbnail.jpeg.data()),
                   static_cast<qint64>(thumbnail.jpeg.size())) !=
            static_cast<qint64>(thumbnail.jpeg.size())) {
        file.cancelWriting();
        return false;
    }
    return file.commit();
}

namespace {

/// @brief One file of the cache.
struct Entry {
    fs::path path;
    std::uint64_t size = 0;
    fs::file_time_type used;
};

/// @brief Lists the files under a root; the JPEGs, and apart from them the leftovers.
void scan(const fs::path& root, std::vector<Entry>& entries, std::vector<fs::path>& leftovers) {
    std::error_code error;
    for (fs::recursive_directory_iterator
             it(root, fs::directory_options::skip_permission_denied, error),
         end;
         !error && it != end; it.increment(error)) {
        std::error_code entryError;
        if (!it->is_regular_file(entryError)) {
            continue;
        }
        if (it->path().extension() != ".jpg") {
            // QSaveFile's temporary files are named after the entry, with a suffix.
            if (it->path().filename().string().find(".jpg") != std::string::npos) {
                leftovers.push_back(it->path());
            }
            continue;
        }
        const auto size = it->file_size(entryError);
        const auto time = it->last_write_time(entryError);
        if (!entryError) {
            entries.push_back({it->path(), size, time});
        }
    }
}

} // namespace

int ThumbnailCache::prune() const {
    std::vector<Entry> entries;
    std::vector<fs::path> leftovers;
    scan(root_, entries, leftovers);
    std::error_code ignored;
    const auto stale = fs::file_time_type::clock::now() - std::chrono::hours(1);
    for (const fs::path& leftover : leftovers) {
        // A recent one may be a write in progress.
        if (fs::last_write_time(leftover, ignored) < stale) {
            fs::remove(leftover, ignored);
        }
    }
    std::uint64_t total = 0;
    for (const Entry& entry : entries) {
        total += entry.size;
    }
    if (total <= capBytes_) {
        return 0;
    }
    std::ranges::sort(entries, {}, &Entry::used);
    int removed = 0;
    for (const Entry& entry : entries) {
        if (total <= capBytes_) {
            break;
        }
        if (fs::remove(entry.path, ignored)) {
            total -= entry.size;
            ++removed;
        }
    }
    return removed;
}

std::uint64_t ThumbnailCache::sizeBytes() const {
    std::vector<Entry> entries;
    std::vector<fs::path> leftovers;
    scan(root_, entries, leftovers);
    std::uint64_t total = 0;
    for (const Entry& entry : entries) {
        total += entry.size;
    }
    return total;
}

} // namespace arraw::app
