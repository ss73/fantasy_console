#include "teapot_geom.h"

#include <math.h>
#include <stdbool.h>
#include <string.h>

#include "teapot_data.h"

#define SIDE   (GEOM_N + 1)
#define VERTS  (GEOM_PATCHES * SIDE * SIDE)
#define BUCKETS 1024

static float model[VERTS][3];                            // z up, as the data has it
static uint16_t tris[GEOM_TRIS][3];
static float vx[VERTS], vy[VERTS], vz[VERTS];            // view space: x right, y up, z away
static int16_t sx[VERTS], sy[VERTS];
static geom_tri vis[GEOM_TRIS];                          // visible, before sorting
static uint16_t key[GEOM_TRIS];
static uint16_t count[BUCKETS + 1];

static void bernstein(float t, float b[4]) {
    float s = 1.0f - t;
    b[0] = s * s * s;
    b[1] = 3.0f * t * s * s;
    b[2] = 3.0f * t * t * s;
    b[3] = t * t * t;
}

void geom_init(void) {
    int nv = 0, nt = 0;
    for (int p = 0; p < GLUT_TEAPOT_N_INPUT_PATCHES; p++) {
        // rim, body, lid and bottom go round all four quadrants; handle and spout are mirrored
        int copies = p < 6 ? 4 : 2;
        for (int c = 0; c < copies; c++) {
            float cp[16][3];
            for (int k = 0; k < 16; k++) {
                const float *s = cpdata_teapot[patchdata_teapot[p][k]];
                float x = s[0], y = s[1], z = s[2];
                if (p < 6) {
                    for (int q = 0; q < c; q++) { float t = x; x = -y; y = t; }   // 90 degrees about z
                } else if (c == 1) {
                    y = -y;
                }
                cp[k][0] = x; cp[k][1] = y; cp[k][2] = z;
            }
            bool mirrored = p >= 6 && c == 1;
            int base = nv;
            for (int i = 0; i <= GEOM_N; i++) {
                float bu[4];
                bernstein((float)i / GEOM_N, bu);
                for (int j = 0; j <= GEOM_N; j++) {
                    float bv[4], pt[3] = { 0, 0, 0 };
                    bernstein((float)j / GEOM_N, bv);
                    for (int a = 0; a < 4; a++)
                        for (int b = 0; b < 4; b++)
                            for (int d = 0; d < 3; d++)
                                pt[d] += bu[a] * bv[b] * cp[a * 4 + b][d];
                    memcpy(model[nv++], pt, sizeof pt);
                }
            }
            for (int i = 0; i < GEOM_N; i++)
                for (int j = 0; j < GEOM_N; j++) {
                    uint16_t a = (uint16_t)(base + i * SIDE + j), b = (uint16_t)(a + SIDE);
                    uint16_t cc = (uint16_t)(b + 1), d = (uint16_t)(a + 1);
                    if (mirrored) { uint16_t t = b; b = d; d = t; }   // mirroring turns the winding over
                    tris[nt][0] = a; tris[nt][1] = b; tris[nt][2] = cc; nt++;
                    tris[nt][0] = a; tris[nt][1] = cc; tris[nt][2] = d; nt++;
                }
        }
    }
    // Make the normals point outwards: check one body triangle against the direction from the axis
    const uint16_t *t = tris[(4 * GEOM_N * GEOM_N + GEOM_N * GEOM_N / 2) * 2];   // body, first quadrant
    float e1[3], e2[3], n[3], m[3];
    for (int d = 0; d < 3; d++) {
        e1[d] = model[t[1]][d] - model[t[0]][d];
        e2[d] = model[t[2]][d] - model[t[0]][d];
        m[d] = (model[t[0]][d] + model[t[1]][d] + model[t[2]][d]) / 3.0f;
    }
    n[0] = e1[1] * e2[2] - e1[2] * e2[1];
    n[1] = e1[2] * e2[0] - e1[0] * e2[2];
    n[2] = e1[0] * e2[1] - e1[1] * e2[0];
    if (n[0] * m[0] + n[1] * m[1] < 0)
        for (int i = 0; i < GEOM_TRIS; i++) { uint16_t s = tris[i][1]; tris[i][1] = tris[i][2]; tris[i][2] = s; }
}

