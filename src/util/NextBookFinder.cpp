#include "NextBookFinder.h"

#include <FsHelpers.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <string_view>

#include "CrossPointSettings.h"

namespace {
constexpr size_t NAME_BUFFER_SIZE = 500;

bool isSupportedBookFile(const std::string_view name) {
  // Formats ReaderActivity can open (bmp is a viewer, not a book, so it is excluded)
  return FsHelpers::hasShelfBookExtension(name);
}
}  // namespace

std::vector<std::string> NextBookFinder::findNextBooks(const std::string& currentBookPath, const size_t maxCount) {
  std::vector<std::string> result;
  if (maxCount == 0 || currentBookPath.empty()) {
    return result;
  }

  const std::string folder = FsHelpers::extractFolderPath(currentBookPath);
  const auto lastSlash = currentBookPath.find_last_of('/');
  const std::string currentName =
      lastSlash == std::string::npos ? currentBookPath : currentBookPath.substr(lastSlash + 1);

  auto dir = Storage.open(folder.c_str());
  if (!dir || !dir.isDirectory()) {
    LOG_ERR("NBF", "Cannot open folder: %s", folder.c_str());
    return result;
  }
  dir.rewindDirectory();

  const auto nameBuffer = makeUniqueNoThrow<char[]>(NAME_BUFFER_SIZE);
  if (!nameBuffer) {
    LOG_ERR("NBF", "OOM: %d bytes", static_cast<int>(NAME_BUFFER_SIZE));
    dir.close();
    return result;
  }

  // Heap use is bounded: at most maxCount+1 short filename strings live at once (the
  // file browser holds a whole folder in the same std::string form). A failed
  // allocation here would abort like any STL growth in this codebase; the reserve
  // below makes vector growth a single up-front allocation.
  result.reserve(maxCount + 1);
  const auto less = [](const std::string& a, const std::string& b) { return FsHelpers::naturalLess(a, b); };

  for (auto file = dir.openNextFile(); file; file = dir.openNextFile()) {
    if (file.isDirectory()) {
      continue;
    }
    file.getName(nameBuffer.get(), NAME_BUFFER_SIZE);
    if (!SETTINGS.showHiddenFiles && nameBuffer[0] == '.') {
      continue;
    }
    if (!isSupportedBookFile(nameBuffer.get())) {
      continue;
    }
    std::string name{nameBuffer.get()};
    // Keep only files ordering strictly after the current one; equal names (the book
    // itself, or a case-variant of it) compare "not less" both ways and drop out here.
    if (!FsHelpers::naturalLess(currentName, name)) {
      continue;
    }
    // Bounded insertion sort: keep the maxCount lowest-ordering candidates
    if (result.size() >= maxCount && !less(name, result.back())) {
      continue;
    }
    const auto pos = std::lower_bound(result.begin(), result.end(), name, less);
    result.insert(pos, std::move(name));
    if (result.size() > maxCount) {
      result.pop_back();
    }
  }
  dir.close();

  return result;
}

std::string NextBookFinder::findNeighborBook(const std::string& currentBookPath, const bool previous) {
  std::string best;
  std::string wrap;
  if (currentBookPath.empty()) return best;

  const std::string folder = FsHelpers::extractFolderPath(currentBookPath);
  const auto lastSlash = currentBookPath.find_last_of('/');
  const std::string currentName =
      lastSlash == std::string::npos ? currentBookPath : currentBookPath.substr(lastSlash + 1);

  auto dir = Storage.open(folder.c_str());
  if (!dir || !dir.isDirectory()) {
    LOG_ERR("NBF", "Cannot open folder: %s", folder.c_str());
    return best;
  }
  dir.rewindDirectory();

  const auto nameBuffer = makeUniqueNoThrow<char[]>(NAME_BUFFER_SIZE);
  if (!nameBuffer) {
    LOG_ERR("NBF", "OOM: %d bytes", static_cast<int>(NAME_BUFFER_SIZE));
    dir.close();
    return best;
  }

  const auto before = [previous](const std::string& a, const std::string& b) {
    return previous ? FsHelpers::naturalLess(b, a) : FsHelpers::naturalLess(a, b);
  };
  for (auto file = dir.openNextFile(); file; file = dir.openNextFile()) {
    if (file.isDirectory()) continue;
    file.getName(nameBuffer.get(), NAME_BUFFER_SIZE);
    if (!SETTINGS.showHiddenFiles && nameBuffer[0] == '.') continue;
    if (!FsHelpers::hasShelfBookExtension(nameBuffer.get())) continue;
    const std::string name{nameBuffer.get()};
    if (before(currentName, name)) {
      if (best.empty() || before(name, best)) best = name;
    } else if (before(name, currentName)) {
      if (wrap.empty() || before(name, wrap)) wrap = name;
    }
  }
  dir.close();
  return best.empty() ? std::move(wrap) : std::move(best);
}

