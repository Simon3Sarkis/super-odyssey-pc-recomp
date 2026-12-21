// See game_cursor.h. The pointer is a few polygons painted over each other; units: 1 = its height, the tip at 0, 0.
#include "game_cursor.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

#include <stdio.h>
#include "../rt.h"  // (LOG)
#include "../settings.h"

const float k_cap_outline[22][2] = {
    {0.000f, 0.536f}, {0.019f, 0.464f}, {0.057f, 0.429f}, {0.151f, 0.429f}, {0.170f, 0.464f}, {0.321f, 0.214f},
    {0.453f, 0.071f}, {0.560f, 0.020f}, {0.660f, 0.000f}, {0.755f, 0.071f}, {0.792f, 0.143f}, {0.830f, 0.571f},
    {0.887f, 0.571f}, {0.981f, 0.643f}, {1.000f, 0.714f}, {0.887f, 0.857f}, {0.623f, 0.960f}, {0.400f, 0.964f},
    {0.170f, 0.964f}, {0.094f, 0.929f}, {0.038f, 0.821f}, {0.019f, 0.714f}};

namespace {

struct Color { float r, g, b, a; };
struct Layer {
    std::vector<ImVec2> pts;
    float grow;  // the edge moved out (the rim)
    float fade;  // > 0: a soft edge this wide (the shadow)
    float dy;
    Color top, bottom;
};

const Color kRed = {250, 14, 20, 255}, kDeep = {206, 2, 12, 255}, kWhite = {255, 255, 255, 255},
            kGrey = {232, 232, 232, 255}, kShadow = {0, 0, 0, 105};
const float kReach = 0.16f;  // how far rim and shadow go past the outlines

std::vector<ImVec2> cap(float cx, float cy, float h, float deg) {
    float a = deg * 3.14159265f / 180, cs = cosf(a), sn = sinf(a), w = h * 53.0f / 28.0f;
    std::vector<ImVec2> r;
    for (auto &q : k_cap_outline) {
        float x = (q[0] - 0.5f) * w, y = (q[1] - 0.5f) * h;
        r.push_back(ImVec2(cx + x * cs - y * sn, cy + x * sn + y * cs));
    }
    return r;
}

std::vector<Layer> pointer(bool pressed) {
    std::vector<ImVec2> arrow = {{0.05f, 0.06f}, {0.05f, 0.74f}, {0.235f, 0.60f}, {0.62f, 0.60f}};
    // (pressed: the colours swapped, the cap tipped up a little, as if tapped)
    std::vector<ImVec2> hat = pressed ? cap(0.63f, 0.83f, 0.27f, -30) : cap(0.62f, 0.86f, 0.27f, -14);
    Color in0 = pressed ? kWhite : kRed, in1 = pressed ? kGrey : kDeep, rim0 = pressed ? kRed : kWhite,
          rim1 = pressed ? kDeep : kWhite;
    return {{arrow, 0.05f, 0.09f, 0.03f, kShadow, kShadow}, {hat, 0.03f, 0.08f, 0.03f, kShadow, kShadow},
            {arrow, 0.05f, 0, 0, rim0, rim1},               {arrow, 0.004f, 0, 0, in0, in1},
            {hat, 0.035f, 0, 0, rim0, rim1},                {hat, 0, 0, 0, in0, in1}};
}

// Signed distance to a polygon's edge, negative inside
float edge_distance(const std::vector<ImVec2> &p, float x, float y) {
    float best = 1e9f;
    bool in = false;
    for (size_t i = 0, j = p.size() - 1; i < p.size(); j = i++) {
        float ex = p[i].x - p[j].x, ey = p[i].y - p[j].y, qx = x - p[j].x, qy = y - p[j].y, l = ex * ex + ey * ey;
        float t = l > 0 ? fminf(fmaxf((qx * ex + qy * ey) / l, 0), 1) : 0, dx = qx - ex * t, dy = qy - ey * t;
        best = fminf(best, dx * dx + dy * dy);
        if ((p[j].y > y) != (p[i].y > y) && x < ex * (y - p[j].y) / ey + p[j].x) in = !in;
    }
    return in ? -sqrtf(best) : sqrtf(best);
}

SDL_Cursor *make(bool pressed, float h) {
    int hot = (int)ceilf(kReach * h) + 1, n = hot + (int)ceilf((1 + kReach) * h) + 1;
    std::vector<float> px((size_t)n * n * 4, 0.0f);  // premultiplied
    for (const Layer &l : pointer(pressed)) {
        float y0 = 1e9f, y1 = -1e9f;
        for (ImVec2 q : l.pts) y0 = fminf(y0, q.y), y1 = fmaxf(y1, q.y);
        for (int j = 0; j < n; j++) {
            float y = (j - hot + 0.5f) / h - l.dy, m = fminf(fmaxf((y - y0) / (y1 - y0), 0), 1);
            const float c[4] = {l.top.r + (l.bottom.r - l.top.r) * m, l.top.g + (l.bottom.g - l.top.g) * m,
                                l.top.b + (l.bottom.b - l.top.b) * m, l.top.a + (l.bottom.a - l.top.a) * m};
            for (int i = 0; i < n; i++) {
                float d = edge_distance(l.pts, (i - hot + 0.5f) / h, y) - l.grow, cover;
                if (l.fade > 0) cover = fminf(fmaxf(1 - d / l.fade, 0), 1), cover *= cover;
                else cover = fminf(fmaxf(0.5f - d * h, 0), 1);
                float a = cover * c[3] / 255;
                if (a <= 0) continue;
                float *q = &px[((size_t)j * n + i) * 4];
                for (int k = 0; k < 3; k++) q[k] = c[k] * a + q[k] * (1 - a);
                q[3] = 255 * a + q[3] * (1 - a);
            }
        }
    }
    SDL_Surface *s = SDL_CreateSurface(n, n, SDL_PIXELFORMAT_RGBA32);
    if (!s) return NULL;
    for (int j = 0; j < n; j++)
        for (int i = 0; i < n; i++) {
            const float *q = &px[((size_t)j * n + i) * 4];
            Uint8 *o = (Uint8 *)s->pixels + (size_t)j * s->pitch + i * 4;
            for (int k = 0; k < 3; k++) o[k] = q[3] > 0 ? (Uint8)fminf(q[k] * 255 / q[3] + 0.5f, 255) : 0;
            o[3] = (Uint8)fminf(q[3] + 0.5f, 255);
        }
    const char *out = getenv("ODYSSEY_CURSOR_OUT");  // (tests: the pictures as <name>0.bmp and <name>1.bmp)
    if (out) {
        char path[600];
        snprintf(path, sizeof path, "%s%d.bmp", out, pressed);
        SDL_SaveBMP(s, path);
    }
    SDL_Cursor *c = SDL_CreateColorCursor(s, hot, hot);
    if (!c) LOG("[cursor] %d x %d pointer: %s\n", n, n, SDL_GetError());
    SDL_DestroySurface(s);
    return c;
}

}  // namespace