int geom_frame(float yaw, float pitch, geom_tri *out) {
    const float cy = cosf(yaw), sy_ = sinf(yaw), cp = cosf(pitch), sp = sinf(pitch);
    const float dist = 11.0f, focal = 330.0f;
    for (int i = 0; i < VERTS; i++) {
        // centre the teapot, turn it about its own vertical axis, then tilt it towards the viewer
        float x = model[i][0] - 0.2f, y = model[i][1], z = model[i][2] - 1.55f;
        float x1 = x * cy - y * sy_, y1 = x * sy_ + y * cy;
        // model (x, y, z up) to view (x, z, -y) is a rotation, not a mirror, so cross products keep
        // pointing outwards; then a tilt about x that brings the top towards the camera
        float Y0 = z, Z0 = -y1;
        float X = x1, Y = Y0 * cp + Z0 * sp, Z = Z0 * cp - Y0 * sp + dist;
        vx[i] = X; vy[i] = Y; vz[i] = Z;
        sx[i] = (int16_t)lrintf(160.0f + focal * X / Z);
        sy[i] = (int16_t)lrintf(124.0f - focal * Y / Z);
    }
    // light from the upper left, a little in front
    const float L[3] = { -0.48f, 0.64f, -0.60f };
    int n = 0;
    float zmin = 1e9f, zmax = -1e9f;
    static float depth[GEOM_TRIS];
    for (int i = 0; i < GEOM_TRIS; i++) {
        const uint16_t *t = tris[i];
        int x0 = sx[t[0]], y0 = sy[t[0]], x1 = sx[t[1]], y1 = sy[t[1]], x2 = sx[t[2]], y2 = sy[t[2]];
        if ((x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0) == 0)
            continue;                                    // covers no pixels
        float e1[3] = { vx[t[1]] - vx[t[0]], vy[t[1]] - vy[t[0]], vz[t[1]] - vz[t[0]] };
        float e2[3] = { vx[t[2]] - vx[t[0]], vy[t[2]] - vy[t[0]], vz[t[2]] - vz[t[0]] };
        float nx = e1[1] * e2[2] - e1[2] * e2[1];
        float ny = e1[2] * e2[0] - e1[0] * e2[2];
        float nz = e1[0] * e2[1] - e1[1] * e2[0];
        float cx = vx[t[0]] + vx[t[1]] + vx[t[2]], cyy = vy[t[0]] + vy[t[1]] + vy[t[2]];
        float cz = vz[t[0]] + vz[t[1]] + vz[t[2]];
        if (nx * cx + ny * cyy + nz * cz >= 0)
            continue;                                    // faces away from the camera
        float len = sqrtf(nx * nx + ny * ny + nz * nz);
        if (len == 0)
            continue;
        nx /= len; ny /= len; nz /= len;
        float diff = nx * L[0] + ny * L[1] + nz * L[2];
        if (diff < 0) diff = 0;
        float vl = sqrtf(cx * cx + cyy * cyy + cz * cz);  // towards the camera, for the highlight
        float hx = L[0] - cx / vl, hy = L[1] - cyy / vl, hz = L[2] - cz / vl;
        float hl = sqrtf(hx * hx + hy * hy + hz * hz);
        float spec = (nx * hx + ny * hy + nz * hz) / hl;
        spec = spec > 0 ? spec * spec : 0;
        spec *= spec; spec *= spec; spec *= spec;      // ^16
        float in = 0.10f + 0.72f * diff + 0.55f * spec;
        if (in > 1.0f) in = 1.0f;
        geom_tri *g = &vis[n];
        g->x[0] = (int16_t)x0; g->y[0] = (int16_t)y0;
        g->x[1] = (int16_t)x1; g->y[1] = (int16_t)y1;
        g->x[2] = (int16_t)x2; g->y[2] = (int16_t)y2;
        g->shade = (uint8_t)(1 + lrintf(in * 14.0f));
        depth[n] = cz;
        if (cz < zmin) zmin = cz;
        if (cz > zmax) zmax = cz;
        n++;
    }
    // painter's order: a counting sort on depth, farthest first
    memset(count, 0, sizeof count);
    float scale = zmax > zmin ? (BUCKETS - 1) / (zmax - zmin) : 0;
    for (int i = 0; i < n; i++) {
        key[i] = (uint16_t)(BUCKETS - 1 - (int)((depth[i] - zmin) * scale));
        count[key[i] + 1]++;
    }
    for (int b = 0; b < BUCKETS; b++)
        count[b + 1] += count[b];
    for (int i = 0; i < n; i++)
        out[count[key[i]]++] = vis[i];
    return n;
}
