// The achievement popup's picture (toast.h, Compose): drawn on the CPU, a dark
// box with the achievement's picture at its left and two lines beside it. The
// first face that has a letter draws it.
//
// The desktop uses the system's own fonts: Segoe UI (or DejaVu Sans) for the
// Latin, Greek and Cyrillic letters, then the system's Japanese, Korean and
// Chinese faces, read only once a text needs them, then the launcher's own
// font. The Switch uses the console's shared fonts (switch/shared_font.h): the
// standard one for the Latin, Greek, Cyrillic and Japanese letters, with the
// one of the run's language ahead of it for Chinese and Korean, then the other
// two. Arabic, which no console font has, is drawn as '?'.
// No shaping: the console's languages need none.
#include "toast.h"

#if defined(MW2_SCREENS) || defined(MW2_SWITCH)
#include "png.h"
#include "log.h"
#ifdef MW2_SWITCH
#include "kernel/kernel.h"
#include "switch/shared_font.h"
#endif

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include <imstb_truetype.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>

#ifdef MW2_SCREENS
// The launcher's body font, in the executable (CMake writes it out).
extern const unsigned char kFontBody[];
#endif

namespace
{
    namespace fs = std::filesystem;

    struct Face
    {
        std::vector<uint8_t> bytes;
        const unsigned char* data = nullptr;
        stbtt_fontinfo info{};
        bool usable = false;
    };

    // Where a face comes from: a file, or one of the console's shared fonts
    // (switch/shared_font.h; -1 for a file).
    struct Source
    {
        fs::path file;
        int shared = -1;
    };

    // The faces to try, in order.
    std::vector<Source> Candidates()
    {
#if defined(MW2_SWITCH)
        // The run's language first where it is Chinese or Korean: the standard
        // face has most of their characters, drawn in the Japanese forms.
        using namespace switch_font;
        const uint32_t language = kernel::ConsoleLanguage();   // XC_LANGUAGE_*
        std::vector<int> order = { kStandard, kChineseSimplified, kChineseTraditional, kKorean };
        const int own = language == 10 ? kChineseSimplified : language == 8 ? kChineseTraditional
                      : language == 7 ? kKorean : kStandard;
        order.erase(std::find(order.begin(), order.end(), own));
        order.insert(order.begin(), own);
        std::vector<Source> sources;
        for (const int type : order) sources.push_back({ {}, type });
        return sources;
#elif defined(_WIN32)
        const char* windows = std::getenv("WINDIR");
        const fs::path fonts = fs::path(windows ? windows : "C:\\Windows") / "Fonts";
        return { { fonts / "segoeui.ttf" }, { fonts / "YuGothM.ttc" }, { fonts / "msgothic.ttc" },
                 { fonts / "malgun.ttf" }, { fonts / "msyh.ttc" }, { fonts / "msjh.ttc" } };
#else
        return { { "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf" }, { "/usr/share/fonts/TTF/DejaVuSans.ttf" },
                 { "/usr/share/fonts/dejavu/DejaVuSans.ttf" }, { "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc" },
                 { "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc" },
                 { "/usr/share/fonts/google-noto-cjk/NotoSansCJK-Regular.ttc" } };
#endif
    }

    class Faces
    {
    public:
        // The face with a glyph for `codepoint`, or null.
        Face* For(uint32_t codepoint)
        {
            std::lock_guard guard(lock_);
            Ready();
            for (size_t i = 0; i < sources_.size(); i++)
                if (Face* face = Loaded(i); face && stbtt_FindGlyphIndex(&face->info, int(codepoint)))
                    return face;
            Face* own = Own();
            return own && stbtt_FindGlyphIndex(&own->info, int(codepoint)) ? own : nullptr;
        }
        // The face the lines' height is measured in: the first there is.
        Face* Main()
        {
            std::lock_guard guard(lock_);
            Ready();
            for (size_t i = 0; i < sources_.size(); i++)
                if (Face* face = Loaded(i)) return face;
            return Own();
        }

