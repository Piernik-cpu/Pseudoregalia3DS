#include "map_ui.h"
#include "asset_path.h"
#include <cstdio>
#include <cstring>
#include <cmath>
#include <cstdlib>
#include <algorithm>

namespace {
char sMapIoBuf[32768];
} // namespace

bool BottomMapUI::init() {
    textBuf_ = C2D_TextBufNew(2048);
    return textBuf_ != nullptr;
}

void BottomMapUI::shutdown() {
    if (hasMap_) {
        C3D_TexDelete(&mapTex_);
        hasMap_ = false;
    }
    if (textBuf_) {
        C2D_TextBufDelete(textBuf_);
        textBuf_ = nullptr;
    }
    rooms_.clear();
    exits_.clear();
}

void BottomMapUI::cycleMode() {
    int next = ((int)mode_ + 1) % 3;
    mode_ = (BottomMode)next;
    dragging_ = false;
}

bool BottomMapUI::loadZoneMap(const char* zoneName, int zoneIndex) {
    zoneIdx_ = zoneIndex;
    isPrincessArena_ = (std::strcmp(zoneName, "Zone_PrincessChambers") == 0);
    rooms_.clear();
    exits_.clear();

    if (hasMap_) {
        C3D_TexDelete(&mapTex_);
        hasMap_ = false;
    }

    zoom_ = 1.0f;
    panX_ = panY_ = 0.0f;
    recenterPending_ = false;

    if (isPrincessArena_) {
        aspectRatio_ = 1.0f;
        return true;
    }

    char relTex[64], relMeta[64], texPath[128], metaPath[128];
    std::snprintf(relTex, sizeof(relTex), "maps/%s_full.t3x", zoneName);
    std::snprintf(relMeta, sizeof(relMeta), "maps/%s_rooms.bin", zoneName);
    AssetPath::resolve(relTex, texPath, sizeof(texPath));
    AssetPath::resolve(relMeta, metaPath, sizeof(metaPath));

    FILE* fm = std::fopen(metaPath, "rb");
    if (fm) {
        P3MPHeaderV2 hdr{};
        if (std::fread(&hdr, sizeof(hdr), 1, fm) == 1 &&
            std::memcmp(hdr.magic, "P3MP", 4) == 0 && hdr.version == 2) {
            aspectRatio_ = std::max(0.2f, hdr.aspectRatio);
            std::memcpy(contentRect_, hdr.contentRect, sizeof(contentRect_));
            std::memcpy(affineU_, hdr.affineU, sizeof(affineU_));
            std::memcpy(affineV_, hdr.affineV, sizeof(affineV_));
            axisSign_[0] = hdr.axisSign[0];
            axisSign_[1] = hdr.axisSign[1];
            axisIdx_[0] = hdr.axisIdx[0];
            axisIdx_[1] = hdr.axisIdx[1];
            if (hdr.numRooms > 0) {
                rooms_.resize(hdr.numRooms);
                std::fread(rooms_.data(), sizeof(P3MPRoom), hdr.numRooms, fm);
            }
            if (hdr.numExits > 0) {
                exits_.resize(hdr.numExits);
                std::fread(exits_.data(), sizeof(P3MPExit), hdr.numExits, fm);
            }
        }
        std::fclose(fm);
    }

    FILE* ft = std::fopen(texPath, "rb");
    if (!ft) return false;
    std::setvbuf(ft, sMapIoBuf, _IOFBF, sizeof(sMapIoBuf));
    Tex3DS_Texture t3x = Tex3DS_TextureImportStdio(ft, &mapTex_, nullptr, false);
    std::fclose(ft);
    if (!t3x) return false;

    C3D_TexSetFilter(&mapTex_, GPU_LINEAR, GPU_LINEAR);
    C3D_TexSetWrap(&mapTex_, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    const Tex3DS_SubTexture* base = Tex3DS_GetSubTexture(t3x, 0);
    float bLeft = base ? base->left : 0.0f;
    float bRight = base ? base->right : 1.0f;
    float bTop = base ? base->top : 1.0f;
    float bBottom = base ? base->bottom : 0.0f;
    float u0 = contentRect_[0], v0 = contentRect_[1];
    float u1 = contentRect_[2], v1 = contentRect_[3];
    subTex_.width = (u16)std::max(1.0f, (u1 - u0) * 256.0f);
    subTex_.height = (u16)std::max(1.0f, (v1 - v0) * 256.0f);
    subTex_.left = bLeft + u0 * (bRight - bLeft);
    subTex_.right = bLeft + u1 * (bRight - bLeft);
    subTex_.top = bTop + v0 * (bBottom - bTop);
    subTex_.bottom = bTop + v1 * (bBottom - bTop);
    mapImg_.tex = &mapTex_;
    mapImg_.subtex = &subTex_;
    Tex3DS_TextureFree(t3x);
    hasMap_ = true;
    return true;
}

int BottomMapUI::findRoomForPos(const Zone& zone, const Vec3& pos) const {
    const P3ZActor* actors = zone.actors();
    uint32_t na = zone.numActors();
    float bestVol = 1e30f;
    int bestRoom = -1;
    for (uint32_t i = 0; i < na; ++i) {
        if (actors[i].type != 6) continue;
        const auto& a = actors[i];
        if (std::abs(pos.x - a.pos[0]) <= a.extent[0] &&
            std::abs(pos.y - a.pos[1]) <= a.extent[1] &&
            std::abs(pos.z - a.pos[2]) <= a.extent[2]) {
            float vol = a.extent[0] * a.extent[1] * a.extent[2];
            if (vol < bestVol) {
                bestVol = vol;
                bestRoom = std::atoi(a.tag);
            }
        }
    }
    return bestRoom;
}

const P3MPRoom* BottomMapUI::findRoomEntry(int roomId) const {
    if (roomId < 0) return nullptr;
    for (const auto& r : rooms_) {
        if (r.roomId == roomId) return &r;
    }
    return nullptr;
}

void BottomMapUI::worldToCanvasUV(const Vec3& pos, int roomId, float& outU, float& outV) const {
    const P3MPRoom* rm = findRoomEntry(roomId);
    if (rm && (rm->flags & 1u)) {
        const float p[3] = {pos.x, pos.y, pos.z};
        int i0 = std::min<int>(2, axisIdx_[0]);
        int i1 = std::min<int>(2, axisIdx_[1]);
        float s0 = std::max(0.1f, rm->worldMax[i0] - rm->worldMin[i0]);
        float s1 = std::max(0.1f, rm->worldMax[i1] - rm->worldMin[i1]);
        float tu = (p[i0] - rm->worldMin[i0]) / s0;
        float tv = (p[i1] - rm->worldMin[i1]) / s1;
        if (axisSign_[0] < 0.0f) tu = 1.0f - tu;
        if (axisSign_[1] < 0.0f) tv = 1.0f - tv;
        tu = std::clamp(tu, 0.06f, 0.94f);
        tv = std::clamp(tv, 0.06f, 0.94f);
        outU = rm->uvBBox[0] + tu * (rm->uvBBox[2] - rm->uvBBox[0]);
        outV = rm->uvBBox[1] + tv * (rm->uvBBox[3] - rm->uvBBox[1]);
        return;
    }
    outU = affineU_[0] * pos.x + affineU_[1] * pos.y + affineU_[2] * pos.z + affineU_[3];
    outV = affineV_[0] * pos.x + affineV_[1] * pos.y + affineV_[2] * pos.z + affineV_[3];
}

void BottomMapUI::drawDiamond(float cx, float cy, float r, float z, u32 col) const {
    C2D_DrawTriangle(cx, cy - r, col, cx + r, cy, col, cx - r, cy, col, z);
    C2D_DrawTriangle(cx - r, cy, col, cx + r, cy, col, cx, cy + r, col, z);
}

void BottomMapUI::handleTouch(bool touchDown, bool touchHeld, int tx, int ty,
                              float& outCamOrbitX, float& outCamOrbitY) {
    outCamOrbitX = 0.0f;
    outCamOrbitY = 0.0f;

    if (touchDown && ty >= 214) {
        if (tx < 106) mode_ = BottomMode::FullMap;
        else if (tx < 214) mode_ = BottomMode::SplitCamMap;
        else mode_ = BottomMode::Diagnostics;
        dragging_ = false;
        return;
    }

    if (mode_ == BottomMode::FullMap) {
        if (touchDown && tx >= 286 && ty < 86) {
            if (ty < 30) zoom_ = std::min(3.2f, zoom_ + 0.35f);
            else if (ty < 58) zoom_ = std::max(0.85f, zoom_ - 0.35f);
            else recenterPending_ = true;
            return;
        }
        if (touchHeld) {
            if (!dragging_) { dragging_ = true; prevTx_ = tx; prevTy_ = ty; }
            else {
                panX_ = std::clamp(panX_ + float(tx - prevTx_), -220.0f, 220.0f);
                panY_ = std::clamp(panY_ + float(ty - prevTy_), -180.0f, 180.0f);
                prevTx_ = tx; prevTy_ = ty;
            }
        } else {
            dragging_ = false;
        }
    } else if (mode_ == BottomMode::SplitCamMap) {
        if (touchHeld && tx >= 180 && ty < 214) {
            if (!dragging_) {
                dragging_ = true;
                prevTx_ = tx;
                prevTy_ = ty;
            } else {
                int dx = tx - prevTx_;
                int dy = ty - prevTy_;
                prevTx_ = tx;
                prevTy_ = ty;
                outCamOrbitX = std::clamp(dx * 0.25f, -3.5f, 3.5f);
                outCamOrbitY = std::clamp(dy * 0.25f, -3.5f, 3.5f);
            }
        } else {
            dragging_ = false;
        }
    } else {
        dragging_ = false;
    }
}

void BottomMapUI::draw(const Zone& zone, const Player& player, const GameProgression& prog,
                       const char* diagText, bool mapRevealAssist,
                       bool bossActive, const Vec3& bossPos) {
    const float z = 0.5f;
    pulseTimer_ += 0.06f;

    if (mode_ == BottomMode::Diagnostics) {
        C2D_TextBufClear(textBuf_);
        C2D_Text txt;
        C2D_TextParse(&txt, textBuf_, diagText);
        C2D_TextOptimize(&txt);
        C2D_DrawText(&txt, C2D_WithColor, 8.0f, 6.0f, z, 0.42f, 0.42f, C2D_Color32(235, 225, 255, 255));
        C2D_DrawRectSolid(250.0f, 4.0f, z, 64.0f, 20.0f, C2D_Color32(62, 46, 98, 230));
        C2D_Text tRdbg;
        C2D_TextParse(&tRdbg, textBuf_, "[RDBG]");
        C2D_TextOptimize(&tRdbg);
        C2D_DrawText(&tRdbg, C2D_WithColor, 257.0f, 7.0f, z, 0.40f, 0.40f, C2D_Color32(248, 226, 150, 255));
    } else {
        bool full = (mode_ == BottomMode::FullMap);
        float vpX = full ? 6.0f : 4.0f;
        float vpY = full ? 6.0f : 8.0f;
        float vpW = full ? 308.0f : 172.0f;
        float vpH = full ? 202.0f : 198.0f;

        C2D_DrawRectSolid(vpX, vpY, z, vpW, vpH, C2D_Color32(18, 14, 28, 255));

        if (isPrincessArena_) {
            // Circular burgundy/gold boss arena schematic for Zone_PrincessChambers
            float cx = vpX + vpW * 0.5f;
            float cy = vpY + vpH * 0.5f;
            float rOuter = std::min(vpW, vpH) * 0.40f;
            C2D_DrawCircleSolid(cx, cy, z, rOuter + 3.0f, C2D_Color32(215, 175, 85, 255));
            C2D_DrawCircleSolid(cx, cy, z, rOuter, C2D_Color32(78, 24, 48, 255));
            C2D_DrawCircleSolid(cx, cy, z, rOuter * 0.45f, C2D_Color32(106, 36, 62, 255));

            auto arenaPt = [&](const Vec3& p, float& mx, float& my) {
                float sx = std::clamp(p.x / 28.0f, -0.92f, 0.92f);
                float sz = std::clamp(p.z / 28.0f, -0.92f, 0.92f);
                mx = cx + sx * rOuter;
                my = cy - sz * rOuter;
            };
            if (bossActive) {
                float bx, by;
                arenaPt(bossPos, bx, by);
                drawDiamond(bx, by, 5.5f, z, C2D_Color32(255, 220, 120, 255));
            }
            float px, py;
            arenaPt(player.feetPos(), px, py);
            float fx = std::sin(player.yaw()), fz = -std::cos(player.yaw());
            float rx = -fz, rz = fx;
            C2D_DrawTriangle(px + fx * 6.5f, py + fz * 6.5f, C2D_Color32(255, 110, 175, 255),
                             px - fx * 3.5f + rx * 4.0f, py - fz * 3.5f + rz * 4.0f, C2D_Color32(255, 240, 248, 255),
                             px - fx * 3.5f - rx * 4.0f, py - fz * 3.5f - rz * 4.0f, C2D_Color32(255, 240, 248, 255), z);
            C2D_TextBufClear(textBuf_);
            C2D_Text tArena;
            C2D_TextParse(&tArena, textBuf_, "DISTORTED MEMORY");
            C2D_TextOptimize(&tArena);
            C2D_DrawText(&tArena, C2D_WithColor, cx - 50.0f, vpY + 8.0f, z, 0.36f, 0.36f, C2D_Color32(245, 215, 145, 255));
        } else {
            // Preserve exact native aspect ratio inside viewport box
            float drawW, drawH;
            if (vpW / vpH > aspectRatio_) {
                drawH = vpH * (full ? (0.94f * zoom_) : 0.96f);
                drawW = drawH * aspectRatio_;
            } else {
                drawW = vpW * (full ? (0.94f * zoom_) : 0.96f);
                drawH = drawW / aspectRatio_;
            }

            float pU = 0.5f, pV = 0.5f;
            int pRoom = player.currentRoomId();
            if (pRoom < 0) pRoom = findRoomForPos(zone, player.feetPos());
            worldToCanvasUV(player.feetPos(), pRoom, pU, pV);
            if (full && recenterPending_) {
                panX_ = (0.5f - pU) * drawW;
                panY_ = (0.5f - pV) * drawH;
                recenterPending_ = false;
            }

            float rx0 = vpX + (vpW - drawW) * 0.5f + (full ? panX_ : 0.0f);
            float ry0 = vpY + (vpH - drawH) * 0.5f + (full ? panY_ : 0.0f);

            bool hasMemento = prog.has(Ability::Memento) || mapRevealAssist;

            if (hasMap_ && hasMemento) {
                float sx = drawW / std::max(1.0f, float(subTex_.width));
                float sy = drawH / std::max(1.0f, float(subTex_.height));
                C2D_DrawImageAt(mapImg_, rx0, ry0, z, nullptr, sx, sy);

                uint64_t visited = (zoneIdx_ >= 0 && zoneIdx_ < 9) ? prog.visitedRooms[zoneIdx_] : 0ULL;
                // Fog-of-war dim unvisited rooms unless Map Reveal Assist is enabled
                if (!mapRevealAssist) {
                    for (const auto& rm : rooms_) {
                        bool isVis = (rm.roomId >= 0 && rm.roomId < 64) && ((visited & (1ULL << rm.roomId)) != 0);
                        if (!isVis) {
                            float bx0 = rx0 + rm.uvBBox[0] * drawW;
                            float by0 = ry0 + rm.uvBBox[1] * drawH;
                            float bw = (rm.uvBBox[2] - rm.uvBBox[0]) * drawW;
                            float bh = (rm.uvBBox[3] - rm.uvBBox[1]) * drawH;
                            C2D_DrawRectSolid(bx0, by0, z, bw, bh, C2D_Color32(18, 14, 28, 225));
                        }
                    }
                }

                // Current room highlight pulse
                const P3MPRoom* curRm = findRoomEntry(pRoom);
                if (curRm) {
                    float bx0 = rx0 + curRm->uvBBox[0] * drawW;
                    float by0 = ry0 + curRm->uvBBox[1] * drawH;
                    float bw = (curRm->uvBBox[2] - curRm->uvBBox[0]) * drawW;
                    float bh = (curRm->uvBBox[3] - curRm->uvBBox[1]) * drawH;
                    u8 alpha = (u8)(55 + 35 * std::sin(pulseTimer_));
                    C2D_DrawRectSolid(bx0, by0, z, bw, bh, C2D_Color32(100, 225, 255, alpha));
                }

                // World actors projected room-locally first
                const P3ZActor* actors = zone.actors();
                for (uint32_t i = 0; i < zone.numActors(); ++i) {
                    uint8_t t = actors[i].type;
                    if (t != 1 && t != 2 && t != 3 && t != 12) continue;
                    Vec3 ap{actors[i].pos[0], actors[i].pos[1], actors[i].pos[2]};
                    int arm = findRoomForPos(zone, ap);
                    if (!mapRevealAssist && arm >= 0 && arm < 64 && ((visited & (1ULL << arm)) == 0) && t != 1) {
                        continue;
                    }
                    float u = 0.0f, v = 0.0f;
                    worldToCanvasUV(ap, arm, u, v);
                    float mx = rx0 + u * drawW;
                    float my = ry0 + v * drawH;
                    if (mx < vpX || mx > vpX + vpW || my < vpY || my > vpY + vpH) continue;
                    if (t == 2)      drawDiamond(mx, my, full ? 3.5f : 2.6f, z, C2D_Color32(80, 235, 145, 255));
                    else if (t == 1) drawDiamond(mx, my, full ? 3.0f : 2.2f, z, C2D_Color32(105, 185, 255, 255));
                    else if (t == 3) drawDiamond(mx, my, full ? 3.2f : 2.4f, z, C2D_Color32(255, 215, 95, 255));
                    else if (t == 12 && actors[i].subtype == 1)
                        drawDiamond(mx, my, full ? 3.6f : 2.6f, z, C2D_Color32(255, 230, 65, 255));
                }

                // Exit labels in Full Map mode (measured, clamped left of + / - / C, vertically de-overlapped, pill backdrop)
                C2D_TextBufClear(textBuf_);
                if (full && !exits_.empty()) {
                    struct ExitLbl { C2D_Text txt; float x, y, w, h; };
                    std::vector<ExitLbl> lbls;
                    lbls.reserve(exits_.size());
                    const float minX = vpX + 5.0f;
                    const float minY = vpY + 3.0f;
                    const float maxRight = 282.0f;
                    for (const auto& ex : exits_) {
                        ExitLbl el{};
                        C2D_TextParse(&el.txt, textBuf_, ex.label);
                        C2D_TextOptimize(&el.txt);
                        C2D_TextGetDimensions(&el.txt, 0.28f, 0.28f, &el.w, &el.h);
                        float maxX = std::max(minX, maxRight - el.w - 4.0f);
                        float maxY = std::max(minY, vpY + vpH - el.h - 4.0f);
                        el.x = std::clamp(rx0 + ex.uv[0] * drawW - el.w * 0.5f, minX, maxX);
                        el.y = std::clamp(ry0 + ex.uv[1] * drawH - (el.h + 4.0f), minY, maxY);
                        lbls.push_back(el);
                    }
                    for (int iter = 0; iter < 4; ++iter) {
                        for (size_t i = 0; i < lbls.size(); ++i) {
                            for (size_t j = i + 1; j < lbls.size(); ++j) {
                                ExitLbl& a = lbls[i];
                                ExitLbl& b = lbls[j];
                                if (a.x - 4.0f < b.x + b.w + 4.0f && b.x - 4.0f < a.x + a.w + 4.0f) {
                                    float dy = b.y - a.y;
                                    if (std::abs(dy) < 13.0f) {
                                        float shift = (13.0f - std::abs(dy)) * 0.55f;
                                        if (dy >= 0.0f) { a.y -= shift; b.y += shift; }
                                        else            { b.y -= shift; a.y += shift; }
                                        a.y = std::clamp(a.y, minY, std::max(minY, vpY + vpH - a.h - 4.0f));
                                        b.y = std::clamp(b.y, minY, std::max(minY, vpY + vpH - b.h - 4.0f));
                                    }
                                }
                            }
                        }
                    }
                    for (const auto& el : lbls) {
                        C2D_DrawRectSolid(el.x - 3.0f, el.y - 1.5f, z, el.w + 6.0f, el.h + 3.0f, C2D_Color32(14, 10, 26, 205));
                        C2D_DrawText(&el.txt, C2D_WithColor, el.x, el.y, z, 0.28f, 0.28f, C2D_Color32(255, 208, 128, 255));
                    }
                }

                // Sybil directional arrow rotated via linear 2x3 part of zone projection
                float px = rx0 + pU * drawW;
                float py = ry0 + pV * drawH;
                float fwdX = std::sin(player.yaw());
                float fwdZ = std::cos(player.yaw());
                float du = 0.0f, dv = 0.0f;
                if (axisIdx_[1] == 1) {
                    // Tower: horizontal X, keep upward arrow clear
                    du = axisSign_[0] * fwdX;
                    dv = axisSign_[1] * fwdZ;
                } else {
                    du = affineU_[0] * fwdX + affineU_[2] * fwdZ;
                    dv = affineV_[0] * fwdX + affineV_[2] * fwdZ;
                }
                float dl = std::sqrt(du * du + dv * dv);
                if (dl < 1e-5f) { du = 0.0f; dv = -1.0f; }
                else { du /= dl; dv /= dl; }
                float rw = -dv, rh = du;
                float sz = full ? 6.5f : 5.2f;
                // White outline chevron
                C2D_DrawTriangle(px + du * (sz + 1.5f), py + dv * (sz + 1.5f), C2D_Color32(255, 255, 255, 255),
                                 px - du * (sz * 0.6f) + rw * (sz * 0.72f), py - dv * (sz * 0.6f) + rh * (sz * 0.72f), C2D_Color32(255, 255, 255, 255),
                                 px - du * (sz * 0.6f) - rw * (sz * 0.72f), py - dv * (sz * 0.6f) - rh * (sz * 0.72f), C2D_Color32(255, 255, 255, 255), z);
                // Rose-pink interior
                C2D_DrawTriangle(px + du * sz, py + dv * sz, C2D_Color32(255, 95, 165, 255),
                                 px - du * (sz * 0.45f) + rw * (sz * 0.52f), py - dv * (sz * 0.45f) + rh * (sz * 0.52f), C2D_Color32(255, 145, 200, 255),
                                 px - du * (sz * 0.45f) - rw * (sz * 0.52f), py - dv * (sz * 0.45f) - rh * (sz * 0.52f), C2D_Color32(255, 145, 200, 255), z);
            } else {
                C2D_TextBufClear(textBuf_);
                C2D_Text tNoMap;
                C2D_TextParse(&tNoMap, textBuf_, "Find Memento\nin Castle Sansa\nto reveal map");
                C2D_TextOptimize(&tNoMap);
                C2D_DrawText(&tNoMap, C2D_WithColor, vpX + 14.0f, vpY + vpH * 0.36f, z, 0.38f, 0.38f, C2D_Color32(195, 180, 225, 230));
            }
        }

        if (full) {
            // Zoom +/- and Recenter [C] buttons
            C2D_DrawRectSolid(288.0f, 8.0f, z, 24.0f, 22.0f, C2D_Color32(45, 36, 70, 225));
            C2D_DrawRectSolid(288.0f, 34.0f, z, 24.0f, 22.0f, C2D_Color32(45, 36, 70, 225));
            C2D_DrawRectSolid(288.0f, 60.0f, z, 24.0f, 22.0f, C2D_Color32(65, 48, 98, 225));
            C2D_Text tPlus, tMinus, tCenter;
            C2D_TextParse(&tPlus, textBuf_, "+"); C2D_TextOptimize(&tPlus);
            C2D_TextParse(&tMinus, textBuf_, "-"); C2D_TextOptimize(&tMinus);
            C2D_TextParse(&tCenter, textBuf_, "C"); C2D_TextOptimize(&tCenter);
            C2D_DrawText(&tPlus, C2D_WithColor, 295.0f, 10.0f, z, 0.55f, 0.55f, C2D_Color32(240, 230, 255, 255));
            C2D_DrawText(&tMinus, C2D_WithColor, 297.0f, 35.0f, z, 0.55f, 0.55f, C2D_Color32(240, 230, 255, 255));
            C2D_DrawText(&tCenter, C2D_WithColor, 295.0f, 63.0f, z, 0.48f, 0.48f, C2D_Color32(245, 220, 145, 255));
        } else {
            // Right-side Touch Camera Pad
            C2D_DrawRectSolid(182.0f, 6.0f, z, 132.0f, 202.0f, C2D_Color32(26, 20, 40, 255));
            C2D_DrawRectSolid(182.0f, 6.0f, z, 132.0f, 2.0f, C2D_Color32(115, 85, 165, 255));
            C2D_DrawRectSolid(247.0f, 92.0f, z, 2.0f, 24.0f, C2D_Color32(85, 65, 120, 180));
            C2D_DrawRectSolid(236.0f, 103.0f, z, 24.0f, 2.0f, C2D_Color32(85, 65, 120, 180));

            C2D_TextBufClear(textBuf_);
            char info[96];
            std::snprintf(info, sizeof(info), "TOUCH CAM\nKeys:%d Rm:%d", prog.smallKeys, player.currentRoomId());
            C2D_Text tInfo;
            C2D_TextParse(&tInfo, textBuf_, info); C2D_TextOptimize(&tInfo);
            C2D_DrawText(&tInfo, C2D_WithColor, 194.0f, 16.0f, z, 0.45f, 0.45f, C2D_Color32(205, 190, 235, 255));
        }
    }

    // Bottom mode switcher bar
    const char* labels[3] = {"MAP", "CAM+MAP", "DIAG"};
    for (int i = 0; i < 3; ++i) {
        bool active = ((int)mode_ == i);
        u32 col = active ? C2D_Color32(110, 72, 165, 255) : C2D_Color32(32, 26, 48, 255);
        float bx = float(i) * 107.0f;
        C2D_DrawRectSolid(bx, 214.0f, z, 106.0f, 26.0f, col);
        C2D_Text tLab;
        C2D_TextParse(&tLab, textBuf_, labels[i]);
        C2D_TextOptimize(&tLab);
        C2D_DrawText(&tLab, C2D_WithColor, bx + 22.0f, 220.0f, z, 0.45f, 0.45f, C2D_Color32(245, 238, 255, 255));
    }
}
