#pragma once

#include <functional>
#include <string>

namespace cratesift::platform {

// Opens a native folder picker on a background thread. callback receives UTF-8 path
// or an empty string if cancelled. The callback runs on a worker thread, so callers
// should marshal results to their UI thread.
void chooseFolderAsync(std::function<void(std::string)> callback);

} // namespace cratesift::platform
