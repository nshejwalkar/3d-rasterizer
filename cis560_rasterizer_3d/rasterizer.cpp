// Uncomment to enable per-frame timing breakdown.
// Per-pixel sections (bary_zbuf/interp/texture/shade_write) add ~5ms overhead — disable for clean benchmarks.
// NOTE: per-pixel timing macros (TACCUM inside the pixel loop) are NOT thread-safe;
//       enable PROFILE_RENDER only when temporarily switching back to single-threaded builds.
// #define PROFILE_RENDER

#include <chrono>
#ifdef PROFILE_RENDER
using _Clock = std::chrono::high_resolution_clock;
using _ms    = std::chrono::duration<double, std::milli>;
#  define TSTART(v)    auto _t_##v = _Clock::now()
#  define TACCUM(v, f) m_timings.f += _ms(_Clock::now() - _t_##v).count()
#else
#  define TSTART(v)
#  define TACCUM(v, f)
#endif

#include "rasterizer.h"
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/string_cast.hpp>

#include "constants.h"
#include "debug.h"
#include "camera.h"
#include <algorithm>
#include "polygon.h"
#include <QThreadPool>
#include "tiletask.h"

Rasterizer::Rasterizer(const std::vector<Polygon>& polygons)
    : m_polygons(polygons)
{}

float Rasterizer::computeSubTriangleArea(const glm::vec2& v1,
                                         const glm::vec2& v2,
                                         const glm::vec2& v3) const {
    const glm::vec2 a = v2 - v1;
    const glm::vec2 b = v3 - v1;
    const float twiceArea = a.x * b.y - a.y * b.x;
    return 0.5f * std::abs(twiceArea);
}


// DONT USE THIS FUNCTION FOR 3D
BarycentricWeights Rasterizer::ComputeBarycentricWeights(const Polygon& p,
                                                         const Triangle& t,
                                                         const glm::vec2 &fragPos) const {

    glm::vec2 v1(p.VertAt(t.m_indices[0]).m_pos.x, p.VertAt(t.m_indices[0]).m_pos.y);
    glm::vec2 v2(p.VertAt(t.m_indices[1]).m_pos.x, p.VertAt(t.m_indices[1]).m_pos.y);
    glm::vec2 v3(p.VertAt(t.m_indices[2]).m_pos.x, p.VertAt(t.m_indices[2]).m_pos.y);

    float s = computeSubTriangleArea(v1, v2, v3);
    float s1 = computeSubTriangleArea(fragPos, v2, v3) / s;
    float s2 = computeSubTriangleArea(fragPos, v1, v3) / s;
    float s3 = computeSubTriangleArea(fragPos, v2, v1) / s;
    float z = 0.f;

    return BarycentricWeights(s1, s2, s3, 0.f, 0.f, 0.f, z);
}

bool Rasterizer::ConsultAndWriteToZBuffer(const int x, const int y, const float candidate_z) {
    float cur_z = m_zbuffer[y*SCREEN_WIDTH+x];
    if (candidate_z < cur_z) {
        m_zbuffer[y*SCREEN_WIDTH+x] = candidate_z;
        return true;
    }
    return false;
}

void Rasterizer::resetZBuffer() {
    m_zbuffer.assign(m_zbuffer.size(), std::numeric_limits<float>::infinity());
}

// pass triangle by copy and fill in proj_verts
Triangle Rasterizer::projectTriangleFromWorldtoPixelSpace(const glm::mat4 proj_mat,
                                                          const glm::mat4 view_mat,
                                                          const Polygon& p,
                                                          const Triangle t,
                                                          std::array<Vertex,3>& pv) const {

    Triangle proj_tri;  // same indices in p.m_verts
    std::copy(std::begin(t.m_indices), std::end(t.m_indices), std::begin(proj_tri.m_indices));

    for (int i=0; i<3; i++) {
        Vertex vert = p.VertAt(proj_tri.m_indices[i]);  // get a copy

        glm::vec4 unhomo = proj_mat * view_mat * vert.m_pos;
        unhomo /= unhomo.w;

        vert.m_pos = {(unhomo.x+1)*(SCREEN_WIDTH/2),
                      (1-unhomo.y)*(SCREEN_HEIGHT/2),
                      unhomo.z,
                      unhomo.w};

        pv[i] = vert;
    }

    return proj_tri;
};

