#ifndef HOT_MSDF_GLYPHWORKERS_H
#define HOT_MSDF_GLYPHWORKERS_H

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_set>
#include <vector>
#include <freetype/freetype.h>
#include "HoT/MSDF/Types.h"

namespace msdfgen {
class FontHandle;
}

namespace HoT::MSDF {

class GlyphWorkers {
    public:
    struct Result {
        GlyphToStore m_glyph;
        bool m_generated = false;
    };

    GlyphWorkers(const uint8_t* fontData, size_t dataSize);
    ~GlyphWorkers();

    GlyphWorkers(const GlyphWorkers&) = delete;
    GlyphWorkers& operator=(const GlyphWorkers&) = delete;

    void Request(uint32_t codepoint);
    std::vector<Result> TakeFinished();

    private:
    static constexpr std::chrono::milliseconds TAKE_INTERVAL = std::chrono::milliseconds(250);

    static Result Generate(FT_Face face, msdfgen::FontHandle* font, uint32_t codepoint);

    void Run();
    bool NextCodepoint(uint32_t& codepoint);
    void JoinThreads();

    const uint8_t* m_fontData;
    size_t m_dataSize;
    std::unordered_set<uint32_t> m_pending;
    std::chrono::steady_clock::time_point m_nextTake;
    std::vector<std::thread> m_threads;
    std::atomic<bool> m_stop = false;
    std::atomic<uint32_t> m_unfinished = 0;
    std::mutex m_mutex;
    std::deque<uint32_t> m_queue;
    std::vector<Result> m_finished;
    uint32_t m_activeThreads = 0;
};

}

#endif