    private:
        // The list is made at the first text: the Switch's depends on the
        // run's language, which is not known when the program starts.
        void Ready()
        {
            if (ready_) return;
            ready_ = true;
            sources_ = Candidates();
            tried_.assign(sources_.size(), false);
            faces_.resize(sources_.size());
        }
        Face* Loaded(size_t i)
        {
            if (!tried_[i])
            {
                tried_[i] = true;
                auto face = std::make_unique<Face>();
                std::string name;
                if (sources_[i].shared >= 0)
                {
#ifdef MW2_SWITCH
                    size_t size = 0;
                    face->data = static_cast<const unsigned char*>(switch_font::Get(sources_[i].shared, size));
                    name = "the console's shared font " + std::to_string(sources_[i].shared);
                    if (!face->data) { LOGW("toast: %s is not given by the console", name.c_str()); return nullptr; }
#endif
                }
                else
                {
                    name = sources_[i].file.string();
                    std::ifstream in(sources_[i].file, std::ios::binary);
                    if (!in) return nullptr;
                    face->bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
                    face->data = face->bytes.data();
                }
                const int offset = stbtt_GetFontOffsetForIndex(face->data, 0);
                face->usable = offset >= 0 && stbtt_InitFont(&face->info, face->data, offset);
                if (!face->usable) LOGW("toast: %s is not a font this can read", name.c_str());
                else LOGI("toast: %s is read", name.c_str());
                faces_[i] = std::move(face);
            }
            return faces_[i] && faces_[i]->usable ? faces_[i].get() : nullptr;
        }
        Face* Own()
        {
#ifdef MW2_SCREENS
            if (!own_.usable && !ownTried_)
            {
                ownTried_ = true;
                own_.data = kFontBody;
                own_.usable = stbtt_InitFont(&own_.info, own_.data, 0) != 0;
            }
            return own_.usable ? &own_ : nullptr;
#else
            return nullptr;
#endif
        }

        std::mutex lock_;
        bool ready_ = false;
        std::vector<Source> sources_;
        std::vector<bool> tried_;
        std::vector<std::unique_ptr<Face>> faces_;
        Face own_;
        bool ownTried_ = false;
    };
    Faces g_faces;

    struct Colour { uint8_t r, g, b, a; };

    // Straight alpha, `coverage` 0 to 1 of `c` over what is there.
    void Blend(uint8_t* p, Colour c, float coverage)
    {
        const float sa = float(c.a) / 255.0f * std::clamp(coverage, 0.0f, 1.0f);
        if (sa <= 0) return;
        const float da = float(p[3]) / 255.0f, oa = sa + da * (1 - sa);
        const float src[3] = { float(c.b), float(c.g), float(c.r) };
        for (int k = 0; k < 3; k++) p[k] = uint8_t(std::lround((src[k] * sa + float(p[k]) * da * (1 - sa)) / oa));
        p[3] = uint8_t(std::lround(oa * 255.0f));
    }

    // How far (x, y) is outside a rectangle with corners of radius r: negative inside.
    float Outside(float x, float y, float x0, float y0, float x1, float y1, float r)
    {
        const float qx = std::abs(x - (x0 + x1) / 2) - ((x1 - x0) / 2 - r);
        const float qy = std::abs(y - (y0 + y1) / 2) - ((y1 - y0) / 2 - r);
        const float ox = std::max(qx, 0.0f), oy = std::max(qy, 0.0f);
        return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - r;
    }

    std::vector<uint32_t> CodePoints(const std::string& text)
    {
        std::vector<uint32_t> out;
        for (size_t i = 0; i < text.size();)
        {
            const uint8_t c = uint8_t(text[i]);
            const size_t length = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
            uint32_t cp = length == 1 ? c : length == 2 ? (c & 0x1F) : length == 3 ? (c & 0x0F) : (c & 0x07);
            bool whole = length && i + length <= text.size();
            for (size_t k = 1; whole && k < length; k++)
            {
                whole = (uint8_t(text[i + k]) & 0xC0) == 0x80;
                cp = cp << 6 | (uint8_t(text[i + k]) & 0x3F);
            }
            if (!whole) { out.push_back(0xFFFD); i++; continue; }
            i += length;
            if (cp >= 0x20 && cp != 0x7F && !(cp >= 0x80 && cp < 0xA0)) out.push_back(cp);
        }
        return out;
    }