// calculate this for every pixel. triangle is in pixel space
BarycentricWeights Rasterizer::perspectiveCorrectBarycentricWeights(const Triangle& t,
                                                                    std::array<Vertex,3>& pv,
                                                                    const glm::vec2& fragPos) const {
    glm::vec2 v1(pv[0].m_pos.x, pv[0].m_pos.y);
    glm::vec2 v2(pv[1].m_pos.x, pv[1].m_pos.y);
    glm::vec2 v3(pv[2].m_pos.x, pv[2].m_pos.y);

    float s = computeSubTriangleArea(v1, v2, v3);
    float s1 = computeSubTriangleArea(fragPos, v2, v3) / s;
    float s2 = computeSubTriangleArea(fragPos, v1, v3) / s;
    float s3 = computeSubTriangleArea(fragPos, v2, v1) / s;

    // Precompute s/z terms once here so perspectiveCorrectInterpolateAttrib
    // can reuse them without re-dividing (called 3x per pixel for u, v, normal).
    const float ws1 = s1 / pv[0].m_pos.z;
    const float ws2 = s2 / pv[1].m_pos.z;
    const float ws3 = s3 / pv[2].m_pos.z;

    return BarycentricWeights(s1, s2, s3, ws1, ws2, ws3, 1.f / (ws1 + ws2 + ws3));
}

// returns the same type that was put in
// ws1/ws2/ws3 (= s/z) are precomputed in perspectiveCorrectBarycentricWeights,
// so no per-call divisions here.
template <typename T>
T Rasterizer::perspectiveCorrectInterpolateAttrib(const T &v1attrib,
                                                  const T &v2attrib,
                                                  const T &v3attrib,
                                                  const BarycentricWeights& bw) const {
    return bw.pc_z * ((v1attrib * bw.ws1) + (v2attrib * bw.ws2) + (v3attrib * bw.ws3));
}

