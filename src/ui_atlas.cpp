#include "ui_atlas.h"
#include "asset_path.h"
#include <cstdio>
#include <cstring>
#include <algorithm>

namespace {
char sUiIoBuf[32768];
} // namespace

bool UiAtlas::load(const char* t3xPath, const char* binPath) {
    shutdown();
    char fullBin[128];
    char fullT3x[128];
    AssetPath::resolve(binPath, fullBin, sizeof(fullBin));
    AssetPath::resolve(t3xPath, fullT3x, sizeof(fullT3x));
    FILE* fb = std::fopen(fullBin, "rb");
    if (!fb) return false;
    char magic[4]{};
    uint32_t cnt = 0;
    if (std::fread(magic, 1, 4, fb) != 4 || std::memcmp(magic, "P3UI", 4) != 0 ||
        std::fread(&cnt, 4, 1, fb) != 1) {
        std::fclose(fb);
        return false;
    }
    count_ = (int)std::min<uint32_t>(cnt, (uint32_t)UiSpriteId::Count);
    if (std::fread(rects_, sizeof(SpriteRect), count_, fb) != (size_t)count_) {
        std::fclose(fb);
        return false;
    }
    std::fclose(fb);

    FILE* ft = std::fopen(fullT3x, "rb");
    if (!ft) return false;
    std::setvbuf(ft, sUiIoBuf, _IOFBF, sizeof(sUiIoBuf));
    Tex3DS_Texture t3x = Tex3DS_TextureImportStdio(ft, &tex_, nullptr, false);
    std::fclose(ft);
    if (!t3x) return false;

    C3D_TexSetFilter(&tex_, GPU_LINEAR, GPU_LINEAR);
    C3D_TexSetWrap(&tex_, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    const Tex3DS_SubTexture* base = Tex3DS_GetSubTexture(t3x, 0);
    if (base) {
        bLeft_ = base->left;
        bRight_ = base->right;
        bTop_ = base->top;
        bBottom_ = base->bottom;
    }
    Tex3DS_TextureFree(t3x);
    loaded_ = true;
    return true;
}

void UiAtlas::shutdown() {
    if (loaded_) {
        C3D_TexDelete(&tex_);
        loaded_ = false;
    }
}

void UiAtlas::drawSprite(UiSpriteId id, float x, float y, float w, float h, float z,
                         u32 tint, float tintBlend, float subU0, float subV0,
                         float subU1, float subV1, bool flipX) const {
    int idx = (int)id;
    if (!loaded_ || idx < 0 || idx >= count_) return;
    const SpriteRect& r = rects_[idx];
    float u0 = r.u0 + subU0 * (r.u1 - r.u0);
    float u1 = r.u0 + subU1 * (r.u1 - r.u0);
    float v0 = r.v0 + subV0 * (r.v1 - r.v0);
    float v1 = r.v0 + subV1 * (r.v1 - r.v0);
    if (flipX) std::swap(u0, u1);

    Tex3DS_SubTexture st{};
    st.width = (u16)std::max(1.0f, w);
    st.height = (u16)std::max(1.0f, h);
    st.left = bLeft_ + u0 * (bRight_ - bLeft_);
    st.right = bLeft_ + u1 * (bRight_ - bLeft_);
    st.top = bTop_ + v0 * (bBottom_ - bTop_);
    st.bottom = bTop_ + v1 * (bBottom_ - bTop_);

    C2D_Image img{};
    img.tex = const_cast<C3D_Tex*>(&tex_);
    img.subtex = &st;

    C2D_ImageTint it{};
    if (tint != 0xFFFFFFFFu || tintBlend > 0.0f) {
        C2D_PlainImageTint(&it, tint, tintBlend);
        C2D_DrawImageAt(img, x, y, z, &it, w / float(st.width), h / float(st.height));
    } else {
        C2D_DrawImageAt(img, x, y, z, nullptr, w / float(st.width), h / float(st.height));
    }
}

void UiAtlas::drawSpriteRotated(UiSpriteId id, float cx, float cy, float w, float h, float z,
                                float rotRad, u32 tint, float tintBlend) const {
    int idx = (int)id;
    if (!loaded_ || idx < 0 || idx >= count_) return;
    const SpriteRect& r = rects_[idx];

    Tex3DS_SubTexture st{};
    st.width = (u16)std::max(1.0f, w);
    st.height = (u16)std::max(1.0f, h);
    st.left = bLeft_ + r.u0 * (bRight_ - bLeft_);
    st.right = bLeft_ + r.u1 * (bRight_ - bLeft_);
    st.top = bTop_ + r.v0 * (bBottom_ - bTop_);
    st.bottom = bTop_ + r.v1 * (bBottom_ - bTop_);

    C2D_Image img{};
    img.tex = const_cast<C3D_Tex*>(&tex_);
    img.subtex = &st;

    C2D_ImageTint it{};
    if (tint != 0xFFFFFFFFu || tintBlend > 0.0f) {
        C2D_PlainImageTint(&it, tint, tintBlend);
        C2D_DrawImageAtRotated(img, cx, cy, z, rotRad, &it, 1.0f, 1.0f);
    } else {
        C2D_DrawImageAtRotated(img, cx, cy, z, rotRad, nullptr, 1.0f, 1.0f);
    }
}

// =========================================================================

bool BitmapFont::load(const char* t3xPath, const char* binPath) {
    shutdown();
    char fullBin[128];
    char fullT3x[128];
    AssetPath::resolve(binPath, fullBin, sizeof(fullBin));
    AssetPath::resolve(t3xPath, fullT3x, sizeof(fullT3x));
    FILE* fb = std::fopen(fullBin, "rb");
    if (!fb) return false;
    char magic[4]{};
    if (std::fread(magic, 1, 4, fb) != 4 || std::memcmp(magic, "P3FN", 4) != 0) {
        std::fclose(fb);
        return false;
    }
    if (std::fread(&lineH_, 2, 1, fb) != 1 ||
        std::fread(&ascent_, 2, 1, fb) != 1 ||
        std::fread(&firstChar_, 2, 1, fb) != 1 ||
        std::fread(&count_, 2, 1, fb) != 1) {
        std::fclose(fb);
        return false;
    }
    if (count_ > 96) count_ = 96;
    if (std::fread(glyphs_, sizeof(Glyph), count_, fb) != count_) {
        std::fclose(fb);
        return false;
    }
    std::fclose(fb);

    FILE* ft = std::fopen(fullT3x, "rb");
    if (!ft) return false;
    std::setvbuf(ft, sUiIoBuf, _IOFBF, sizeof(sUiIoBuf));
    Tex3DS_Texture t3x = Tex3DS_TextureImportStdio(ft, &tex_, nullptr, false);
    std::fclose(ft);
    if (!t3x) return false;

    C3D_TexSetFilter(&tex_, GPU_LINEAR, GPU_LINEAR);
    C3D_TexSetWrap(&tex_, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    const Tex3DS_SubTexture* base = Tex3DS_GetSubTexture(t3x, 0);
    if (base) {
        bLeft_ = base->left;
        bRight_ = base->right;
        bTop_ = base->top;
        bBottom_ = base->bottom;
    }
    Tex3DS_TextureFree(t3x);
    loaded_ = true;
    return true;
}

void BitmapFont::shutdown() {
    if (loaded_) {
        C3D_TexDelete(&tex_);
        loaded_ = false;
    }
}

float BitmapFont::measureWidth(const char* text, float scale) const {
    if (!loaded_ || !text) return 0.0f;
    float maxW = 0.0f, curW = 0.0f;
    for (const char* p = text; *p; ++p) {
        if (*p == '\n') { maxW = std::max(maxW, curW); curW = 0.0f; continue; }
        int idx = (unsigned char)*p - (int)firstChar_;
        if (idx >= 0 && idx < (int)count_) curW += glyphs_[idx].adv * scale;
        else curW += 6.0f * scale;
    }
    return std::max(maxW, curW);
}

void BitmapFont::drawText(const char* text, float x, float y, float z, float scale, u32 col,
                          bool dropShadow) const {
    if (!loaded_ || !text || !text[0]) return;

    auto pass = [&](float ox, float oy, u32 tintCol) {
        C2D_ImageTint it{};
        C2D_PlainImageTint(&it, tintCol, 1.0f);
        float cx = x + ox;
        float cy = y + oy;
        for (const char* p = text; *p; ++p) {
            if (*p == '\n') { cx = x + ox; cy += lineH_ * scale; continue; }
            int idx = (unsigned char)*p - (int)firstChar_;
            if (idx < 0 || idx >= (int)count_) { cx += 6.0f * scale; continue; }
            const Glyph& g = glyphs_[idx];
            if (*p != ' ' && g.w > 0 && g.h > 0) {
                Tex3DS_SubTexture st{};
                st.width = g.w;
                st.height = g.h;
                st.left = bLeft_ + g.u0 * (bRight_ - bLeft_);
                st.right = bLeft_ + g.u1 * (bRight_ - bLeft_);
                st.top = bTop_ + g.v0 * (bBottom_ - bTop_);
                st.bottom = bTop_ + g.v1 * (bBottom_ - bTop_);
                C2D_Image img{const_cast<C3D_Tex*>(&tex_), &st};
                C2D_DrawImageAt(img, cx + g.xoff * scale, cy + g.yoff * scale, z, &it, scale, scale);
            }
            cx += g.adv * scale;
        }
    };

    if (dropShadow) {
        u32 a = (col >> 24) & 0xFFu;
        pass(1.0f, 1.0f, C2D_Color32(8, 5, 14, (u8)(a * 0.72f)));
    }
    pass(0.0f, 0.0f, col);
}

void BitmapFont::drawCentered(const char* text, float cx, float y, float z, float scale, u32 col,
                              bool dropShadow) const {
    float w = measureWidth(text, scale);
    drawText(text, cx - w * 0.5f, y, z, scale, col, dropShadow);
}

void BitmapFont::drawWrapped(const char* text, float x, float y, float maxWidth, float z,
                             float scale, u32 col, int maxLines) const {
    if (!loaded_ || !text || !text[0]) return;
    char line[160];
    int lineLen = 0;
    float lineW = 0.0f;
    float cy = y;
    int drawnLines = 0;

    const char* p = text;
    while (*p && drawnLines < maxLines) {
        if (*p == '\n') {
            line[lineLen] = '\0';
            drawText(line, x, cy, z, scale, col, true);
            cy += lineH_ * scale;
            ++drawnLines;
            lineLen = 0;
            lineW = 0.0f;
            ++p;
            continue;
        }
        // Scan next word
        const char* wStart = p;
        while (*p && *p != ' ' && *p != '\n') ++p;
        int wLen = (int)(p - wStart);
        float wWidth = 0.0f;
        for (int i = 0; i < wLen; ++i) {
            int idx = (unsigned char)wStart[i] - (int)firstChar_;
            wWidth += (idx >= 0 && idx < (int)count_) ? glyphs_[idx].adv * scale : 6.0f * scale;
        }
        float spW = (lineLen > 0) ? glyphs_[0].adv * scale : 0.0f;
        if (lineLen > 0 && lineW + spW + wWidth > maxWidth) {
            line[lineLen] = '\0';
            drawText(line, x, cy, z, scale, col, true);
            cy += lineH_ * scale;
            ++drawnLines;
            lineLen = 0;
            lineW = 0.0f;
            spW = 0.0f;
            if (drawnLines >= maxLines) break;
        }
        if (spW > 0.0f && lineLen < 158) { line[lineLen++] = ' '; lineW += spW; }
        for (int i = 0; i < wLen && lineLen < 158; ++i) line[lineLen++] = wStart[i];
        lineW += wWidth;
        if (*p == ' ') ++p;
    }
    if (lineLen > 0 && drawnLines < maxLines) {
        line[lineLen] = '\0';
        drawText(line, x, cy, z, scale, col, true);
    }
}
