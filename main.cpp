// Robin Hood - merged C++17 + raylib 5.5 build
// Includes the stylized young Robin Hood character and the varied pine/oak/birch forest.
//
// Controls:
//   WASD        move         Shift  sprint      Space  jump
//   Mouse       look         LMB    attack
//   Hold T      tool wheel (move the mouse to pick, release T to equip)

#include "raylib.h"
#include "raymath.h"
#include "rlgl.h"

#if defined(PLATFORM_WEB)
#include <emscripten/emscripten.h>
#endif

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace {

// ---------------------------------------------------------------- tools ----
enum ToolId { TOOL_UNARMED = 0, TOOL_KNIFE = 1 };

struct Tool {
    const char* name;
    float reach;     // how far the attack reaches
    float damage;
    float duration;  // seconds per attack
};

// Add new tools here (bow, quarterstaff, ...) and the wheel grows automatically.
const Tool kTools[] = {
    {"UNARMED", 1.1f, 1.0f, 0.45f},
    {"KNIFE",   1.4f, 3.0f, 0.35f},
};
constexpr int kToolCount = sizeof(kTools) / sizeof(kTools[0]);

// ---------------------------------------------------------------- world ----
struct Circle { float x, z, r; };

struct Hut { Vector3 pos; float size; };
enum TreeKind { TREE_PINE = 0, TREE_OAK = 1, TREE_BIRCH = 2 };

// pos/height/crown are the original fields; the rest is filled in by DecorateTree().
struct Tree {
    Vector3 pos;
    float height;
    float crown;
    int kind = TREE_PINE;
    uint32_t seed = 0;
    float yaw = 0.0f;
    Vector2 lean{0.0f, 0.0f};  // sideways drift per metre of height
    float tint = 1.0f;         // per-tree brightness variation
};

uint32_t Hash32(uint32_t v) {
    v ^= v >> 16; v *= 0x7feb352dU;
    v ^= v >> 15; v *= 0x846ca68bU;
    v ^= v >> 16;
    return v;
}
// Deterministic 0..1 value for (seed, k) -- keeps tree looks stable without touching the world RNG.
float Rand01(uint32_t seed, uint32_t k) {
    return (Hash32(seed ^ (k * 0x9E3779B9U)) >> 8) / 16777216.0f;
}

void DecorateTree(Tree& t) {
    uint32_t bx, bz;
    memcpy(&bx, &t.pos.x, 4);
    memcpy(&bz, &t.pos.z, 4);
    t.seed = Hash32(bx ^ Hash32(bz + 0x1234567U));
    const bool forest = t.pos.z < -20.0f;
    const float k = Rand01(t.seed, 0);
    if (forest) t.kind = k < 0.58f ? TREE_PINE : (k < 0.84f ? TREE_OAK : TREE_BIRCH);   // mostly pines
    else        t.kind = k < 0.20f ? TREE_PINE : (k < 0.65f ? TREE_OAK : TREE_BIRCH);   // leafier near the village
    t.yaw = Rand01(t.seed, 1) * 2.0f * PI;
    t.lean = {(Rand01(t.seed, 2) - 0.5f) * 0.07f, (Rand01(t.seed, 3) - 0.5f) * 0.07f};
    t.tint = 0.88f + 0.24f * Rand01(t.seed, 4);
}
struct Dummy { Vector3 pos; float hp; float flash; };

struct World {
    std::vector<Hut> huts;
    std::vector<Tree> trees;
    std::vector<Dummy> dummies;
    std::vector<Circle> colliders;
    Vector3 wellPos{0.0f, 0.0f, 8.0f};
    Vector3 spawn{0.0f, 0.0f, 22.0f};
    float bounds = 85.0f;
};

World BuildWorld() {
    World w;

    // Village: a ring of huts around a plaza with a well. Forest lies to the north (-Z).
    const Vector3 hutSpots[] = {
        {-11, 0, 3}, {11, 0, 2}, {-14, 0, 14}, {14, 0, 13},
        {-7, 0, -6}, {7, 0, -7}, {-2, 0, 20}, {17, 0, 24}, {-18, 0, 25},
    };
    for (const Vector3& p : hutSpots) {
        w.huts.push_back({p, 4.0f});
        w.colliders.push_back({p.x, p.z, 2.6f});
    }
    w.colliders.push_back({w.wellPos.x, w.wellPos.z, 1.3f});

    w.dummies.push_back({{5.0f, 0.0f, 14.0f}, 10.0f, 0.0f});

    // Forest: dense trees north of z = -20, plus scattered trees on the village flanks.
    SetRandomSeed(42);
    auto rnd = [](float lo, float hi) {
        return lo + (hi - lo) * (float)GetRandomValue(0, 10000) / 10000.0f;
    };
    for (int i = 0; i < 420; i++) {
        float x = rnd(-w.bounds, w.bounds);
        float z = rnd(-w.bounds, -20.0f);
        float h = rnd(5.0f, 9.0f);
        w.trees.push_back({{x, 0, z}, h, rnd(1.4f, 2.2f)});
        w.colliders.push_back({x, z, 0.5f});
    }
    for (int i = 0; i < 90; i++) {
        float x = rnd(-w.bounds, w.bounds);
        if (fabsf(x) < 30.0f) continue;
        float z = rnd(-20.0f, w.bounds);
        float h = rnd(4.0f, 7.0f);
        w.trees.push_back({{x, 0, z}, h, rnd(1.3f, 1.9f)});
        w.colliders.push_back({x, z, 0.5f});
    }
    for (Tree& t : w.trees) DecorateTree(t);
    return w;
}

// --------------------------------------------------------------- player ----
struct Player {
    Vector3 pos{};
    float velY = 0.0f;
    bool onGround = true;
    float heading = 0.0f;      // radians; forward = (sin h, 0, cos h)
    int equipped = TOOL_UNARMED;
    float attackTimer = 0.0f;  // counts down from tool duration
    bool hitResolved = true;
    float radius = 0.35f;
};

struct Camera_ {
    float yaw = 0.0f;
    float pitch = 0.35f;
    float dist = 6.0f;
};

// ------------------------------------------------------------- drawing -----
// Tree atlas: one 128x128 texture holding four 64x64 cells, so the whole forest draws in a single batch.
//   (0,0) brown bark   (1,0) birch bark   (0,1) pine needles   (1,1) broadleaf foliage
Texture2D gTreeAtlas = {};

float Noise2(int x, int y, uint32_t seed) {
    return (Hash32((uint32_t)x * 374761393U ^ (uint32_t)y * 668265263U ^ seed) >> 8) / 16777216.0f;
}
float ValueNoise(float x, float y, uint32_t seed) {
    int xi = (int)floorf(x), yi = (int)floorf(y);
    float fx = x - xi, fy = y - yi;
    fx = fx * fx * (3.0f - 2.0f * fx);
    fy = fy * fy * (3.0f - 2.0f * fy);
    float a = Noise2(xi, yi, seed), b = Noise2(xi + 1, yi, seed);
    float c = Noise2(xi, yi + 1, seed), d = Noise2(xi + 1, yi + 1, seed);
    return Lerp(Lerp(a, b, fx), Lerp(c, d, fx), fy);
}
Color Shade(Color c, float f) {
    return {(unsigned char)Clamp(c.r * f, 0.0f, 255.0f), (unsigned char)Clamp(c.g * f, 0.0f, 255.0f),
            (unsigned char)Clamp(c.b * f, 0.0f, 255.0f), 255};
}

Texture2D MakeTreeAtlas() {
    const int S = 64, N = 128;
    Image img = GenImageColor(N, N, BLACK);
    Color* px = (Color*)img.data;
    for (int y = 0; y < N; y++) {
        for (int x = 0; x < N; x++) {
            const int cx = x / S, cy = y / S, lx = x % S, ly = y % S;
            Color c;
            if (cx == 0 && cy == 0) {  // bark: long vertical streaks plus dark cracks
                float n = ValueNoise(lx * 0.45f, ly * 0.07f, 11) * 0.6f + ValueNoise(lx * 1.3f, ly * 0.3f, 12) * 0.4f;
                float f = 0.65f + 0.6f * n;
                if (ValueNoise(lx * 0.8f, ly * 0.12f, 13) > 0.72f) f *= 0.6f;
                c = Shade({110, 78, 50, 255}, f);
            } else if (cx == 1 && cy == 0) {  // birch: pale with dark horizontal flecks
                float n = ValueNoise(lx * 0.2f, ly * 0.2f, 21);
                c = Shade({232, 228, 214, 255}, 0.85f + 0.2f * n);
                if (ValueNoise(lx * 0.12f, ly * 0.55f, 22) > 0.7f) c = Shade({48, 42, 38, 255}, 0.8f + 0.4f * n);
            } else if (cx == 0 && cy == 1) {  // pine needles: diagonal mottling
                float n = ValueNoise(lx * 0.3f + ly * 0.2f, ly * 0.35f - lx * 0.1f, 31) * 0.6f + Noise2(lx, ly, 32) * 0.4f;
                c = Shade({62, 128, 72, 255}, 0.55f + 0.7f * n);
            } else {  // broadleaf: leafy blotches with bright specks
                float blob = ValueNoise(lx * 0.18f, ly * 0.18f, 41);
                float speck = Noise2(lx / 2, ly / 2, 42);
                c = Shade({96, 164, 66, 255}, 0.55f + 0.45f * blob + 0.35f * speck);
            }
            px[y * N + x] = c;
        }
    }
    Texture2D tex = LoadTextureFromImage(img);
    UnloadImage(img);
    GenTextureMipmaps(&tex);
    SetTextureFilter(tex, TEXTURE_FILTER_TRILINEAR);
    return tex;
}

struct Cell { float u0, v0, u1, v1; };
Cell AtlasCell(int cx, int cy) {
    const float e = 1.5f / 128.0f;  // inset so neighbouring cells never bleed in
    return {cx * 0.5f + e, cy * 0.5f + e, cx * 0.5f + 0.5f - e, cy * 0.5f + 0.5f - e};
}

// One flat-shaded textured triangle. The normal is flipped to face away from `inside`,
// so winding never matters (culling is off for trees).
void EmitTri(Vector3 a, Vector2 ta, Vector3 b, Vector2 tb, Vector3 c, Vector2 tc, Vector3 inside, Color tint) {
    const Vector3 sun = {0.45f, 0.8f, 0.4f};
    Vector3 n = Vector3CrossProduct(Vector3Subtract(b, a), Vector3Subtract(c, a));
    Vector3 mid = Vector3Scale(Vector3Add(Vector3Add(a, b), c), 1.0f / 3.0f);
    if (Vector3DotProduct(n, Vector3Subtract(mid, inside)) < 0.0f) n = Vector3Negate(n);
    float len = Vector3Length(n), lit = 0.5f;
    if (len > 1e-8f) lit = 0.5f + 0.5f * fmaxf(0.0f, Vector3DotProduct(Vector3Scale(n, 1.0f / len), sun));
    rlColor4ub((unsigned char)(tint.r * lit), (unsigned char)(tint.g * lit), (unsigned char)(tint.b * lit), 255);
    rlTexCoord2f(ta.x, ta.y); rlVertex3f(a.x, a.y, a.z);
    rlTexCoord2f(tb.x, tb.y); rlVertex3f(b.x, b.y, b.z);
    rlTexCoord2f(tc.x, tc.y); rlVertex3f(c.x, c.y, c.z);
}

struct PPt { float r, y; };  // lathe profile point: radius at height

// Low-poly solid of revolution (trunks, cones, blobs). Profile runs bottom -> top; r == 0 makes a point.
// Each side face maps the whole atlas cell, so the texture repeats once per face.
void Lathe(Vector3 base, const PPt* prof, int np, int sides, float yaw, Vector2 lean,
           float jitter, uint32_t seed, Cell cell, Color tint) {
    constexpr int kMaxProf = 5, kMaxSides = 8;
    if (np > kMaxProf) np = kMaxProf;
    if (sides > kMaxSides) sides = kMaxSides;
    Vector3 ring[kMaxProf][kMaxSides];
    for (int j = 0; j < np; j++) {
        for (int i = 0; i < sides; i++) {
            float ang = yaw + (2.0f * PI * i) / sides;
            float r = prof[j].r;
            if (r > 0.0f) r *= 1.0f + jitter * (Rand01(seed, j * 16 + i) * 2.0f - 1.0f);
            ring[j][i] = {base.x + cosf(ang) * r + lean.x * prof[j].y, base.y + prof[j].y,
                          base.z + sinf(ang) * r + lean.y * prof[j].y};
        }
    }
    const float um = (cell.u0 + cell.u1) * 0.5f;
    for (int j = 0; j < np - 1; j++) {
        float v0 = Lerp(cell.v1, cell.v0, (float)j / (np - 1));
        float v1 = Lerp(cell.v1, cell.v0, (float)(j + 1) / (np - 1));
        float ym = (prof[j].y + prof[j + 1].y) * 0.5f;
        Vector3 inside = {base.x + lean.x * ym, base.y + ym, base.z + lean.y * ym};
        for (int i = 0; i < sides; i++) {
            int i2 = (i + 1) % sides;
            Vector2 ta = {cell.u0, v0}, tb = {cell.u1, v0}, tc = {cell.u1, v1}, td = {cell.u0, v1};
            if (prof[j].r <= 0.0f) ta = tb = {um, v0};
            if (prof[j + 1].r <= 0.0f) tc = td = {um, v1};
            float fv = 0.92f + 0.16f * Rand01(seed, 100 + j * 16 + i);  // per-facet brightness wobble
            Color col = {(unsigned char)Clamp(tint.r * fv, 0.0f, 255.0f), (unsigned char)Clamp(tint.g * fv, 0.0f, 255.0f),
                         (unsigned char)Clamp(tint.b * fv, 0.0f, 255.0f), 255};
            if (prof[j].r > 0.0f)     EmitTri(ring[j][i], ta, ring[j][i2], tb, ring[j + 1][i2], tc, inside, col);
            if (prof[j + 1].r > 0.0f) EmitTri(ring[j][i], ta, ring[j + 1][i2], tc, ring[j + 1][i], td, inside, col);
        }
    }
}

// Draws one tree's triangles. Call between rlBegin(RL_TRIANGLES)/rlEnd() with the atlas bound.
void DrawTreeGeometry(const Tree& t, bool far) {
    const Cell bark = AtlasCell(0, 0), birch = AtlasCell(1, 0), pine = AtlasCell(0, 1), leaf = AtlasCell(1, 1);
    const float h = t.height, cr = t.crown;
    auto col = [&](float r, float g, float b) {
        return Color{(unsigned char)Clamp(r * t.tint * 255.0f, 0.0f, 255.0f),
                     (unsigned char)Clamp(g * t.tint * 255.0f, 0.0f, 255.0f),
                     (unsigned char)Clamp(b * t.tint * 255.0f, 0.0f, 255.0f), 255};
    };
    auto at = [&](float y) { return Vector3{t.pos.x + t.lean.x * y, t.pos.y + y, t.pos.z + t.lean.y * y}; };
    // A lumpy foliage blob: unit profile scaled by radius R and vertical stretch.
    auto blob = [&](Vector3 centre, float R, float stretch, int sides, uint32_t seed, Cell cell, Color c) {
        const PPt unit[4] = {{0.0f, -0.75f}, {1.0f, -0.15f}, {0.78f, 0.55f}, {0.0f, 0.95f}};
        PPt p[4];
        for (int i = 0; i < 4; i++) p[i] = {unit[i].r * R, unit[i].y * R * stretch};
        Lathe(centre, p, 4, sides, Rand01(seed, 9) * 6.28f, t.lean, 0.16f, seed, cell, c);
    };

    switch (t.kind) {
    case TREE_PINE: {
        const PPt trunk[2] = {{0.38f, 0.0f}, {0.15f, h * 0.95f}};
        Lathe(t.pos, trunk, 2, 5, t.yaw, t.lean, 0.08f, t.seed, bark, col(1, 1, 1));
        const int tiers = far ? 3 : 4, sides = far ? 5 : 7;
        for (int k = 0; k < tiers; k++) {
            float f = (float)k / (tiers - 1);
            float y = h * (0.20f + 0.60f * f);          // tier base height
            float H = h * (0.42f - 0.12f * f);          // tier height
            float R = cr * (1.05f - 0.55f * f);         // tier radius
            const PPt cone[2] = {{R, 0.0f}, {0.0f, H}};
            float shade = 0.80f + 0.25f * f;            // darker low, lighter high
            Lathe(at(y), cone, 2, sides, t.yaw + k * 0.7f, t.lean, 0.14f, t.seed + k * 7, pine, col(shade, shade, shade));
        }
        break;
    }
    case TREE_OAK: {
        const PPt trunk[3] = {{0.45f, 0.0f}, {0.30f, h * 0.40f}, {0.20f, h * 0.68f}};
        Lathe(t.pos, trunk, 3, 5, t.yaw, t.lean, 0.08f, t.seed, bark, col(1, 1, 1));
        const int sides = far ? 5 : 6;
        if (far) {
            blob(at(h * 0.78f), cr * 1.45f, 0.85f, sides, t.seed + 1, leaf, col(0.80f, 0.92f, 0.85f));
        } else {
            float a = Rand01(t.seed, 5) * 2.0f * PI;
            Vector3 c0 = at(h * 0.78f);
            blob(c0, cr * 1.25f, 0.85f, sides, t.seed + 1, leaf, col(0.80f, 0.92f, 0.85f));
            blob({c0.x + cosf(a) * cr * 0.9f, at(h * 0.62f).y, c0.z + sinf(a) * cr * 0.9f},
                 cr * 0.85f, 0.85f, sides, t.seed + 2, leaf, col(0.72f, 0.85f, 0.78f));
            blob({c0.x + cosf(a + 3.6f) * cr * 0.8f, at(h * 0.9f).y, c0.z + sinf(a + 3.6f) * cr * 0.8f},
                 cr * 0.75f, 0.85f, sides, t.seed + 3, leaf, col(0.88f, 1.0f, 0.90f));
        }
        break;
    }
    case TREE_BIRCH: {
        const PPt trunk[2] = {{0.20f, 0.0f}, {0.11f, h}};
        Lathe(t.pos, trunk, 2, 5, t.yaw, t.lean, 0.06f, t.seed, birch, col(1, 1, 1));
        const int sides = far ? 5 : 6;
        Vector3 c0 = at(h * 0.82f);
        blob(c0, cr * 0.65f, 1.5f, sides, t.seed + 1, leaf, col(1.0f, 1.0f, 0.62f));
        if (!far) {
            float a = Rand01(t.seed, 5) * 2.0f * PI;
            blob({c0.x + cosf(a) * cr * 0.45f, at(h * 0.62f).y, c0.z + sinf(a) * cr * 0.45f},
                 cr * 0.5f, 1.4f, sides, t.seed + 2, leaf, col(0.95f, 1.0f, 0.58f));
            blob({c0.x - cosf(a) * cr * 0.35f, at(h * 1.0f).y, c0.z - sinf(a) * cr * 0.35f},
                 cr * 0.45f, 1.4f, sides, t.seed + 3, leaf, col(1.0f, 1.0f, 0.68f));
        }
        break;
    }
    }
}

// Draws every tree with the atlas bound once (single draw call per batch fill).
void DrawForest(const std::vector<Tree>& trees, Vector3 camPos) {
    rlDrawRenderBatchActive();  // flush earlier geometry so the atlas only applies to trees
    rlBegin(RL_TRIANGLES);      // switch the batch to triangles *first*: rlBegin() resets the texture on a mode change
    rlEnd();
    rlSetTexture(gTreeAtlas.id);
    rlDisableBackfaceCulling();
    for (const Tree& t : trees) {
        float dx = t.pos.x - camPos.x, dz = t.pos.z - camPos.z;
        float d2 = dx * dx + dz * dz;
        if (d2 > 120.0f * 120.0f) continue;
        rlCheckRenderBatchLimit(900);  // flushes (keeping the texture) if this tree might not fit
        rlBegin(RL_TRIANGLES);
        DrawTreeGeometry(t, d2 > 40.0f * 40.0f);  // cheaper trees when far away
        rlEnd();
    }
    rlDrawRenderBatchActive();
    rlSetTexture(0);
    rlEnableBackfaceCulling();
}

void DrawHutModel(const Hut& h) {
    DrawCube({h.pos.x, 1.1f, h.pos.z}, h.size, 2.2f, h.size, {200, 175, 130, 255});
    DrawCubeWires({h.pos.x, 1.1f, h.pos.z}, h.size, 2.2f, h.size, {110, 85, 55, 255});
    DrawCube({h.pos.x, 0.8f, h.pos.z + h.size * 0.5f + 0.01f}, 0.9f, 1.6f, 0.05f, {90, 60, 35, 255});  // door
    rlPushMatrix();
    rlTranslatef(h.pos.x, 2.2f, h.pos.z);
    rlRotatef(45.0f, 0, 1, 0);
    DrawCylinder({0, 0, 0}, 0.0f, h.size * 0.8f, 1.8f, 4, {140, 100, 50, 255});
    rlPopMatrix();
}

void DrawWell(Vector3 p) {
    DrawCylinder(p, 1.0f, 1.0f, 0.8f, 16, {130, 130, 135, 255});
    DrawCylinder({p.x, 0.7f, p.z}, 0.75f, 0.75f, 0.12f, 16, {30, 60, 90, 255});
    DrawCube({p.x - 0.9f, 1.5f, p.z}, 0.12f, 1.5f, 0.12f, {95, 65, 40, 255});
    DrawCube({p.x + 0.9f, 1.5f, p.z}, 0.12f, 1.5f, 0.12f, {95, 65, 40, 255});
    DrawCube({p.x, 2.3f, p.z}, 2.1f, 0.12f, 0.12f, {95, 65, 40, 255});
}

void DrawDummyModel(const Dummy& d) {
    Color straw = {210, 180, 90, 255};
    if (d.flash > 0.0f) straw = {230, 90, 70, 255};
    DrawCylinder(d.pos, 0.08f, 0.08f, 1.6f, 6, {95, 65, 40, 255});
    DrawCube({d.pos.x, 1.2f, d.pos.z}, 0.7f, 0.8f, 0.3f, straw);
    DrawCube({d.pos.x, 1.35f, d.pos.z}, 1.4f, 0.12f, 0.12f, {95, 65, 40, 255});
    DrawSphere({d.pos.x, 1.85f, d.pos.z}, 0.25f, straw);
}

void DrawEllipsoid(Vector3 center, Vector3 radii, Color color) {
    rlPushMatrix();
    rlTranslatef(center.x, center.y, center.z);
    rlScalef(radii.x, radii.y, radii.z);
    DrawSphere({0, 0, 0}, 1.0f, color);
    rlPopMatrix();
}

void DrawBoyRobin(const Player& p) {
    float tool = (p.attackTimer > 0.0f) ? 1.0f - p.attackTimer / kTools[p.equipped].duration : -1.0f;

    // A bright, storybook-adventure palette: forest greens, warm leather,
    // cream linen and natural skin tones.
    const Color tunic       = {48, 145, 76, 255};
    const Color tunicLight  = {78, 177, 96, 255};
    const Color tunicDark   = {31, 105, 57, 255};
    const Color leather     = {116, 72, 39, 255};
    const Color leatherLit  = {157, 105, 57, 255};
    const Color trousers    = {133, 91, 54, 255};
    const Color skin        = {238, 190, 145, 255};
    const Color skinShadow  = {204, 145, 105, 255};
    const Color hair        = {104, 61, 34, 255};
    const Color hatGreen    = {35, 111, 57, 255};

    rlPushMatrix();
    rlTranslatef(p.pos.x, p.pos.y, p.pos.z);
    rlRotatef(p.heading * RAD2DEG, 0, 1, 0);  // character faces +Z

    // Boots and legs. Overlapping rounded segments keep the silhouette soft.
    DrawEllipsoid({-0.13f, 0.13f, 0.055f}, {0.14f, 0.13f, 0.23f}, leather);
    DrawEllipsoid({ 0.13f, 0.13f, 0.055f}, {0.14f, 0.13f, 0.23f}, leather);
    DrawCapsule({-0.13f, 0.22f, 0}, {-0.14f, 0.64f, 0}, 0.095f, 8, 6, trousers);
    DrawCapsule({ 0.13f, 0.22f, 0}, { 0.14f, 0.64f, 0}, 0.095f, 8, 6, trousers);
    // Boot cuffs and a few understated seams.
    DrawCylinder({-0.13f, 0.27f, 0}, 0.105f, 0.105f, 0.10f, 12, leatherLit);
    DrawCylinder({ 0.13f, 0.27f, 0}, 0.105f, 0.105f, 0.10f, 12, leatherLit);

    // Tunic body: tapered-looking rounded torso with a flared split hem.
    DrawEllipsoid({0, 0.88f, 0}, {0.285f, 0.36f, 0.19f}, tunic);
    DrawEllipsoid({0, 0.65f, 0.015f}, {0.30f, 0.16f, 0.205f}, tunicDark);
    DrawCube({-0.105f, 0.61f, 0.018f}, 0.16f, 0.22f, 0.035f, tunic);
    DrawCube({ 0.105f, 0.61f, 0.018f}, 0.16f, 0.22f, 0.035f, tunicLight);
    // Collar, belt and small brass buckle.
    DrawEllipsoid({0, 1.135f, 0.015f}, {0.13f, 0.065f, 0.145f}, {225, 213, 171, 255});
    DrawCube({0, 0.83f, 0.195f}, 0.49f, 0.075f, 0.045f, leather);
    DrawCube({0, 0.83f, 0.222f}, 0.085f, 0.09f, 0.018f, {218, 174, 65, 255});
    DrawCube({0, 0.83f, 0.235f}, 0.045f, 0.05f, 0.012f, leather);
    // Short tunic lacing down the chest.
    for (int i = 0; i < 3; ++i) {
        float y = 1.07f - i * 0.075f;
        DrawCube({0, y, 0.188f}, 0.075f, 0.018f, 0.012f, {225, 213, 171, 255});
    }

    // Neck and head, with a youthful rounded silhouette.
    DrawCylinder({0, 1.19f, 0}, 0.085f, 0.085f, 0.16f, 12, skin);
    DrawEllipsoid({0, 1.43f, 0.015f}, {0.205f, 0.245f, 0.19f}, skin);
    // Hair visible at the sides and nape.
    DrawEllipsoid({-0.174f, 1.43f, -0.005f}, {0.065f, 0.19f, 0.16f}, hair);
    DrawEllipsoid({ 0.174f, 1.43f, -0.005f}, {0.065f, 0.19f, 0.16f}, hair);
    DrawEllipsoid({0, 1.59f, -0.055f}, {0.19f, 0.105f, 0.16f}, hair);
    // Face details are placed on the +Z/front side.
    DrawEllipsoid({-0.075f, 1.465f, 0.181f}, {0.025f, 0.032f, 0.012f}, {65, 48, 37, 255});
    DrawEllipsoid({ 0.075f, 1.465f, 0.181f}, {0.025f, 0.032f, 0.012f}, {65, 48, 37, 255});
    DrawEllipsoid({-0.075f, 1.475f, 0.193f}, {0.009f, 0.014f, 0.006f}, {245, 238, 218, 255});
    DrawEllipsoid({ 0.075f, 1.475f, 0.193f}, {0.009f, 0.014f, 0.006f}, {245, 238, 218, 255});
    DrawEllipsoid({0, 1.405f, 0.198f}, {0.035f, 0.045f, 0.025f}, skin);
    DrawCapsule({-0.045f, 1.345f, 0.18f}, {0.045f, 1.345f, 0.18f}, 0.009f, 6, 4, {133, 65, 57, 255});
    // Green Robin Hood cap, soft brim, and a jaunty feather.
    DrawEllipsoid({0, 1.635f, -0.005f}, {0.205f, 0.085f, 0.19f}, hatGreen);
    DrawEllipsoid({0, 1.615f, 0.075f}, {0.22f, 0.035f, 0.16f}, tunicLight);
    DrawCapsule({0.10f, 1.67f, -0.005f}, {0.22f, 1.91f, 0.015f}, 0.035f, 7, 5, {239, 224, 181, 255});
    DrawCapsule({0.22f, 1.91f, 0.015f}, {0.27f, 1.98f, 0.015f}, 0.018f, 6, 4, {239, 224, 181, 255});

    // Left arm: green short sleeve, forearm and hand.
    Vector3 leftShoulder = {0.245f, 1.055f, 0.0f};
    Vector3 leftElbow = {0.36f, 0.86f, 0.025f};
    Vector3 leftHand = {0.34f, 0.68f, 0.09f};
    DrawCapsule(leftShoulder, leftElbow, 0.105f, 8, 6, tunic);
    DrawCapsule(leftElbow, leftHand, 0.067f, 8, 6, skin);
    DrawSphere(leftHand, 0.075f, skin);
    // Sleeve cuff.
    DrawCapsule({0.325f, 0.91f, 0.02f}, {0.39f, 0.84f, 0.03f}, 0.085f, 8, 5, tunicLight);

    // Right arm animates with the existing knife/punch timing.
    Vector3 shoulder = {-0.245f, 1.055f, 0.0f};
    Vector3 elbow = {-0.36f, 0.87f, 0.035f};
    Vector3 hand = {-0.34f, 0.68f, 0.09f};
    float swing = 0.0f;
    if (tool >= 0.0f) {
        if (p.equipped == TOOL_KNIFE) {
            swing = (tool * 2.0f - 1.0f) * 60.0f * DEG2RAD;
            elbow = {-0.39f + sinf(swing) * 0.10f, 0.91f, 0.06f};
            hand = {-0.34f + sinf(swing) * 0.35f, 0.85f, 0.15f + cosf(swing) * 0.3f};
        } else {
            elbow = {-0.37f, 0.94f, 0.13f};
            hand = {-0.32f, 0.9f, 0.15f + sinf(tool * PI) * 0.7f};
        }
    }
    DrawCapsule(shoulder, elbow, 0.105f, 8, 6, tunic);
    DrawCapsule(elbow, hand, 0.067f, 8, 6, skin);
    DrawSphere(hand, 0.075f, skin);
    DrawCapsule({-0.39f, 0.92f, 0.03f}, {-0.33f, 0.85f, 0.04f}, 0.085f, 8, 5, tunicLight);

    // Simple leather bracer on the knife arm.
    DrawCapsule({-0.355f, 0.79f, 0.075f}, {-0.34f, 0.70f, 0.09f}, 0.074f, 8, 5, leatherLit);

    if (p.equipped == TOOL_KNIFE) {
        rlPushMatrix();
        rlTranslatef(hand.x, hand.y, hand.z);
        rlRotatef(-swing * RAD2DEG, 0, 1, 0);
        DrawCube({0, 0, -0.02f}, 0.045f, 0.055f, 0.12f, leather);
        DrawCube({0, 0, 0.055f}, 0.09f, 0.025f, 0.035f, {190, 151, 72, 255});
        DrawCube({0, 0, 0.18f}, 0.03f, 0.045f, 0.24f, {205, 214, 220, 255});
        rlPopMatrix();
    }

    rlPopMatrix();
}

void DrawToolWheel(int selected, Vector2 cursor, int equipped) {
    const int sw = GetScreenWidth(), sh = GetScreenHeight();
    const Vector2 c = {sw * 0.5f, sh * 0.5f};
    const float inner = 70.0f, outer = 170.0f;
    const float step = 360.0f / kToolCount;

    DrawRectangle(0, 0, sw, sh, Fade(BLACK, 0.4f));

    for (int i = 0; i < kToolCount; i++) {
        float start = -90.0f - step * 0.5f + i * step;
        Color col = (i == selected) ? Fade(GOLD, 0.85f) : Fade(DARKGRAY, 0.85f);
        DrawRing(c, inner, outer, start, start + step, 48, col);
        DrawRingLines(c, inner, outer, start, start + step, 48, Fade(BLACK, 0.8f));

        float mid = (-90.0f + i * step) * DEG2RAD;
        Vector2 lp = {c.x + cosf(mid) * (inner + outer) * 0.5f, c.y + sinf(mid) * (inner + outer) * 0.5f};
        const char* name = kTools[i].name;
        int fs = 22;
        int tw = MeasureText(name, fs);
        DrawText(name, (int)(lp.x - tw * 0.5f), (int)(lp.y - fs * 0.5f), fs, (i == selected) ? BLACK : RAYWHITE);
        if (i == equipped) DrawText("equipped", (int)(lp.x - 28), (int)(lp.y + 14), 14, (i == selected) ? DARKBROWN : LIGHTGRAY);
    }
    DrawCircleV({c.x + cursor.x, c.y + cursor.y}, 6.0f, RAYWHITE);
}

// ------------------------------------------------------------- gameplay ----
void ResolveCollisions(Player& p, const World& w) {
    for (const Circle& c : w.colliders) {
        float dx = p.pos.x - c.x, dz = p.pos.z - c.z;
        float minDist = c.r + p.radius;
        float d2 = dx * dx + dz * dz;
        if (d2 < minDist * minDist && d2 > 1e-6f) {
            float d = sqrtf(d2);
            p.pos.x = c.x + dx / d * minDist;
            p.pos.z = c.z + dz / d * minDist;
        }
    }
    p.pos.x = Clamp(p.pos.x, -w.bounds, w.bounds);
    p.pos.z = Clamp(p.pos.z, -w.bounds, w.bounds);
}

void ResolveAttackHit(Player& p, World& w) {
    const Tool& t = kTools[p.equipped];
    Vector3 fwd = {sinf(p.heading), 0, cosf(p.heading)};
    for (Dummy& d : w.dummies) {
        Vector3 to = {d.pos.x - p.pos.x, 0, d.pos.z - p.pos.z};
        float dist = Vector3Length(to);
        if (dist < 0.001f || dist > t.reach + 0.5f) continue;
        if (Vector3DotProduct(Vector3Scale(to, 1.0f / dist), fwd) < 0.3f) continue;
        d.hp -= t.damage;
        d.flash = 0.2f;
        if (d.hp <= 0.0f) d.hp = 10.0f;  // training dummy: just resets
    }
}

World world;
Player player;
Camera_ cam;
bool wheelOpen = false;
Vector2 wheelCursor = {0, 0};
int wheelSel = 0;

void Frame() {
    // Browsers only allow pointer lock after a click, so capture the mouse on click.
    bool justCaptured = false;
    if (!IsCursorHidden() && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
        DisableCursor();
        justCaptured = true;
    }

    float dt = GetFrameTime();

    // ---- tool wheel (hold T) ----
    if (IsKeyPressed(KEY_T)) {
        wheelOpen = true;
        wheelCursor = {0, 0};
        wheelSel = player.equipped;
    }
    if (wheelOpen && IsKeyReleased(KEY_T)) {
        wheelOpen = false;
        if (wheelSel != player.equipped) {
            player.equipped = wheelSel;
            player.attackTimer = 0.0f;
        }
    }
    if (wheelOpen) {
        wheelCursor = Vector2ClampValue(Vector2Add(wheelCursor, GetMouseDelta()), 0.0f, 150.0f);
        if (Vector2Length(wheelCursor) > 40.0f) {
            float step = 360.0f / kToolCount;
            float ang = atan2f(wheelCursor.y, wheelCursor.x) * RAD2DEG;
            float rel = fmodf(ang + 90.0f + step * 0.5f + 720.0f, 360.0f);
            wheelSel = (int)(rel / step) % kToolCount;
        }
    } else {
        Vector2 md = GetMouseDelta();
        cam.yaw -= md.x * 0.0025f;
        cam.pitch = Clamp(cam.pitch + md.y * 0.0025f, -0.2f, 1.2f);
        cam.dist = Clamp(cam.dist - GetMouseWheelMove() * 0.5f, 3.0f, 10.0f);
    }

    float wdt = wheelOpen ? dt * 0.25f : dt;  // world slows while the wheel is open

    // ---- movement ----
    Vector3 fwd = {-sinf(cam.yaw), 0, -cosf(cam.yaw)};
    Vector3 right = {-fwd.z, 0, fwd.x};
    Vector3 move = {0, 0, 0};
    if (!wheelOpen) {
        if (IsKeyDown(KEY_W)) move = Vector3Add(move, fwd);
        if (IsKeyDown(KEY_S)) move = Vector3Subtract(move, fwd);
        if (IsKeyDown(KEY_D)) move = Vector3Add(move, right);
        if (IsKeyDown(KEY_A)) move = Vector3Subtract(move, right);
    }
    if (Vector3Length(move) > 0.01f) {
        move = Vector3Normalize(move);
        float speed = IsKeyDown(KEY_LEFT_SHIFT) ? 6.5f : 3.8f;
        player.pos.x += move.x * speed * wdt;
        player.pos.z += move.z * speed * wdt;
        if (player.attackTimer <= 0.0f) {
            float target = atan2f(move.x, move.z);
            float diff = atan2f(sinf(target - player.heading), cosf(target - player.heading));
            player.heading += diff * Clamp(12.0f * wdt, 0.0f, 1.0f);
        }
    }
    if (!wheelOpen && player.onGround && IsKeyPressed(KEY_SPACE)) {
        player.velY = 6.5f;
        player.onGround = false;
    }
    player.velY -= 20.0f * wdt;
    player.pos.y += player.velY * wdt;
    if (player.pos.y <= 0.0f) {
        player.pos.y = 0.0f;
        player.velY = 0.0f;
        player.onGround = true;
    }
    ResolveCollisions(player, world);

    // ---- attacking ----
    if (!wheelOpen && !justCaptured && player.attackTimer <= 0.0f && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
        player.attackTimer = kTools[player.equipped].duration;
        player.hitResolved = false;
        player.heading = atan2f(fwd.x, fwd.z);  // face where the camera looks
    }
    if (player.attackTimer > 0.0f) {
        player.attackTimer -= dt;
        if (!player.hitResolved && player.attackTimer <= kTools[player.equipped].duration * 0.5f) {
            ResolveAttackHit(player, world);
            player.hitResolved = true;
        }
    }
    for (Dummy& d : world.dummies) d.flash = fmaxf(0.0f, d.flash - dt);

    // ---- camera ----
    Vector3 target = {player.pos.x, player.pos.y + 1.2f, player.pos.z};
    Vector3 offset = {sinf(cam.yaw) * cosf(cam.pitch), sinf(cam.pitch), cosf(cam.yaw) * cosf(cam.pitch)};
    Vector3 camPos = Vector3Add(target, Vector3Scale(offset, cam.dist));
    camPos.y = fmaxf(camPos.y, 0.3f);
    Camera3D camera = {camPos, target, {0, 1, 0}, 60.0f, CAMERA_PERSPECTIVE};

    // ---- render ----
    BeginDrawing();
    ClearBackground({135, 190, 235, 255});

    BeginMode3D(camera);
    DrawPlane({0, 0, 0}, {400, 400}, {70, 130, 60, 255});
    DrawCylinder({0, 0.01f, 10}, 26.0f, 26.0f, 0.02f, 48, {150, 125, 85, 255});  // trodden village ground
    for (const Hut& h : world.huts) DrawHutModel(h);
    DrawWell(world.wellPos);
    for (const Dummy& d : world.dummies) DrawDummyModel(d);
    DrawForest(world.trees, camPos);
    DrawBoyRobin(player);
    EndMode3D();

    // ---- HUD ----
    DrawText(TextFormat("Equipped: %s", kTools[player.equipped].name), 20, 20, 24, RAYWHITE);
    DrawText("WASD move | Shift sprint | Space jump | LMB attack | Hold T tool wheel", 20, GetScreenHeight() - 30, 18, RAYWHITE);
    if (wheelOpen) DrawToolWheel(wheelSel, wheelCursor, player.equipped);
    if (!IsCursorHidden()) DrawText("Click to capture mouse", GetScreenWidth() / 2 - 120, GetScreenHeight() / 2, 24, RAYWHITE);
    DrawFPS(GetScreenWidth() - 90, 10);
    EndDrawing();
}

}  // namespace

int main() {
    SetConfigFlags(FLAG_MSAA_4X_HINT | FLAG_WINDOW_RESIZABLE);
    InitWindow(1280, 720, "Robin Hood");
    SetExitKey(KEY_NULL);  // Esc releases the mouse in the browser instead of quitting
    gTreeAtlas = MakeTreeAtlas();
    SetTargetFPS(60);

    world = BuildWorld();
    player.pos = world.spawn;
    player.heading = PI;  // facing the forest (-Z)
    cam.yaw = 0.0f;
    wheelSel = player.equipped;

#if defined(PLATFORM_WEB)
    emscripten_set_main_loop(Frame, 0, 1);
#else
    DisableCursor();
    while (!WindowShouldClose()) Frame();
#endif

    UnloadTexture(gTreeAtlas);
    CloseWindow();
    return 0;
}
