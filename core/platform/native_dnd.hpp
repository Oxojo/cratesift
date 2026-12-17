#pragma once

#include <string>
#include <vector>

namespace cratesift::platform {

// Starts a native outbound file drag session. Blocks on Windows until the drag ends
// (which is the normal OLE DoDragDrop behavior on the UI thread).
bool startFileDrag(void* native_window_handle, const std::vector<std::string>& utf8_paths, bool copy);

} // namespace cratesift::platform
