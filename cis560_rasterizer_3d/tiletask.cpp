#include "tiletask.h"
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>

TileTask::TileTask(int x0, int y0, int x1, int y1,
                   uint32_t* pixelBuf, float* zbuf,
                   const std::vector<ProjTri>* tris,
                   glm::vec4 viewDir)
    : m_x0(x0), m_y0(y0), m_x1(x1), m_y1(y1)
    , m_pixelBuf(pixelBuf), m_zbuf(zbuf)
    , m_tris(tris), m_viewDir(viewDir)
{}

void TileTask::run() {
    for (const ProjTri& pt : *m_tris) {
        const Vertex& v0 = pt.verts[0];
        const Vertex& v1 = pt.verts[1];
        const Vertex& v2 = pt.verts[2];

        // Bounding box, clamped to this tile's pixel region.
        const float minX = std::min({v0.m_pos.x, v1.m_pos.x, v2.m_pos.x});
        const float maxX = std::max({v0.m_pos.x, v1.m_pos.x, v2.m_pos.x});
        const float minY = std::min({v0.m_pos.y, v1.m_pos.y, v2.m_pos.y});
        const float maxY = std::max({v0.m_pos.y, v1.m_pos.y, v2.m_pos.y});

        const int xS = std::max(m_x0, (int)std::ceil(minX));
        const int xE = std::min(m_x1, (int)std::ceil(maxX));
        const int yS = std::max(m_y0, (int)std::ceil(minY));
        const int yE = std::min(m_y1, (int)std::ceil(maxY));
        if (xS >= xE || yS >= yE) continue;

        // Edge coefficients (same formulas as single-threaded RenderTriangle).
        const float A01 = v0.m_pos.y - v1.m_pos.y,  B01 = v1.m_pos.x - v0.m_pos.x;
        const float A12 = v1.m_pos.y - v2.m_pos.y,  B12 = v2.m_pos.x - v1.m_pos.x;
        const float A20 = v2.m_pos.y - v0.m_pos.y,  B20 = v0.m_pos.x - v2.m_pos.x;

        // S = signed parallelogram area; rSz_i folds rcpS/z_i for cheaper per-pixel bary weights.
        const float S    = A01*(v2.m_pos.x - v0.m_pos.x) + B01*(v2.m_pos.y - v0.m_pos.y);
        const float rSz0 = 1.f / (S * v0.m_pos.z);
        const float rSz1 = 1.f / (S * v1.m_pos.z);
        const float rSz2 = 1.f / (S * v2.m_pos.z);

        const QRgb* const texBits = pt.poly->mp_texture
            ? reinterpret_cast<const QRgb*>(pt.poly->mp_texture->constBits()) : nullptr;
        const int texW = pt.poly->mp_texture ? pt.poly->mp_texture->width()  : 0;
        const int texH = pt.poly->mp_texture ? pt.poly->mp_texture->height() : 0;

        // Vertex-relative seeding from (xS, yS) — avoids cancellation for small triangles.
        float row_e01 = A01*(xS - v0.m_pos.x) + B01*(yS - v0.m_pos.y);
        float row_e12 = A12*(xS - v1.m_pos.x) + B12*(yS - v1.m_pos.y);
        float row_e20 = A20*(xS - v2.m_pos.x) + B20*(yS - v2.m_pos.y);

        for (int y = yS; y < yE; ++y, row_e01 += B01, row_e12 += B12, row_e20 += B20) {
            float e01 = row_e01, e12 = row_e12, e20 = row_e20;
            for (int x = xS; x < xE; ++x, e01 += A01, e12 += A12, e20 += A20) {

                if (e01 > 0.f || e12 > 0.f || e20 > 0.f) continue;

                const float ws1  = e12 * rSz0;
                const float ws2  = e20 * rSz1;
                const float ws3  = e01 * rSz2;
                const float pc_z = 1.f / (ws1 + ws2 + ws3);

                // Z-buffer test — no lock needed: tile owns disjoint indices.
                float& z_slot = m_zbuf[y * (int)SCREEN_WIDTH + x];
                if (pc_z >= z_slot) continue;
                z_slot = pc_z;

                const float u     = pc_z * (v0.m_uv[0]*ws1 + v1.m_uv[0]*ws2 + v2.m_uv[0]*ws3);
                const float v_tex = pc_z * (v0.m_uv[1]*ws1 + v1.m_uv[1]*ws2 + v2.m_uv[1]*ws3);
                const glm::vec4 normal = pc_z * (v0.m_normal*ws1 + v1.m_normal*ws2 + v2.m_normal*ws3);

                const float lambda = glm::clamp(glm::dot(normal, m_viewDir), 0.f, 1.f)*0.7f + 0.3f;
                glm::vec3 color;
                if (texBits) {
                    const int X = (int)glm::min(texW * u,              (float)(texW - 1));
                    const int Y = (int)glm::min(texH * (1.0f - v_tex), (float)(texH - 1));
                    const QRgb rgb = texBits[Y * texW + X];
                    color = glm::vec3(qRed(rgb), qGreen(rgb), qBlue(rgb));
                } else {
                    color = glm::vec3(255.f, 255.f, 255.f);
                }
                color *= lambda;

                const int r = std::clamp((int)(color[0] + 0.5f), 0, 255);
                const int g = std::clamp((int)(color[1] + 0.5f), 0, 255);
                const int b = std::clamp((int)(color[2] + 0.5f), 0, 255);
                m_pixelBuf[y * (int)SCREEN_WIDTH + x] =
                    0xFF000000u | (uint32_t(r) << 16) | (uint32_t(g) << 8) | uint32_t(b);
            }
        }
    }
}