void Rasterizer::RenderTriangle(const Polygon& p,
                                const Triangle& t,
                                std::array<Vertex,3>& proj_verts,
                                QImage& result) {

    // compute bounding box of the triangle
    const float minX = std::min({proj_verts[0].m_pos.x, proj_verts[1].m_pos.x, proj_verts[2].m_pos.x});
    const float maxX = std::max({proj_verts[0].m_pos.x, proj_verts[1].m_pos.x, proj_verts[2].m_pos.x});
    const float minY = std::min({proj_verts[0].m_pos.y, proj_verts[1].m_pos.y, proj_verts[2].m_pos.y});
    const float maxY = std::max({proj_verts[0].m_pos.y, proj_verts[1].m_pos.y, proj_verts[2].m_pos.y});

    // does the bounding box go entirely off the screen?
    if (maxX <= 0.f || minX >= SCREEN_WIDTH || maxY <= 0.f || minY >= SCREEN_HEIGHT) return;

    TSTART(tsetup);
    const Vertex& v0 = proj_verts[0];
    const Vertex& v1 = proj_verts[1];
    const Vertex& v2 = proj_verts[2];

    // Edge-function rasterization: replaces scanline intersection + xLeft/xRight logic.
    // For edge vi→vj:  E(P) = A*P.x + B*P.y + C
    //   A = vi.y - vj.y,  B = vj.x - vi.x,  C = -(A*vi.x + B*vi.y)
    // Incremental stepping:  E(x+1,y) = E(x,y)+A;  E(x,y+1) = E(x,y)+B  — only additions in the inner loop.
    const float A01 = v0.m_pos.y - v1.m_pos.y,  B01 = v1.m_pos.x - v0.m_pos.x;
    const float A12 = v1.m_pos.y - v2.m_pos.y,  B12 = v2.m_pos.x - v1.m_pos.x;
    const float A20 = v2.m_pos.y - v0.m_pos.y,  B20 = v0.m_pos.x - v2.m_pos.x;
    // No C constants — edge functions seeded vertex-relative (see row_e init below) to avoid
    // catastrophic cancellation when summing O(512²) terms that nearly cancel to a small value.
    // For a small triangle (far from camera), the true e ≈ 0.01 but old-form error ≈ 1e-4 → sign flip → black patches.

    // S = E01(v2) = signed parallelogram area.  Negative for front-facing (CW) triangles in screen space.
    // Barycentric weights fall directly out of edge values:  s1=E12/S (v0), s2=E20/S (v1), s3=E01/S (v2).
    // Fold rcpS/z_i into per-triangle constants rSz_i — saves 3 divisions per pixel vs computing s_i/z_i separately.
    // Also vertex-relative to avoid the same cancellation issue.
    const float S    = A01*(v2.m_pos.x - v0.m_pos.x) + B01*(v2.m_pos.y - v0.m_pos.y);
    const float rSz0 = 1.f / (S * v0.m_pos.z);  // rcpS / z0
    const float rSz1 = 1.f / (S * v1.m_pos.z);  // rcpS / z1
    const float rSz2 = 1.f / (S * v2.m_pos.z);  // rcpS / z2

    // Top-left fill rule intentionally omitted for now.
    // Incremental float stepping accumulates ~3e-5 error over 512 steps, which exceeds the -1e-5 bias
    // and causes boundary pixels to be skipped by the TL-edge triangle → black seam lines on symmetric meshes.
    // With z-buffer + opaque rendering, double-drawing shared edges from both adjacent triangles is harmless.
    // Re-add with a proper float tolerance (> max accumulated step error) when implementing tile multithreading.
    TACCUM(tsetup, tri_setup_ms);

    // Cache raw pointers once per triangle — avoids Qt per-pixel overhead on texture reads and pixel writes.
    // QImage backing store is already in memory; constBits()/bits() just gives us the flat array pointer.
    uint32_t* const pixelBuf  = reinterpret_cast<uint32_t*>(result.bits());
    const QRgb* const texBits = p.mp_texture
        ? reinterpret_cast<const QRgb*>(p.mp_texture->constBits()) : nullptr;
    const int texW = p.mp_texture ? p.mp_texture->width()  : 0;
    const int texH = p.mp_texture ? p.mp_texture->height() : 0;

    // Lighting direction is constant for the entire triangle.
    const glm::vec4 viewDir = glm::normalize(-m_camera.m_forward);

    const int xStart = std::max(0,                  (int)std::ceil(minX));
    const int xEnd   = std::min((int)SCREEN_WIDTH,  (int)std::ceil(maxX));
    const int yStart = std::max(0,                  (int)std::ceil(minY));
    const int yEnd   = std::min((int)SCREEN_HEIGHT, (int)std::ceil(maxY));

    // Seed edge functions vertex-relative: E_ij(xStart,yStart) = A*(xStart-vi.x) + B*(yStart-vi.y).
    // Keeps intermediate values O(screen_size) instead of O(screen_size²), eliminating cancellation error.
    float row_e01 = A01*(xStart - v0.m_pos.x) + B01*(yStart - v0.m_pos.y);
    float row_e12 = A12*(xStart - v1.m_pos.x) + B12*(yStart - v1.m_pos.y);
    float row_e20 = A20*(xStart - v2.m_pos.x) + B20*(yStart - v2.m_pos.y);

    for (int y = yStart; y < yEnd; ++y, row_e01 += B01, row_e12 += B12, row_e20 += B20) {
        float e01 = row_e01, e12 = row_e12, e20 = row_e20;
        for (int x = xStart; x < xEnd; ++x, e01 += A01, e12 += A12, e20 += A20) {

            // Half-space test: inside if all edge functions <= 0 (CW, S<0).
            if (e01 > 0.f || e12 > 0.f || e20 > 0.f) continue;

            // Barycentric weights directly from edge values — no sub-triangle area calls.
            // ws_i = s_i/z_i = (E_i/S)/z_i = E_i * rSz_i  (rSz_i is precomputed per-triangle).
            TSTART(tbary);
            const float ws1 = e12 * rSz0;  // weight for v0, z-divided
            const float ws2 = e20 * rSz1;  // weight for v1, z-divided
            const float ws3 = e01 * rSz2;  // weight for v2, z-divided
            const float pc_z = 1.f / (ws1 + ws2 + ws3);
            const bool z_pass = ConsultAndWriteToZBuffer(x, y, pc_z);
            TACCUM(tbary, bary_zbuf_ms);
            if (!z_pass) continue;

            // Perspective-correct attribute interpolation — inlined (no function-call overhead).
            TSTART(tinterp);
            const float u      = pc_z * (v0.m_uv[0]*ws1 + v1.m_uv[0]*ws2 + v2.m_uv[0]*ws3);
            const float v_tex  = pc_z * (v0.m_uv[1]*ws1 + v1.m_uv[1]*ws2 + v2.m_uv[1]*ws3);
            const glm::vec4 normal = pc_z * (v0.m_normal*ws1 + v1.m_normal*ws2 + v2.m_normal*ws3);
            TACCUM(tinterp, interp_ms);

            TSTART(ttex);
            const float lambda = glm::clamp(glm::dot(normal, viewDir), 0.f, 1.f)*0.7f + 0.3f;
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
            TACCUM(ttex, texture_ms);

            TSTART(twrite);
            // (int)(x + 0.5f) rounds to nearest without touching FPU rounding mode (std::lround does).
            const int r = std::clamp((int)(color[0] + 0.5f), 0, 255);
            const int g = std::clamp((int)(color[1] + 0.5f), 0, 255);
            const int b = std::clamp((int)(color[2] + 0.5f), 0, 255);
            pixelBuf[y * (int)SCREEN_WIDTH + x] = 0xFF000000u | (uint32_t(r) << 16) | (uint32_t(g) << 8) | uint32_t(b);
            TACCUM(twrite, shade_write_ms);
        }
    }
}



