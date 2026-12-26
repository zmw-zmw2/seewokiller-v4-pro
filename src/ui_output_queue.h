#pragma once

#include <cstddef>
#include <list>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

struct UiOutputSlice {
    std::list<std::string> lines;
    std::optional<int> progress;
};

// Producers own no window handles; only the UI thread consumes the queue.
class UiOutputQueue {
public:
    void append(std::string text) {
        std::lock_guard lock(m_mutex);
        m_lines.push_back(std::move(text));
    }

    void setProgress(int value) {
        std::lock_guard lock(m_mutex);
        m_progress = value;
    }

    UiOutputSlice take() {
        constexpr std::size_t maxLines = 128;
        constexpr std::size_t maxBytes = 256 * 1024;
        UiOutputSlice slice;
        std::lock_guard lock(m_mutex);
        std::size_t lines = 0, bytes = 0;
        auto end = m_lines.begin();
        // Let one oversized entry through intact so it cannot stall the queue.
        while (end != m_lines.end() && lines < maxLines && (lines == 0 || bytes < maxBytes)) {
            const auto n = end->size();
            if (lines != 0 && n > maxBytes - bytes) break;
            bytes += n;
            ++lines;
            ++end;
        }
        slice.lines.splice(slice.lines.end(), m_lines, m_lines.begin(), end);
        slice.progress = std::exchange(m_progress, std::nullopt);
        return slice;
    }

    void clear() {
        std::lock_guard lock(m_mutex);
        m_lines.clear();
        m_progress.reset();
    }

private:
    std::mutex m_mutex;
    std::list<std::string> m_lines;
    std::optional<int> m_progress;
};
