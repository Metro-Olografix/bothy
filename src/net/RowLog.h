// RowLog — how much of a batch of rows reached the file (app/ToolsLog, D45). Standard C++, tested in tests/host/test_net_events.cpp.
#pragma once

#include <algorithm>
#include <cstddef>
#include <string>

namespace bothy::net {

// `rows`: complete lines, appended to a file of which `landed` bytes of them were found afterwards. Returns how many
// bytes are done with: up to the end of the last complete row. The rest is written again.
inline size_t rowsDone(const std::string& rows, size_t landed) {
    landed = std::min(landed, rows.size());
    if (!landed) return 0;
    const size_t nl = rows.rfind('\n', landed - 1);
    return nl == std::string::npos ? 0 : nl + 1;
}

}  // namespace bothy::net