QImage Rasterizer::RenderScene()
{
#ifdef PROFILE_RENDER
    m_timings.reset();
#endif

    TSTART(setup);
    resetZBuffer();
    QImage result(512, 512, QImage::Format_RGB32);
    // Fill the image with black pixels.
    result.fill(qRgb(0.f, 0.f, 0.f));
    TACCUM(setup, setup_ms);

    TSTART(matrices);
    // std::cout << "rerendered" << std::endl;
    // printCamera(m_camera);
    glm::mat4 view_mat = m_camera.viewMatrix();
    glm::mat4 proj_mat = m_camera.perspProjMatrix();
    TACCUM(matrices, matrices_ms);

    // Project and back-face cull all triangles single-threaded before spawning tile tasks.
    // Tile tasks get read-only access to projTris; waitForDone() ensures the vector outlives them.
    TSTART(proj);
    std::vector<ProjTri> projTris;
    projTris.reserve(1024);
    for (Polygon& p : m_polygons) {
        for (const Triangle& t : p.m_tris) {
            std::array<Vertex,3> pv;
            projectTriangleFromWorldtoPixelSpace(proj_mat, view_mat, p, t, pv);

            // back face culling: screen-space signed area < 0 means front-facing (Y is flipped)
            const float signed_area =
                (pv[1].m_pos.x - pv[0].m_pos.x) * (pv[2].m_pos.y - pv[0].m_pos.y)
              - (pv[1].m_pos.y - pv[0].m_pos.y) * (pv[2].m_pos.x - pv[0].m_pos.x);
            if (signed_area >= 0) continue;

            projTris.push_back({&p, pv});
        }
    }
    TACCUM(proj, projection_ms);

    // Spawn one TileTask per tile. 512/128 = 4 per axis → 16 tasks total.
    // Each task writes to a disjoint rect of pixelBuf and zbuf — no locks needed anywhere.
    uint32_t* pixelBuf     = reinterpret_cast<uint32_t*>(result.bits());
    float*    zbuf         = m_zbuffer.data();
    const glm::vec4 viewDir = glm::normalize(-m_camera.m_forward);
    QThreadPool* pool      = QThreadPool::globalInstance();

    const int tilesX = (int)SCREEN_WIDTH  / TILE_SIZE;
    const int tilesY = (int)SCREEN_HEIGHT / TILE_SIZE;
    for (int tj = 0; tj < tilesY; ++tj) {
        for (int ti = 0; ti < tilesX; ++ti) {
            const int x0 = ti * TILE_SIZE;
            const int y0 = tj * TILE_SIZE;
            const int x1 = std::min(x0 + TILE_SIZE, (int)SCREEN_WIDTH);
            const int y1 = std::min(y0 + TILE_SIZE, (int)SCREEN_HEIGHT);
            // TileTask is auto-deleted by Qt after run() returns (default QRunnable behaviour).
            pool->start(new TileTask(x0, y0, x1, y1, pixelBuf, zbuf, &projTris, viewDir));
        }
    }
    pool->waitForDone();

#ifdef PROFILE_RENDER
    LOG("--- Timing breakdown (ms) ---");
    LOG("  setup (zbuf+img):  " << m_timings.setup_ms);
    LOG("  matrices:          " << m_timings.matrices_ms);
    LOG("  projection:        " << m_timings.projection_ms);
    // tri_setup/bary_zbuf/interp/texture/shade_write are tracked inside RenderTriangle,
    // which is no longer called from RenderScene in the tile path — those fields will read 0.
#endif

    return result;
}

void Rasterizer::ClearScene()
{
    m_polygons.clear();
}
