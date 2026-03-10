#pragma once
#include "polygon.h"
#include "constants.h"
#include <QRunnable>
#include <glm/glm.hpp>
#include <array>
#include <vector>

// Projected triangle ready for rasterization: polygon ref + screen-space vertices.
struct ProjTri {
    const Polygon* poly;
    std::array<Vertex,3> verts;
};

// Tile size in pixels. 512/128 = 4 tiles per axis → 16 tiles total.
// Adjust smaller for finer load balancing (e.g. 64 → 64 tiles).
static constexpr int TILE_SIZE = 128;

// One QRunnable per tile. Each tile owns a disjoint rect of pixels and z-buffer entries
// so no mutexes are needed anywhere in the hot path.
class TileTask : public QRunnable {
public:
    TileTask(int x0, int y0, int x1, int y1,
             uint32_t* pixelBuf, float* zbuf,
             const std::vector<ProjTri>* tris,
             glm::vec4 viewDir);

    void run() override;

private:
    int m_x0, m_y0, m_x1, m_y1;
    uint32_t* m_pixelBuf;
    float*    m_zbuf;
    const std::vector<ProjTri>* m_tris;
    glm::vec4 m_viewDir;
};
