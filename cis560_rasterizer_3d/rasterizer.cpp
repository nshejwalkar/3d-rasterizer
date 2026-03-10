// Uncomment to enable per-frame timing breakdown.
// Per-pixel sections (bary_zbuf/interp/texture/shade_write) add ~5ms overhead — disable for clean benchmarks.
#define PROFILE_RENDER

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

    return BarycentricWeights(s1, s2, s3, z);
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

    float z1 = pv[0].m_pos.z;
    float z2 = pv[1].m_pos.z;
    float z3 = pv[2].m_pos.z;

    return BarycentricWeights(s1, s2, s3, 1.f/(s1/z1 + s2/z2 + s3/z3));
}

// returns the same type that was put in
template <typename T>
T Rasterizer::perspectiveCorrectInterpolateAttrib(const T &v1attrib,
                                                  const T &v2attrib,
                                                  const T &v3attrib,
                                                  const BarycentricWeights& bw,
                                                  std::array<Vertex,3>& pv) const {
    glm::vec2 v1(pv[0].m_pos.x, pv[0].m_pos.y);
    glm::vec2 v2(pv[1].m_pos.x, pv[1].m_pos.y);
    glm::vec2 v3(pv[2].m_pos.x, pv[2].m_pos.y);

    float z1 = pv[0].m_pos.z;
    float z2 = pv[1].m_pos.z;
    float z3 = pv[2].m_pos.z;

    float s1 = bw.s1;
    float s2 = bw.s2;
    float s3 = bw.s3;
    float pc_z = bw.pc_z;

    return pc_z*((v1attrib*s1/z1) + (v2attrib*s2/z2) + (v3attrib*s3/z3));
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
    Vertex vert0 = proj_verts[0];
    Vertex vert1 = proj_verts[1];
    Vertex vert2 = proj_verts[2];

    std::array<Segment, 3> segments = {Segment(vert0, vert1),
                                       Segment(vert0, vert2),
                                       Segment(vert1, vert2)};
    TACCUM(tsetup, tri_setup_ms);

    // Cache raw pointers once per triangle — avoids Qt per-pixel overhead on texture reads and pixel writes.
    // QImage backing store is already in memory; constBits()/bits() just gives us the flat array pointer.
    uint32_t* const pixelBuf  = reinterpret_cast<uint32_t*>(result.bits());
    const QRgb* const texBits = p.mp_texture
        ? reinterpret_cast<const QRgb*>(p.mp_texture->constBits()) : nullptr;
    const int texW = p.mp_texture ? p.mp_texture->width()  : 0;
    const int texH = p.mp_texture ? p.mp_texture->height() : 0;

    // does the bounding box go partially off the screen?
    int yStart = std::max(0,                  (int)std::ceil(minY));
    int yEnd   = std::min((int)SCREEN_HEIGHT, (int)std::ceil(maxY));

    for (int scanline = yStart; scanline < yEnd; scanline++) {
        float xLeft = SCREEN_WIDTH;
        float xRight = 0.f;

        for (const Segment& segment : segments) {
            float xInt;
            if (segment.checkIntersection(scanline, &xInt)) {
                if (minX <= xInt && xInt <= maxX) {
                    xLeft = std::min(xLeft, xInt);
                    xRight = std::max(xRight, xInt);
                }
            }
        }

        // fill in all pixels in between xLeft and xRight
        int xStart = (int)std::ceil(xLeft);  // should round up to nearest int
        int xEnd = (int)std::ceil(xRight);
        // the bounding box could have been partially outside the screen, so one of these could be outside as well
        xStart = std::max(0, xStart);
        xEnd = std::min((int)SCREEN_WIDTH, xEnd);

        for (int x_i = xStart; x_i < xEnd; x_i++) {

            // BarycentricWeights bw = ComputeBarycentricWeights(p, t, glm::vec2(x_i, scanline));
            // FOR 3D: compute cand_z using bw
            TSTART(tbary);
            const BarycentricWeights pc_bw = perspectiveCorrectBarycentricWeights(t, proj_verts, glm::vec2(x_i, scanline));
            const bool z_pass = ConsultAndWriteToZBuffer(x_i, scanline, pc_bw.pc_z);
            TACCUM(tbary, bary_zbuf_ms);
            if (!z_pass) continue;

            TSTART(tinterp);
            float u = perspectiveCorrectInterpolateAttrib(vert0.m_uv[0],
                                                          vert1.m_uv[0],
                                                          vert2.m_uv[0],
                                                          pc_bw,
                                                          proj_verts);
            float v = perspectiveCorrectInterpolateAttrib(vert0.m_uv[1],
                                                          vert1.m_uv[1],
                                                          vert2.m_uv[1],
                                                          pc_bw,
                                                          proj_verts);
            glm::vec4 normal = perspectiveCorrectInterpolateAttrib(vert0.m_normal,
                                                                   vert1.m_normal,
                                                                   vert2.m_normal,
                                                                   pc_bw,
                                                                   proj_verts);
            TACCUM(tinterp, interp_ms);

            TSTART(ttex);
            float lambda = glm::clamp(glm::dot(normal, glm::normalize(-m_camera.m_forward)), 0.f, 1.f)*0.7 + 0.3;
            glm::vec3 color;
            if (texBits) {
                const int X = (int)glm::min(texW * u,           (float)(texW - 1));
                const int Y = (int)glm::min(texH * (1.0f - v),  (float)(texH - 1));
                const QRgb rgb = texBits[Y * texW + X];
                color = glm::vec3(qRed(rgb), qGreen(rgb), qBlue(rgb));
            } else {
                color = glm::vec3(255.f, 255.f, 255.f);
            }
            color *= lambda;
            TACCUM(ttex, texture_ms);

            TSTART(twrite);
            const int r = std::clamp((int)std::lround(color[0]), 0, 255);
            const int g = std::clamp((int)std::lround(color[1]), 0, 255);
            const int b = std::clamp((int)std::lround(color[2]), 0, 255);
            pixelBuf[scanline * (int)SCREEN_WIDTH + x_i] = 0xFF000000u | (uint32_t(r) << 16) | (uint32_t(g) << 8) | uint32_t(b);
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

    for (Polygon &p : this->m_polygons) {
        for (const Triangle &t : p.m_tris) {
            // after this, the single triangle will be projected to screen space, its vertices inside proj_verts.
            std::array<Vertex, 3> proj_verts;
            TSTART(proj);
            Triangle proj_tri = projectTriangleFromWorldtoPixelSpace(proj_mat, view_mat, p, t, proj_verts);
            TACCUM(proj, projection_ms);

            // back face culling: screen-space signed area < 0 means front-facing (Y is flipped)
            float signed_area = (proj_verts[1].m_pos.x - proj_verts[0].m_pos.x) * (proj_verts[2].m_pos.y - proj_verts[0].m_pos.y)
                              - (proj_verts[1].m_pos.y - proj_verts[0].m_pos.y) * (proj_verts[2].m_pos.x - proj_verts[0].m_pos.x);
            if (signed_area >= 0) continue;

            RenderTriangle(p, proj_tri, proj_verts, result);
        }
    }

#ifdef PROFILE_RENDER
    LOG("--- Timing breakdown (ms) ---");
    LOG("  setup (zbuf+img):  " << m_timings.setup_ms);
    LOG("  matrices:          " << m_timings.matrices_ms);
    LOG("  projection:        " << m_timings.projection_ms);
    LOG("  tri_setup:         " << m_timings.tri_setup_ms);
    LOG("  bary+zbuf:         " << m_timings.bary_zbuf_ms);
    LOG("  interp:            " << m_timings.interp_ms);
    LOG("  texture:           " << m_timings.texture_ms);
    LOG("  shade+write:       " << m_timings.shade_write_ms);
#endif

    return result;
}

void Rasterizer::ClearScene()
{
    m_polygons.clear();
}