namespace {

std::string joinChild(const std::string& folder, const std::string& name) {
  if (folder == "/") return "/" + name;
  return folder + "/" + name;
}

// Nearest directory name on one side of `cursor`. One pass, one retained name.
std::string nearestDirectory(const std::string& parent, const std::string& cursor, const bool previous,
                             char* nameBuffer) {
  std::string best;
  auto dir = Storage.open(parent.c_str());
  if (!dir || !dir.isDirectory()) {
    LOG_ERR("NBF", "Cannot open folder: %s", parent.c_str());
    return best;
  }
  dir.rewindDirectory();

  for (auto file = dir.openNextFile(); file; file = dir.openNextFile()) {
    if (!file.isDirectory()) continue;
    file.getName(nameBuffer, NAME_BUFFER_SIZE);
    if (!SETTINGS.showHiddenFiles && nameBuffer[0] == '.') continue;
    const std::string name{nameBuffer};
    if (previous) {
      if (!FsHelpers::naturalLess(name, cursor)) continue;
      if (best.empty() || FsHelpers::naturalLess(best, name)) best = name;
    } else {
      if (!FsHelpers::naturalLess(cursor, name)) continue;
      if (best.empty() || FsHelpers::naturalLess(name, best)) best = name;
    }
  }
  dir.close();
  return best;
}

bool directoryHasShelfBook(const std::string& folder, char* nameBuffer) {
  auto dir = Storage.open(folder.c_str());
  if (!dir || !dir.isDirectory()) return false;
  dir.rewindDirectory();
  bool found = false;
  for (auto file = dir.openNextFile(); file; file = dir.openNextFile()) {
    if (file.isDirectory()) continue;
    file.getName(nameBuffer, NAME_BUFFER_SIZE);
    if (!SETTINGS.showHiddenFiles && nameBuffer[0] == '.') continue;
    if (!FsHelpers::hasShelfBookExtension(nameBuffer)) continue;
    found = true;
    break;
  }
  dir.close();
  return found;
}

// Next qualifying directory strictly on one side of `cursor`. `stopName` is
// skipped so a wrap does not return the folder the walk started in. The listing
// is finite and each step moves strictly along the sort, so the walk ends.
std::string qualifyingDirectory(const std::string& parent, std::string cursor, const bool previous,
                                const std::string& stopName, char* nameBuffer) {
  for (;;) {
    const std::string name = nearestDirectory(parent, cursor, previous, nameBuffer);
    if (name.empty()) return {};
    cursor = name;
    if (!stopName.empty() && name == stopName) continue;
    const std::string path = joinChild(parent, name);
    if (directoryHasShelfBook(path, nameBuffer)) return path;
  }
}

// Greatest directory name under `parent`. One pass, one retained name. Used to
// restart a backward wrap without a sentinel that natural sort could still pass.
std::string lastDirectory(const std::string& parent, char* nameBuffer) {
  std::string last;
  auto dir = Storage.open(parent.c_str());
  if (!dir || !dir.isDirectory()) {
    LOG_ERR("NBF", "Cannot open folder: %s", parent.c_str());
    return last;
  }
  dir.rewindDirectory();
  for (auto file = dir.openNextFile(); file; file = dir.openNextFile()) {
    if (!file.isDirectory()) continue;
    file.getName(nameBuffer, NAME_BUFFER_SIZE);
    if (!SETTINGS.showHiddenFiles && nameBuffer[0] == '.') continue;
    const std::string name{nameBuffer};
    if (last.empty() || FsHelpers::naturalLess(last, name)) last = name;
  }
  dir.close();
  return last;
}

}  // namespace

std::string NextBookFinder::findNeighborFolder(const std::string& currentBookPath, const bool previous) {
  if (currentBookPath.empty()) return {};

  const std::string folder = FsHelpers::extractFolderPath(currentBookPath);
  const bool atRoot = folder == "/";
  const std::string parent = atRoot ? std::string("/") : FsHelpers::extractFolderPath(folder);
  std::string currentName;
  if (!atRoot) {
    const auto lastSlash = folder.find_last_of('/');
    currentName = lastSlash == std::string::npos ? folder : folder.substr(lastSlash + 1);
  }

  const auto nameBuffer = makeUniqueNoThrow<char[]>(NAME_BUFFER_SIZE);
  if (!nameBuffer) {
    LOG_ERR("NBF", "OOM: %d bytes", static_cast<int>(NAME_BUFFER_SIZE));
    return {};
  }

  // A file on the volume root has no current stack. Forward starts at the first
  // qualifying root folder. Backward starts at the last one, below.
  if (!(atRoot && previous)) {
    const std::string side = qualifyingDirectory(parent, currentName, previous, "", nameBuffer.get());
    if (!side.empty()) return side;
    if (currentName.empty()) return {};
  }

  if (!previous) {
    return qualifyingDirectory(parent, "", false, currentName, nameBuffer.get());
  }

  const std::string last = lastDirectory(parent, nameBuffer.get());
  if (last.empty() || last == currentName) return {};
  const std::string lastPath = joinChild(parent, last);
  if (directoryHasShelfBook(lastPath, nameBuffer.get())) return lastPath;
  return qualifyingDirectory(parent, last, true, currentName, nameBuffer.get());
}

std::string NextBookFinder::findFirstShelfBook(const std::string& folder) {
  std::string best;
  if (folder.empty()) return best;

  auto dir = Storage.open(folder.c_str());
  if (!dir || !dir.isDirectory()) {
    LOG_ERR("NBF", "Cannot open folder: %s", folder.c_str());
    return best;
  }
  dir.rewindDirectory();

  const auto nameBuffer = makeUniqueNoThrow<char[]>(NAME_BUFFER_SIZE);
  if (!nameBuffer) {
    LOG_ERR("NBF", "OOM: %d bytes", static_cast<int>(NAME_BUFFER_SIZE));
    dir.close();
    return best;
  }

  for (auto file = dir.openNextFile(); file; file = dir.openNextFile()) {
    if (file.isDirectory()) continue;
    file.getName(nameBuffer.get(), NAME_BUFFER_SIZE);
    if (!SETTINGS.showHiddenFiles && nameBuffer[0] == '.') continue;
    if (!FsHelpers::hasShelfBookExtension(nameBuffer.get())) continue;
    const std::string name{nameBuffer.get()};
    if (best.empty() || FsHelpers::naturalLess(name, best)) best = name;
  }
  dir.close();
  return best;
}