    struct Glyph
    {
        Face* face;
        int index;
        float scale, advance;
    };

    // The glyphs of a line at `pixels` tall; a letter no face has is '?'.
    std::vector<Glyph> Shape(const std::vector<uint32_t>& text, float pixels)
    {
        std::vector<Glyph> glyphs;
        for (const uint32_t cp : text)
        {
            uint32_t drawn = cp;
            Face* face = g_faces.For(drawn);
            if (!face) face = g_faces.For(drawn = '?');
            if (!face) continue;
            const float scale = stbtt_ScaleForPixelHeight(&face->info, pixels);
            const int index = stbtt_FindGlyphIndex(&face->info, int(drawn));
            int advance = 0, bearing = 0;
            stbtt_GetGlyphHMetrics(&face->info, index, &advance, &bearing);
            glyphs.push_back({ face, index, scale, float(advance) * scale });
        }
        return glyphs;
    }

    float Width(const std::vector<Glyph>& glyphs)
    {
        float width = 0;
        for (const Glyph& g : glyphs) width += g.advance;
        return width;
    }

    // Cut to `room`, with an ellipsis where it was cut.
    void Fit(std::vector<Glyph>& glyphs, float room, float pixels)
    {
        if (Width(glyphs) <= room) return;
        std::vector<Glyph> ellipsis =
            g_faces.For(0x2026) ? Shape({ 0x2026 }, pixels) : Shape({ uint32_t('.'), uint32_t('.'), uint32_t('.') }, pixels);
        const float left = room - Width(ellipsis);
        float width = 0;
        size_t keep = 0;
        while (keep < glyphs.size() && width + glyphs[keep].advance <= left) width += glyphs[keep++].advance;
        glyphs.resize(keep);
        glyphs.insert(glyphs.end(), ellipsis.begin(), ellipsis.end());
    }

    void DrawText(toast::Picture& p, const std::vector<Glyph>& glyphs, float x, float baseline, Colour colour)
    {
        for (const Glyph& g : glyphs)
        {
            const float shift = x - std::floor(x);
            int w = 0, h = 0, ox = 0, oy = 0;
            unsigned char* bitmap =
                stbtt_GetGlyphBitmapSubpixel(&g.face->info, g.scale, g.scale, shift, 0, g.index, &w, &h, &ox, &oy);
            const int left = int(std::floor(x)) + ox, top = int(std::lround(baseline)) + oy;
            for (int row = 0; bitmap && row < h; row++)
                for (int column = 0; column < w; column++)
                {
                    const int px = left + column, py = top + row;
                    if (px < 0 || py < 0 || px >= int(p.width) || py >= int(p.height)) continue;
                    if (const uint8_t covered = bitmap[row * w + column])
                        Blend(&p.pixels[(size_t(py) * p.width + px) * 4], colour, covered / 255.0f);
                }
            if (bitmap) stbtt_FreeBitmap(bitmap, nullptr);
            x += g.advance;
        }
    }

