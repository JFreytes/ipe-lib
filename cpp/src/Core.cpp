#include "IpeLibraryCore.h"

#include <QDir>
#include <QDomDocument>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStringConverter>
#include <QUuid>

#include <chrono>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <map>
#include <stdexcept>

namespace ipe_library {

namespace fs = std::filesystem;

namespace {

std::filesystem::path toPath(const std::string& value) {
    return std::filesystem::u8path(value);
}

QString normalizeSearchText(const std::string& value) {
    QString text = QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
    return text.replace('_', ' ').simplified().toCaseFolded();
}

void requireScale(std::int32_t scalePercent) {
    if (scalePercent < 1 || scalePercent > 1000) {
        throw std::invalid_argument("Scale must be between 1% and 1000%");
    }
}

}

DropPacket createDropPacket(
    const std::string& source,
    std::int32_t page,
    std::int32_t scalePercent,
    const std::string& directory,
    DropScaleMode scaleMode) {
    requireScale(scalePercent);
    if (page < 1) {
        throw std::invalid_argument("Page must be positive");
    }
    if (scaleMode != DropScaleMode::Manual &&
        scaleMode != DropScaleMode::FitReference) {
        throw std::invalid_argument("Invalid drop scale mode");
    }

    std::filesystem::path sourcePath = toPath(source);
    if (!std::filesystem::is_regular_file(sourcePath)) {
        throw std::invalid_argument("Choose an existing drawing using an absolute path");
    }
    if (!sourcePath.is_absolute()) {
        throw std::invalid_argument("Source drawing must use an absolute path");
    }
    if (source.find('\n') != std::string::npos || source.find('\r') != std::string::npos) {
        throw std::invalid_argument("Source drawing path must not contain a line break");
    }

    std::filesystem::path dropDirectory = toPath(directory);
    std::filesystem::create_directories(dropDirectory);
    QString uuid = QUuid::createUuid().toString(QUuid::WithoutBraces).remove('-');
    std::filesystem::path prefix = dropDirectory / ("figure-" + uuid.toStdString());
    std::filesystem::path pngPath = prefix;
    pngPath += ".png";
    std::filesystem::path metadataPath = prefix;
    metadataPath += ".txt";

    QString pngName = QString::fromUtf8(pngPath.u8string().c_str());
    QImage image(1, 1, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    QSaveFile pngFile(pngName);
    if (!pngFile.open(QIODevice::WriteOnly) || !image.save(&pngFile, "PNG") || !pngFile.commit()) {
        throw std::runtime_error("Cannot write drop image: " + pngFile.errorString().toStdString());
    }
    try {
        QSaveFile metadata(QString::fromUtf8(metadataPath.u8string().c_str()));
        QByteArray contents;
        if (scaleMode == DropScaleMode::FitReference) {
            contents = QByteArray("ipe-library-drop-v3\n") +
                QByteArray::fromStdString(sourcePath.u8string()) + '\n' +
                QByteArray::number(page) + '\n' + QByteArray::number(scalePercent) +
                "\nfit-reference\n";
        } else {
            contents = QByteArray("ipe-library-drop-v2\n") +
                QByteArray::fromStdString(sourcePath.u8string()) + '\n' +
                QByteArray::number(page) + '\n' + QByteArray::number(scalePercent) + '\n';
        }
        if (!metadata.open(QIODevice::WriteOnly) ||
            metadata.write(contents) != contents.size() || !metadata.commit()) {
            throw std::runtime_error("Cannot write drop metadata: " + metadata.errorString().toStdString());
        }
    } catch (...) {
        QFile::remove(pngName);
        throw;
    }

    return { pngPath.u8string() };
}

DocumentSummary summarizeXmlDocument(const std::string& path) {
    QFile file(QString::fromUtf8(path.c_str()));
    if (!file.open(QIODevice::ReadOnly)) {
        throw std::runtime_error("Cannot open Ipe document");
    }

    QDomDocument document;
    QString error;
    if (!document.setContent(&file, true, &error)) {
        throw std::runtime_error(error.toStdString());
    }

    QDomNodeList pages = document.elementsByTagName("page");
    DocumentSummary summary;
    summary.path = path;
    summary.pages = static_cast<std::int32_t>(pages.count());

    if (pages.isEmpty()) {
        return summary;
    }

    QDomElement page = pages.item(0).toElement();
    QStringList visibleLayers;
    QDomElement view = page.firstChildElement("view");
    if (!view.isNull()) {
        visibleLayers = view.attribute("layers").split(' ', Qt::SkipEmptyParts);
    }

    for (QDomElement child = page.firstChildElement(); !child.isNull(); child = child.nextSiblingElement()) {
        QString layer = child.attribute("layer");
        if (!view.isNull() && !visibleLayers.contains(layer)) {
            continue;
        }
        if (child.tagName() == "path" || child.tagName() == "text" ||
            child.tagName() == "image" || child.tagName() == "group") {
            ++summary.visibleObjects;
        }
    }

    return summary;
}

std::optional<std::string> findIpeRenderer(
    const std::string& ipeBinDirectory,
    const std::vector<std::string>& pathDirectories) {
    if (!ipeBinDirectory.empty()) {
        const auto directory = toPath(ipeBinDirectory);
        for (const auto& candidate : {directory / "iperender.exe", directory / "bin" / "iperender.exe"}) {
            std::error_code error;
            if (std::filesystem::is_regular_file(candidate, error)) return candidate.u8string();
        }
    }
    for (const std::string& directory : pathDirectories) {
        std::filesystem::path candidate = toPath(directory) / "iperender.exe";
        std::error_code error;
        if (std::filesystem::is_regular_file(candidate, error)) {
            return candidate.u8string();
        }
    }
    return std::nullopt;
}

std::optional<std::string> findIpeletDirectory(
    const std::string& ipeBinDirectory) {
    if (ipeBinDirectory.empty()) return std::nullopt;

    fs::path bin = toPath(ipeBinDirectory);
    fs::path root = bin.parent_path();
    for (const fs::path& candidate : {bin / "ipelets", root / "ipelets"}) {
        std::error_code error;
        if (fs::is_directory(candidate, error)) {
            return candidate.u8string();
        }
    }
    for (const fs::path& base : {root / "lib" / "ipe", root / "share" / "ipe"}) {
        std::error_code error;
        if (!fs::is_directory(base, error)) continue;
        for (auto& entry : fs::directory_iterator(base, error)) {
            if (error) break;
            if (!entry.is_directory()) continue;
            fs::path ipelets = entry.path() / "ipelets";
            if (fs::is_directory(ipelets, error)) return ipelets.u8string();
        }
    }
    return std::nullopt;
}

std::string installIpelet(
    const std::string& ipeBinDirectory,
    const std::string& bundledIpelet) {
    fs::path source = toPath(bundledIpelet);
    std::error_code error;
    if (!fs::is_regular_file(source, error)) {
        throw std::runtime_error("Bundled Ipelet was not found.");
    }
    if (ipeBinDirectory.empty()) {
        throw std::invalid_argument("Select an Ipe bin folder before installing the Ipelet.");
    }

    fs::path bin = toPath(ipeBinDirectory);
    fs::path root = bin.parent_path();
    fs::path destination;
    if (auto found = findIpeletDirectory(ipeBinDirectory)) {
        destination = fs::u8path(*found);
    } else {
        fs::path rootIpelets = root / "ipelets";
        fs::create_directories(rootIpelets, error);
        if (error) throw std::runtime_error("Cannot create the Ipelets directory: " + error.message());
        destination = rootIpelets;
    }

    fs::create_directories(destination, error);
    if (error) throw std::runtime_error("Cannot access the Ipelets directory: " + error.message());
    fs::path target = destination / source.filename();
    fs::copy_file(source, target, fs::copy_options::overwrite_existing, error);
    if (error) throw std::runtime_error("Cannot copy the Ipelet: " + error.message());
    return target.u8string();
}

namespace {
struct IpeConfig {
    QStringList lines;
    qsizetype section = -1;
    qsizetype key = -1;
    QStringConverter::Encoding encoding = QStringConverter::Utf8;
    bool bom = false;
};

IpeConfig loadIpeConfig(const std::string& configFile) {
    QFile file(QString::fromUtf8(configFile.c_str()));
    if (!file.exists()) {
        return {};
    }
    if (!file.open(QIODevice::ReadOnly)) {
        throw std::runtime_error(("Cannot read Ipe configuration: " + file.errorString()).toStdString());
    }

    IpeConfig config;
    const QByteArray bytes = file.readAll();
    const auto encoding = QStringConverter::encodingForData(bytes);
    config.encoding = encoding.value_or(QStringConverter::Utf8);
    config.bom = encoding.has_value();
    QStringDecoder decoder(config.encoding, QStringConverter::Flag::Stateless);
    const QString text = decoder.decode(bytes);
    if (file.error() != QFileDevice::NoError || decoder.hasError()) {
        throw std::runtime_error("Cannot read ipe-library.ini");
    }
    config.lines = text.split('\n');
    bool inIpeSection = false;
    for (qsizetype i = 0; i < config.lines.size(); ++i) {
        const QString line = config.lines.at(i).trimmed();
        if (line.isEmpty() || line.startsWith(';') || line.startsWith('#')) {
            continue;
        }
        if (line.startsWith('[')) {
            const auto end = line.indexOf(']');
            const QString suffix = line.mid(end + 1).trimmed();
            if (end < 0 || (!suffix.isEmpty() && !suffix.startsWith(';') && !suffix.startsWith('#'))) {
                throw std::runtime_error("Invalid section header in ipe-library.ini");
            }
            inIpeSection = line.mid(1, end - 1).trimmed().compare("Ipe", Qt::CaseInsensitive) == 0;
            if (inIpeSection) config.section = i;
            continue;
        }
        const auto equals = line.indexOf('=');
        if (inIpeSection && equals >= 0 &&
            line.left(equals).trimmed().compare("IpeBinDir", Qt::CaseInsensitive) == 0) {
            if (config.key >= 0) {
                throw std::runtime_error("IpeBinDir is specified more than once in ipe-library.ini");
            }
            config.key = i;
        }
    }
    return config;
}
}

std::string readIpeBinDirectory(const std::string& configFile) {
    const auto config = loadIpeConfig(configFile);
    if (config.key < 0) return {};
    const QString& line = config.lines.at(config.key);
    QString value = line.mid(line.indexOf('=') + 1).trimmed();
    if (value.size() >= 2 && value.startsWith('"') && value.endsWith('"')) {
        value = value.mid(1, value.size() - 2);
    }
    if (!value.isEmpty() && QDir::isRelativePath(value)) {
        value = QFileInfo(QString::fromStdString(configFile)).dir().absoluteFilePath(value);
    }
    return value.toUtf8().toStdString();
}

void saveIpeBinDirectory(const std::string& configFile, const std::string& directory) {
    auto config = loadIpeConfig(configFile);
    const QString entry = "IpeBinDir=" + QDir::toNativeSeparators(QString::fromStdString(directory));
    // Keep existing line endings, comments and unrelated sections intact.
    auto& lines = config.lines;
    const QString cr = lines.size() < 2 || lines.first().endsWith('\r') ? "\r" : "";
    if (config.key >= 0) {
        QString& line = lines[config.key];
        line = entry + (line.endsWith('\r') ? "\r" : "");
    } else if (config.section >= 0 && config.section + 1 < lines.size()) {
        lines.insert(config.section + 1, entry + cr);
    } else {
        if (!lines.isEmpty() && lines.last().isEmpty()) lines.removeLast();
        if (!lines.isEmpty() && !lines.last().endsWith('\r')) lines.last() += cr;
        if (config.section < 0) lines << "[Ipe]" + cr;
        lines << entry + cr << "";
    }
    QStringEncoder encoder(config.encoding, config.bom
        ? QStringConverter::Flag::WriteBom : QStringConverter::Flag::Default);
    const QByteArray bytes = encoder.encode(lines.join('\n'));
    QSaveFile output(QString::fromStdString(configFile));
    if (!output.open(QIODevice::WriteOnly) || output.write(bytes) != bytes.size() || !output.commit()) {
        throw std::runtime_error(("Cannot write ipe-library.ini: " + output.errorString()).toStdString());
    }
}

std::string normalizeLibraryPath(const std::string& path) {
    if (path.empty()) {
        throw std::invalid_argument("Enter a library folder path");
    }
    std::filesystem::path full = std::filesystem::absolute(toPath(path));
    full = std::filesystem::weakly_canonical(full);
    std::string result = full.u8string();
    if (result.size() > 3) {
        while (!result.empty() && (result.back() == '\\' || result.back() == '/')) {
            result.pop_back();
        }
    }
    return result;
}

std::string normalizeForKey(const std::string& path) {
    std::string result = normalizeLibraryPath(path);
    std::transform(result.begin(), result.end(), result.begin(),
        [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
    return result;
}

std::vector<LibraryRoot> loadLibraries(const std::string& settingsFile) {
    std::vector<LibraryRoot> roots;
    if (!std::filesystem::exists(toPath(settingsFile))) {
        return roots;
    }

    QFile file(QString::fromUtf8(settingsFile.c_str()));
    if (!file.open(QIODevice::ReadOnly)) {
        throw std::runtime_error("Cannot open library settings");
    }

    QDomDocument document;
    QString error;
    if (!document.setContent(&file, true, &error)) {
        throw std::invalid_argument(error.toStdString());
    }
    if (document.documentElement().tagName() != "libraries") {
        throw std::invalid_argument("Invalid library settings");
    }

    std::map<std::string, std::size_t> byPath;
    QDomElement element = document.documentElement().firstChildElement("library");
    while (!element.isNull()) {
        QString name = element.attribute("name").trimmed();
        QString path = element.attribute("path").trimmed();
        if (name.isEmpty() || path.isEmpty()) {
            throw std::invalid_argument("Invalid library entry in settings");
        }
        std::string normalized = normalizeLibraryPath(path.toStdString());
        std::string key = normalizeForKey(normalized);
        bool favorite = element.attribute("favorite", "false").toLower() == "true";
        bool recentOk = true;
        std::int32_t recent = element.attribute("recent", "0").toInt(&recentOk);
        if (!recentOk || recent < 0) {
            throw std::invalid_argument("Invalid shortcut state");
        }

        auto found = byPath.find(key);
        if (found == byPath.end()) {
            byPath.emplace(key, roots.size());
            roots.push_back({ name.toStdString(), normalized, favorite, recent });
        } else {
            LibraryRoot& existing = roots[found->second];
            existing.favorite = existing.favorite || favorite;
            existing.recentOrder = std::max(existing.recentOrder, recent);
        }
        element = element.nextSiblingElement("library");
    }
    return roots;
}

void saveLibraries(
    const std::string& settingsFile,
    const std::vector<LibraryRoot>& roots) {
    std::filesystem::path destination = toPath(settingsFile);
    std::filesystem::create_directories(destination.parent_path());
    QDomDocument document;
    QDomElement libraries = document.createElement("libraries");
    document.appendChild(libraries);
    for (const LibraryRoot& root : roots) {
        QDomElement library = document.createElement("library");
        library.setAttribute("name", QString::fromUtf8(root.name.c_str()));
        library.setAttribute("path", QString::fromUtf8(root.path.c_str()));
        library.setAttribute("favorite", root.favorite ? "true" : "false");
        library.setAttribute("recent", QString::number(root.recentOrder));
        libraries.appendChild(library);
    }

    QSaveFile file(QString::fromUtf8(settingsFile.c_str()));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        throw std::runtime_error("Cannot create library settings");
    }
    QByteArray data = document.toByteArray(2);
    if (file.write(data) != data.size() || !file.commit()) {
        throw std::runtime_error("Cannot replace library settings");
    }
}

std::vector<std::string> findDrawings(
    const std::string& libraryPath,
    const std::string& selectedFolder,
    const std::string& search,
    bool recursive) {
    std::vector<std::string> drawings;
    std::filesystem::path start = recursive
        ? toPath(libraryPath)
        : toPath(selectedFolder);
    if (!std::filesystem::exists(start)) {
        return drawings;
    }

    const QString normalizedSearch = normalizeSearchText(search);

    auto visit = [&](const std::filesystem::path& folder) {
        std::error_code error;
        for (std::filesystem::directory_iterator iterator(folder, error), end; iterator != end; iterator.increment(error)) {
            if (error) {
                break;
            }
            const std::filesystem::directory_entry& entry = *iterator;
            std::error_code statusError;
            if (entry.is_directory(statusError)) {
                continue;
            }
            std::string extension = entry.path().extension().u8string();
            std::transform(extension.begin(), extension.end(), extension.begin(),
                [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
            if (extension != ".ipe" && extension != ".xml" && extension != ".pdf") {
                continue;
            }
            QString name = normalizeSearchText(entry.path().filename().u8string());
            if (normalizedSearch.isEmpty() || name.contains(normalizedSearch)) {
                drawings.push_back(entry.path().u8string());
            }
        }
        std::sort(drawings.begin(), drawings.end(),
            [](const std::string& left, const std::string& right) {
                return left < right;
            });
    };

    if (!recursive) {
        visit(start);
        return drawings;
    }

    std::error_code error;
    for (std::filesystem::recursive_directory_iterator iterator(start, error), end; iterator != end; iterator.increment(error)) {
        if (error) {
            error.clear();
            continue;
        }
        std::error_code statusError;
        if (iterator->is_symlink(statusError)) {
            iterator.disable_recursion_pending();
            continue;
        }
        if (iterator.depth() > 0) {
            std::string name = iterator->path().filename().u8string();
            if (!name.empty() && name[0] == '.') {
                iterator.disable_recursion_pending();
                continue;
            }
        }
        if (iterator->is_directory(error)) {
            continue;
        }
        std::string extension = iterator->path().extension().u8string();
        std::transform(extension.begin(), extension.end(), extension.begin(),
            [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
        if (extension != ".ipe" && extension != ".xml" && extension != ".pdf") {
            continue;
        }
        QString name = normalizeSearchText(iterator->path().filename().u8string());
        if (normalizedSearch.isEmpty() || name.contains(normalizedSearch)) {
            drawings.push_back(iterator->path().u8string());
        }
    }
    std::sort(drawings.begin(), drawings.end());
    return drawings;
}
}
