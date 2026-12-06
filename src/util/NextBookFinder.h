#pragma once

#include <string>
#include <vector>

namespace NextBookFinder {

// Collects up to maxCount book files that order after currentBookPath's filename
// (natural sort, same ordering as the file browser) within the same folder.
// Returns bare filenames in sorted order; the current file itself is excluded.
// Single directory pass keeping only the maxCount best matches, so memory stays
// bounded regardless of folder size.
std::vector<std::string> findNextBooks(const std::string& currentBookPath, size_t maxCount);

// Nearest shelf sibling in the same folder (EPUB, TXT, Markdown, or XTC).
// `previous` walks toward the start of the natural sort. Wraps at both ends.
// Empty when there is no other book. Keeps at most two names in one directory pass.
std::string findNeighborBook(const std::string& currentBookPath, bool previous);

// Sibling directory of the current file's folder. `previous` walks toward the
// start of the natural sort. Skips hidden directories and directories with no
// shelf book directly inside. Wraps: past the last folder comes the first.
// A book that sits on the volume root is not in a stack, so the forward walk
// starts at the first qualifying root folder and the backward walk at the last.
// Empty when no qualifying folder exists. One directory open at a time.
std::string findNeighborFolder(const std::string& currentBookPath, bool previous);

// Lowest shelf filename in `folder`, natural sort. Empty when the folder has
// none. One directory pass, one retained name.
std::string findFirstShelfBook(const std::string& folder);

}  // namespace NextBookFinder