float game_cursor_height(float window_h) { return fminf(fmaxf(window_h * 0.042f, 22), 160); }

void game_cursor_sync(SDL_Window *w) {
    static SDL_Cursor *cur[2];
    static float made;  // (the height they were made at; -1: that failed, the system's arrow stays)
    static bool ours;
    int ph = 0;
    if (!w || !SDL_GetWindowSizeInPixels(w, NULL, &ph) || ph <= 0) return;
    if (!g_settings.game_cursor) {
        if (ours) SDL_SetCursor(SDL_GetDefaultCursor()), ours = false;
        return;
    }
    // (SDL takes the picture in window units and scales it by the display's density itself where the two differ)
    float density = SDL_GetWindowPixelDensity(w), h = roundf(game_cursor_height((float)ph) / (density > 0 ? density : 1));
    if (fabsf(made) != h) {
        SDL_Cursor *fresh[2] = {make(false, h), make(true, h)};
        SDL_SetCursor(SDL_GetDefaultCursor());  // (the one shown must not be freed)
        ours = false;
        for (int i = 0; i < 2; i++) {
            if (cur[i]) SDL_DestroyCursor(cur[i]);
            cur[i] = fresh[i];
        }
        made = cur[0] ? h : -h;
    }
    SDL_Cursor *want = SDL_GetMouseState(NULL, NULL) && cur[1] ? cur[1] : cur[0];
    if (want && (!ours || SDL_GetCursor() != want)) SDL_SetCursor(want), ours = true;
}

void game_cursor_draw(ImDrawList *dl, ImVec2 p, float h, bool pressed) {
    for (const Layer &l : pointer(pressed)) {
        std::vector<ImVec2> q;
        float y0 = 1e9f, y1 = -1e9f;
        for (ImVec2 v : l.pts) {
            q.push_back(ImVec2(p.x + v.x * h, p.y + (v.y + l.dy) * h));
            y0 = fminf(y0, q.back().y), y1 = fmaxf(y1, q.back().y);
        }
        ImU32 top = IM_COL32((int)l.top.r, (int)l.top.g, (int)l.top.b, (int)l.top.a);
        ImU32 bottom = IM_COL32((int)l.bottom.r, (int)l.bottom.g, (int)l.bottom.b, (int)l.bottom.a);
        int at = dl->VtxBuffer.Size;
        // (the rim: round joins, so a line and a disc each; the shadow one flat shape, or the overlaps would show)
        if (l.grow > 0.01f && l.fade <= 0)
            for (size_t i = 0; i < q.size(); i++) {
                dl->AddLine(q[i], q[(i + 1) % q.size()], IM_COL32_WHITE, l.grow * 2 * h);
                dl->AddCircleFilled(q[i], l.grow * h, IM_COL32_WHITE);
            }
        dl->AddConcavePolyFilled(q.data(), (int)q.size(), l.fade > 0 ? top : IM_COL32_WHITE);
        if (l.fade <= 0) {  // (top to bottom)
            ImVec4 a = ImGui::ColorConvertU32ToFloat4(top), b = ImGui::ColorConvertU32ToFloat4(bottom);
            for (int i = at; i < dl->VtxBuffer.Size; i++) {
                ImDrawVert &v = dl->VtxBuffer[i];
                float m = fminf(fmaxf((v.pos.y - y0) / (y1 - y0), 0), 1);
                ImU32 c = ImGui::ColorConvertFloat4ToU32(ImVec4(a.x + (b.x - a.x) * m, a.y + (b.y - a.y) * m, a.z + (b.z - a.z) * m, 1));
                v.col = (c & ~IM_COL32_A_MASK) | (v.col & IM_COL32_A_MASK);
            }
        }
    }
}
