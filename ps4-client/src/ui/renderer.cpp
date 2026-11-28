#include "renderer.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_SIMD
#define STBI_NO_THREAD_LOCALS
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_MAX_DIMENSIONS 4096
#include "stb_image.h"

namespace op {

Renderer::Renderer(int w, int h) : w_(w), h_(h), buf_((size_t)w * h, 0xFF000000u) {}

bool Renderer::InitFonts(FT_Library lib, const std::string& reg, const std::string& bold) {
    lib_ = lib; reg_ = reg; bold_ = bold.empty() ? reg : bold;
    fontsOk_ = Face(24, false) != nullptr;
    return fontsOk_;
}

FT_Face Renderer::Face(int size, bool bold) {
    int key = size * 2 + (bold ? 1 : 0);
    auto it = faces_.find(key);
    if (it != faces_.end()) return it->second;
    FT_Face f = nullptr;
    if (!lib_ || FT_New_Face(lib_, (bold ? bold_ : reg_).c_str(), 0, &f) != 0 || FT_Set_Pixel_Sizes(f, 0, size) != 0) f = nullptr;
    faces_[key] = f;
    return f;
}

static uint32_t Utf8Next(const std::string& s, size_t& i) {
    unsigned char c = (unsigned char)s[i++];
    if (c < 0x80) return c;
    int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    uint32_t cp = n == 3 ? c & 7 : n == 2 ? c & 15 : n == 1 ? c & 31 : 0xFFFD;
    while (n-- > 0 && i < s.size() && ((unsigned char)s[i] & 0xC0) == 0x80) cp = (cp << 6) | ((unsigned char)s[i++] & 0x3F);
    return cp;
}

const Renderer::Glyph& Renderer::GetGlyph(FT_Face f, int size, bool bold, uint32_t cp) {
    uint64_t key = ((uint64_t)size << 33) | ((uint64_t)(bold ? 1 : 0) << 32) | cp;
    auto it = glyphs_.find(key);
    if (it != glyphs_.end()) return it->second;
    Glyph g;
    FT_UInt idx = FT_Get_Char_Index(f, cp);
    if (idx == 0 && cp != '?') idx = FT_Get_Char_Index(f, '?');
    if (FT_Load_Glyph(f, idx, FT_LOAD_DEFAULT) == 0 && FT_Render_Glyph(f->glyph, ft_render_mode_normal) == 0) {
        FT_GlyphSlot s = f->glyph;
        g.w = (int)s->bitmap.width; g.h = (int)s->bitmap.rows; g.left = s->bitmap_left; g.top = s->bitmap_top; g.adv = (int)(s->advance.x >> 6);
        g.a.assign((size_t)g.w * g.h, 0);
        if (s->bitmap.buffer) memcpy(g.a.data(), s->bitmap.buffer, g.a.size());
    }
    if (glyphs_.size() > 6000) glyphs_.clear();
    return glyphs_[key] = std::move(g);
}

int Renderer::TextWidth(const std::string& s, int size, bool bold) {
    FT_Face f = Face(size, bold);
    if (!f) return (int)s.size() * size / 2;
    int w = 0;
    for (size_t i = 0; i < s.size();) { uint32_t cp = Utf8Next(s, i); w += GetGlyph(f, size, bold, cp).adv; }
    return w;
}

void Renderer::Put(int x, int y, Col c) {
    if (x < 0 || y < 0 || x >= w_ || y >= h_ || c.a == 0) return;
    uint32_t& d = buf_[(size_t)y * w_ + x];
    if (c.a == 255) { d = 0xFF000000u | c.r << 16 | c.g << 8 | c.b; return; }
    unsigned a = c.a, ia = 255 - a;
    unsigned r = (c.r * a + ((d >> 16) & 255) * ia) / 255, g = (c.g * a + ((d >> 8) & 255) * ia) / 255, b = (c.b * a + (d & 255) * ia) / 255;
    d = 0xFF000000u | r << 16 | g << 8 | b;
}

void Renderer::Clear(Col c) { uint32_t v = 0xFF000000u | c.r << 16 | c.g << 8 | c.b; std::fill(buf_.begin(), buf_.end(), v); }

void Renderer::Rect(int x, int y, int w, int h, Col c) {
    int x0 = std::max(0, x), y0 = std::max(0, y), x1 = std::min(w_, x + w), y1 = std::min(h_, y + h);
    for (int j = y0; j < y1; j++) for (int i = x0; i < x1; i++) Put(i, j, c);
}

static float CornerCover(float dx, float dy, float r) {      // coverage of a pixel centre relative to a circle of radius r
    float d = std::sqrt(dx * dx + dy * dy);
    return std::max(0.f, std::min(1.f, r + 0.5f - d));
}

void Renderer::RoundRect(int x, int y, int w, int h, int r, Col c) {
    r = std::max(0, std::min(r, std::min(w, h) / 2));
    for (int j = 0; j < h; j++) {
        for (int i = 0; i < w; i++) {
            float cov = 1.f;
            int cx = i < r ? r - 1 - i : (i >= w - r ? i - (w - r) : -1), cy = j < r ? r - 1 - j : (j >= h - r ? j - (h - r) : -1);
            if (cx >= 0 && cy >= 0) cov = CornerCover((float)cx + 0.5f, (float)cy + 0.5f, (float)r - 0.5f + 0.5f);
            if (cov <= 0) continue;
            Col k = c; k.a = (uint8_t)(c.a * cov);
            Put(x + i, y + j, k);
        }
    }
}

void Renderer::RoundStroke(int x, int y, int w, int h, int r, int t, Col c) {
    r = std::max(0, std::min(r, std::min(w, h) / 2));
    for (int j = 0; j < h; j++) {
        for (int i = 0; i < w; i++) {
            bool edge = i < t || j < t || i >= w - t || j >= h - t;
            if (!edge) continue;
            float cov = 1.f;
            int cx = i < r ? r - 1 - i : (i >= w - r ? i - (w - r) : -1), cy = j < r ? r - 1 - j : (j >= h - r ? j - (h - r) : -1);
            if (cx >= 0 && cy >= 0) {
                float d = std::sqrt((cx + 0.5f) * (cx + 0.5f) + (cy + 0.5f) * (cy + 0.5f));
                cov = std::max(0.f, std::min(1.f, r + 0.5f - d)) * std::max(0.f, std::min(1.f, d - (r - t) + 0.5f));
            }
            if (cov <= 0) continue;
            Col k = c; k.a = (uint8_t)(c.a * cov);
            Put(x + i, y + j, k);
        }
    }
}

void Renderer::VGradient(int x, int y, int w, int h, Col a, Col b) {
    for (int j = 0; j < h; j++) {
        float t = h > 1 ? (float)j / (h - 1) : 0;
        Col c = {(uint8_t)(a.r + (b.r - a.r) * t), (uint8_t)(a.g + (b.g - a.g) * t), (uint8_t)(a.b + (b.b - a.b) * t), 255};
        Rect(x, y + j, w, 1, c);
    }
}

void Renderer::Text(int x, int y, const std::string& text, int size, Col c, bool bold, int maxW) {
    FT_Face f = Face(size, bold);
    if (!f) return;
    std::string s = text;
    if (maxW > 0 && TextWidth(s, size, bold) > maxW) {                 // ellipsize on a code point boundary
        const std::string dots = "...";
        int dw = TextWidth(dots, size, bold);
        while (!s.empty() && TextWidth(s, size, bold) + dw > maxW) {
            s.pop_back();
            while (!s.empty() && ((unsigned char)s.back() & 0xC0) == 0x80) s.pop_back();
        }
        s += dots;
    }
    int base = y + size;                                               // y is the top of the text line
    int pen = x;
    for (size_t i = 0; i < s.size();) {
        uint32_t cp = Utf8Next(s, i);
        if (cp == '\n') continue;
        const Glyph& g = GetGlyph(f, size, bold, cp);
        for (int j = 0; j < g.h; j++)
            for (int k = 0; k < g.w; k++) {
                uint8_t a = g.a[(size_t)j * g.w + k];
                if (!a) continue;
                Col p = c; p.a = (uint8_t)(a * c.a / 255);
                Put(pen + g.left + k, base - g.top + j - size / 5, p);
            }
        pen += g.adv;
    }
}

void Renderer::TextCentered(int cx, int y, const std::string& s, int size, Col c, bool bold, int maxW) {
    int w = TextWidth(s, size, bold);
    if (maxW > 0 && w > maxW) w = maxW;
    Text(cx - w / 2, y, s, size, c, bold, maxW);
}

void Renderer::Blit(const Image& img, int x, int y, int radius) {
    if (!img.ok()) return;
    for (int j = 0; j < img.h; j++) {
        for (int i = 0; i < img.w; i++) {
            float cov = 1.f;
            if (radius > 0) {
                int cx = i < radius ? radius - 1 - i : (i >= img.w - radius ? i - (img.w - radius) : -1);
                int cy = j < radius ? radius - 1 - j : (j >= img.h - radius ? j - (img.h - radius) : -1);
                if (cx >= 0 && cy >= 0) cov = CornerCover(cx + 0.5f, cy + 0.5f, (float)radius);
                if (cov <= 0) continue;
            }
            uint32_t p = img.px[(size_t)j * img.w + i];
            Put(x + i, y + j, {(uint8_t)(p >> 16), (uint8_t)(p >> 8), (uint8_t)p, (uint8_t)(cov * 255)});
        }
    }
}

void Renderer::BlitScaled(const Image& img, int x, int y, int w, int h, int radius) {
    if (!img.ok() || w <= 0 || h <= 0) return;
    for (int j = 0; j < h; j++) {
        int sy = j * img.h / h;
        for (int i = 0; i < w; i++) {
            float cov = 1.f;
            if (radius > 0) {
                int cx = i < radius ? radius - 1 - i : (i >= w - radius ? i - (w - radius) : -1);
                int cy = j < radius ? radius - 1 - j : (j >= h - radius ? j - (h - radius) : -1);
                if (cx >= 0 && cy >= 0) cov = CornerCover(cx + 0.5f, cy + 0.5f, (float)radius);
                if (cov <= 0) continue;
            }
            uint32_t p = img.px[(size_t)sy * img.w + i * img.w / w];
            Put(x + i, y + j, {(uint8_t)(p >> 16), (uint8_t)(p >> 8), (uint8_t)p, (uint8_t)(cov * 255)});
        }
    }
}

Image DecodeCover(const std::string& bytes, int tw, int th) {
    Image out;
    if (bytes.size() < 16 || bytes.size() > (4u << 20)) return out;
    int w = 0, h = 0, n = 0;
    unsigned char* d = stbi_load_from_memory((const unsigned char*)bytes.data(), (int)bytes.size(), &w, &h, &n, 4);
    if (!d) return out;
    // cover-crop: scale so the image fills the target, centre-crop the overflow, bilinear sample
    float sc = std::max((float)tw / w, (float)th / h);
    float ox = (w * sc - tw) / 2, oy = (h * sc - th) / 2;
    out.w = tw; out.h = th; out.px.resize((size_t)tw * th);
    for (int j = 0; j < th; j++) {
        float sy = std::min((float)h - 1.001f, std::max(0.f, (j + oy + 0.5f) / sc - 0.5f)); int y0 = (int)sy; float fy = sy - y0;
        for (int i = 0; i < tw; i++) {
            float sx = std::min((float)w - 1.001f, std::max(0.f, (i + ox + 0.5f) / sc - 0.5f)); int x0 = (int)sx; float fx = sx - x0;
            const unsigned char* p00 = d + ((size_t)y0 * w + x0) * 4; const unsigned char* p10 = p00 + 4;
            const unsigned char* p01 = p00 + (size_t)w * 4; const unsigned char* p11 = p01 + 4;
            uint32_t v = 0xFF000000u;
            for (int ch = 0; ch < 3; ch++) {
                float a = p00[ch] * (1 - fx) + p10[ch] * fx, b = p01[ch] * (1 - fx) + p11[ch] * fx;
                v |= (uint32_t)(a * (1 - fy) + b * fy) << (16 - 8 * ch);
            }
            out.px[(size_t)j * tw + i] = v;
        }
    }
    stbi_image_free(d);
    return out;
}

}  // namespace op