    // The achievement's picture, scaled into a square of `side` at (x0, y0),
    // its corners rounded.
    void DrawPicture(toast::Picture& p, const std::vector<uint8_t>& png, int x0, int y0, int side, float radius)
    {
        std::vector<uint8_t> rgba;
        uint32_t w = 0, h = 0;
        const char* error = nullptr;
        if (png.empty() || !png::Read(png, rgba, w, h, error) || !w || !h)
        {
            if (!png.empty()) LOGW("toast: the achievement's picture is not readable (%s)", error ? error : "?");
            return;
        }
        for (int y = 0; y < side; y++)
            for (int x = 0; x < side; x++)
            {
                const float edge = Outside(x + 0.5f, y + 0.5f, 0, 0, float(side), float(side), radius);
                const float inside = std::clamp(0.5f - edge, 0.0f, 1.0f);
                if (inside <= 0) continue;
                // Bilinear, at the pixel's centre.
                const float sx = std::clamp((x + 0.5f) * float(w) / float(side) - 0.5f, 0.0f, float(w - 1));
                const float sy = std::clamp((y + 0.5f) * float(h) / float(side) - 0.5f, 0.0f, float(h - 1));
                const uint32_t ix = uint32_t(sx), iy = uint32_t(sy);
                const uint32_t jx = std::min(ix + 1, w - 1), jy = std::min(iy + 1, h - 1);
                const float fx = sx - float(ix), fy = sy - float(iy);
                float c[4];
                for (int k = 0; k < 4; k++)
                {
                    auto at = [&](uint32_t u, uint32_t v) { return float(rgba[(size_t(v) * w + u) * 4 + k]); };
                    c[k] = (at(ix, iy) * (1 - fx) + at(jx, iy) * fx) * (1 - fy) + (at(ix, jy) * (1 - fx) + at(jx, jy) * fx) * fy;
                }
                const int px = x0 + x, py = y0 + y;
                if (px < 0 || py < 0 || px >= int(p.width) || py >= int(p.height)) continue;
                Blend(&p.pixels[(size_t(py) * p.width + px) * 4],
                      { uint8_t(std::lround(c[0])), uint8_t(std::lround(c[1])), uint8_t(std::lround(c[2])),
                        uint8_t(std::lround(c[3])) },
                      inside);
            }
    }
}

toast::Picture toast::Compose(const std::string& header, const std::string& line, const std::vector<uint8_t>& png,
                              uint32_t height)
{
    Picture p;
    Face* main = g_faces.Main();
    if (!main || height < 16) return p;
    const float H = float(height);
    const int pad = int(std::lround(H * 0.14f));
    const int side = int(height) - 2 * pad;
    const bool pictured = !png.empty();
    const float textX = pictured ? float(pad + side) + H * 0.16f : H * 0.24f;
    const float headerPixels = H * 0.26f, linePixels = H * 0.33f;

    std::vector<Glyph> top = Shape(CodePoints(header), headerPixels);
    std::vector<Glyph> bottom = Shape(CodePoints(line), linePixels);
    const float most = H * 8.5f - textX - H * 0.24f;
    Fit(top, most, headerPixels);
    Fit(bottom, most, linePixels);
    const float textWidth = std::max(Width(top), Width(bottom));
    p.width = uint32_t(std::clamp(textX + textWidth + H * 0.24f, H * 3.6f, H * 8.5f)) & ~1u;
    p.height = height;
    p.pixels.assign(size_t(p.width) * p.height * 4, 0);

    // The box: a rim, and inside it a dark grey that darkens downwards.
    const float radius = H * 0.2f, rim = std::max(1.0f, H / 60.0f);
    const float w = float(p.width);
    for (uint32_t y = 0; y < p.height; y++)
    {
        const float t = (float(y) + 0.5f) / H;
        const Colour inner{ uint8_t(52 - 32 * t), uint8_t(54 - 33 * t), uint8_t(60 - 36 * t), 238 };
        for (uint32_t x = 0; x < p.width; x++)
        {
            const float fx = float(x) + 0.5f, fy = float(y) + 0.5f;
            const float outer = Outside(fx, fy, 0, 0, w, H, radius);
            if (outer >= 0.5f) continue;
            uint8_t* px = &p.pixels[(size_t(y) * p.width + x) * 4];
            Blend(px, { 118, 122, 130, 240 }, 0.5f - outer);
            const float within = Outside(fx, fy, rim, rim, w - rim, H - rim, std::max(radius - rim, 0.0f));
            Blend(px, inner, 0.5f - within);
        }
    }
    if (pictured) DrawPicture(p, png, pad, pad, side, H * 0.08f);

    DrawText(p, top, textX, H * 0.43f, { 192, 197, 204, 255 });
    DrawText(p, bottom, textX, H * 0.80f, { 255, 255, 255, 255 });
    return p;
}

#else

toast::Picture toast::Compose(const std::string&, const std::string&, const std::vector<uint8_t>&, uint32_t)
{
    return {};
}

#endif
