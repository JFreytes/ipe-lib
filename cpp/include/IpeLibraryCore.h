#ifndef IPE_LIBRARY_CORE_H
#define IPE_LIBRARY_CORE_H

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace ipe_library {

struct DropPacket {
    std::string pngPath;
};

enum class DropScaleMode {
    Manual,
    FitReference,
};

struct LibraryRoot {
    std::string name;
    std::string path;
    bool favorite = false;
    std::int32_t recentOrder = 0;
};

struct DocumentSummary {
    std::string path;
    std::int32_t pages = 0;
    std::int32_t page = 1;
    std::int32_t visibleObjects = 0;
};

DropPacket createDropPacket(
    const std::string& source,
    std::int32_t page,
    std::int32_t scalePercent,
    const std::string& directory,
    DropScaleMode scaleMode = DropScaleMode::Manual);

DocumentSummary summarizeXmlDocument(const std::string& path);

std::optional<std::string> findIpeRenderer(
    const std::string& ipeBinDirectory,
    const std::vector<std::string>& pathDirectories);

std::optional<std::string> findIpeletDirectory(
    const std::string& ipeBinDirectory);

std::string installIpelet(
    const std::string& ipeBinDirectory,
    const std::string& bundledIpelet);

std::string readIpeBinDirectory(const std::string& configFile);

void saveIpeBinDirectory(const std::string& configFile, const std::string& directory);

std::string normalizeLibraryPath(const std::string& path);

std::vector<LibraryRoot> loadLibraries(const std::string& settingsFile);

void saveLibraries(
    const std::string& settingsFile,
    const std::vector<LibraryRoot>& roots);

std::vector<std::string> findDrawings(
    const std::string& libraryPath,
    const std::string& selectedFolder,
    const std::string& search,
    bool recursive);

}

#endif
