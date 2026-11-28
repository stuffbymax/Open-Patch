// Software 2D renderer drawing into an ARGB buffer. Portable: used on the console and for host screenshots.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#ifdef OP_PS4
#include <proto-include.h>
#else
#include <ft2build.h>
#include FT_FREETYPE_H
#endif

namespace op {

struct Col { uint8_t r, g, b, a; bool operator==(const Col& o) const { return r == o.r && g == o.g && b == o.b && a == o.a; } };
constexpr Col RGB(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) { return {r, g, b, a}; }

struct Image {
    int w = 0, h = 0;
    std::vector<uint32_t> px;     // 0xAARRGGBB
    bool ok() const { return w > 0 && h > 0; }
};

// Decodes PNG/JPEG bytes and scales (cover-crop) to exactly w x h. Returns an empty image on failure.
Image DecodeCover(const std::string& bytes, int w, int h);

class Renderer {
public:
    Renderer(int w, int h);
    bool InitFonts(FT_Library lib, const std::string& regularPath, const std::string& boldPath);
    int width() const { return w_; }
    int height() const { return h_; }
    const uint32_t* pixels() const { return buf_.data(); }

    void Clear(Col c);
    void Rect(int x, int y, int w, int h, Col c);
    void RoundRect(int x, int y, int w, int h, int r, Col c);
    void RoundStroke(int x, int y, int w, int h, int r, int t, Col c);
    void VGradient(int x, int y, int w, int h, Col top, Col bottom);
    void Text(int x, int y, const std::string& s, int size, Col c, bool bold = false, int maxW = 0);
    void TextCentered(int cx, int y, const std::string& s, int size, Col c, bool bold = false, int maxW = 0);
    int TextWidth(const std::string& s, int size, bool bold = false);
    void Blit(const Image& img, int x, int y, int radius = 0);
    void BlitScaled(const Image& img, int x, int y, int w, int h, int radius = 0);   // nearest-neighbour
    bool fontsReady() const { return fontsOk_; }

private:
    struct Glyph { int w = 0, h = 0, left = 0, top = 0, adv = 0; std::vector<uint8_t> a; };
    FT_Face Face(int size, bool bold);
    const Glyph& GetGlyph(FT_Face f, int size, bool bold, uint32_t cp);
    void Put(int x, int y, Col c);

    int w_, h_;
    std::vector<uint32_t> buf_;
    FT_Library lib_ = nullptr;
    std::string reg_, bold_;
    bool fontsOk_ = false;
    std::map<int, FT_Face> faces_;                       // key: size*2 + bold
    std::map<uint64_t, Glyph> glyphs_;
};

}  // namespace op
