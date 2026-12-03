#include "HoT/MSDF/GlyphWorkers.h"
#include <algorithm>
#include <system_error>
#include <freetype/ftbbox.h>
#include <freetype/ftoutln.h>
#include <msdfgen.h>
#include <msdfgen-ext.h>
#include "HoT/MSDF/Font.h"
#include "HoT/Platform/Process.h"

namespace HoT::MSDF {

GlyphWorkers::GlyphWorkers(const uint8_t* fontData, size_t dataSize) : m_fontData(fontData), m_dataSize(dataSize) {}

GlyphWorkers::~GlyphWorkers() {
    this->m_stop = true;
    this->JoinThreads();
}

void GlyphWorkers::JoinThreads() {
    for (std::thread& thread : this->m_threads) {
        thread.join();
    }

    this->m_threads.clear();
}

void GlyphWorkers::Request(uint32_t codepoint) {
    if (this->m_pending.empty()) {
        this->m_nextTake = std::chrono::steady_clock::now() + TAKE_INTERVAL;
    }

    if (!this->m_pending.insert(codepoint).second) {
        return;
    }

    static const uint32_t maxThreads = std::clamp<int32_t>(static_cast<int32_t>(std::thread::hardware_concurrency()) - 1, 1, 8);

    this->m_unfinished++;

    {
        std::lock_guard<std::mutex> lock(this->m_mutex);
        this->m_queue.push_back(codepoint);

        if (this->m_activeThreads >= maxThreads) {
            return;
        }

        this->m_activeThreads++;
    }

    try {
        this->m_threads.emplace_back([this] {
            Platform::LowerThreadPriority();
            this->Run();
        });
    } catch (const std::system_error&) {
        this->Run();
    }
}

std::vector<GlyphWorkers::Result> GlyphWorkers::TakeFinished() {
    std::vector<Result> finished;

    if (this->m_pending.empty()) {
        return finished;
    }

    std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();

    if (this->m_unfinished && now < this->m_nextTake) {
        return finished;
    }

    this->m_nextTake = now + TAKE_INTERVAL;

    {
        std::lock_guard<std::mutex> lock(this->m_mutex);
        finished.swap(this->m_finished);
    }

    for (const Result& result : finished) {
        this->m_pending.erase(result.m_glyph.m_codepoint);
    }

    if (this->m_pending.empty()) {
        this->JoinThreads();
    }

    return finished;
}

bool GlyphWorkers::NextCodepoint(uint32_t& codepoint) {
    std::lock_guard<std::mutex> lock(this->m_mutex);

    if (this->m_stop || this->m_queue.empty()) {
        this->m_activeThreads--;
        return false;
    }

    codepoint = this->m_queue.front();
    this->m_queue.pop_front();

    return true;
}

void GlyphWorkers::Run() {
    FT_Library library = nullptr;
    FT_Face face = nullptr;
    msdfgen::FontHandle* font = nullptr;

    if (FT_Init_FreeType(&library) == 0 &&
        FT_New_Memory_Face(library, this->m_fontData, static_cast<FT_Long>(this->m_dataSize), 0, &face) == 0 &&
        FT_Set_Pixel_Sizes(face, SDF_RENDER_SIZE, SDF_RENDER_SIZE) == 0) {
        font = msdfgen::adoptFreetypeFont(face);
    }

    uint32_t codepoint = 0;

    while (this->NextCodepoint(codepoint)) {
        Result result = Generate(face, font, codepoint);

        {
            std::lock_guard<std::mutex> lock(this->m_mutex);
            this->m_finished.push_back(std::move(result));
        }

        this->m_unfinished--;
    }

    if (font) {
        msdfgen::destroyFont(font);
    }

    if (face) {
        FT_Done_Face(face);
    }

    if (library) {
        FT_Done_FreeType(library);
    }
}

GlyphWorkers::Result GlyphWorkers::Generate(FT_Face face, msdfgen::FontHandle* font, uint32_t codepoint) {
    Result result;
    GlyphToStore& glyph = result.m_glyph;
    glyph.m_codepoint = codepoint;

    if (!font || FT_Load_Glyph(face, FT_Get_Char_Index(face, codepoint), FT_LOAD_NO_BITMAP | FT_LOAD_NO_HINTING) != 0) {
        return result;
    }

    FT_GlyphSlot slot = face->glyph;
    result.m_generated = true;
    glyph.m_bitmapLeft = slot->bitmap_left;
    glyph.m_bitmapTop = slot->bitmap_top;

    if (slot->format != FT_GLYPH_FORMAT_OUTLINE || slot->outline.n_contours <= 0) {
        return result;
    }

    FT_BBox bbox;
    FT_Outline_Get_BBox(&slot->outline, &bbox);

    int32_t w = static_cast<int32_t>(((bbox.xMax + 63) >> 6) - (bbox.xMin >> 6));
    int32_t h = static_cast<int32_t>(((bbox.yMax + 63) >> 6) - (bbox.yMin >> 6));

    if (w <= 0 || h <= 0) {
        return result;
    }

    int32_t sdfW = w + 2 * static_cast<int32_t>(SDF_SPREAD);
    int32_t sdfH = h + 2 * static_cast<int32_t>(SDF_SPREAD);

    if (Font::GenerateMSDF(glyph.m_pixels, font, codepoint, sdfW, sdfH)) {
        glyph.m_width = static_cast<uint16_t>(sdfW);
        glyph.m_height = static_cast<uint16_t>(sdfH);
        glyph.m_dataSize = static_cast<uint32_t>(glyph.m_pixels.size());
    }

    return result;
}

}
