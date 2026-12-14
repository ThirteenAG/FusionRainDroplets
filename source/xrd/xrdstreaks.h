#pragma once
// ---------------------------------------------------------------------------
// Streaks of rain that fall in the world around the camera, for a game whose own
// weather doesn't draw any. The drops on the lens are not part of it.
//
// The quads of all the streaks land in one list of Xrd::Vertex, transformed here by
// the view matrix of the game and a perspective of their own, and go to the
// backend in a single call.
//
// What a game uses:
//   RainStreaks::targetRain  - 0..1, how much rain should be falling
//   RainStreaks::rain        - 0..1, how much is falling right now (smoothed)
//   RainStreaks::Draw()      - moves the streaks on and draws them
// ---------------------------------------------------------------------------

#include "xrdrender.h"

class RainStreaks
{
    struct CVector
    {
        float x, y, z;
    };

    struct Streak
    {
        CVector pos;
        float xChange;
        float yChange;
        float fallSpeed;   // units/sec
        float length;      // base half-length in world units
        uint32_t color;    // ARGB
        float gustPhaseX;  // per-drop smooth gust phase
        float gustPhaseY;
        float gustFreqX;   // per-drop smooth gust frequency
        float gustFreqY;
        float shimmerPhase;
        float shimmerFreq;
    };

    struct CBox
    {
        CVector min;
        CVector max;
    };

    struct StreakVertex
    {
        RwV3d position;
        uint32_t color;
        float u, v;
    };

public:
    static inline float targetRain = 0.0f;
    static inline float rain = 0.0f;

    static inline float zn = 1.0f;
    static inline float zf = 500.0f;

    // Rain tuning parameters
    static inline float RainMinSpeed = 22.0f;     // units/sec
    static inline float RainMaxSpeed = 48.0f;     // units/sec
    static inline float RainMinLength = 0.35f;    // world-space half-length of streak
    static inline float RainMaxLength = 1.00f;    // world-space half-length of streak
    static inline float RainWidth = 0.025f;       // world-space half-width of streak
    static inline float RainWindX = 5.0f;             // world-space wind (x) units/sec
    static inline float RainWindY = 2.0f;             // world-space wind (y) units/sec
    static inline float RainGustStrengthX = 4.5f;     // smooth per-drop gust amplitude (x)
    static inline float RainGustStrengthY = 3.0f;     // smooth per-drop gust amplitude (y)
    static inline float RainMacroGustStrengthX = 1.6f; // coherent field gust amplitude (x)
    static inline float RainMacroGustStrengthY = 1.1f; // coherent field gust amplitude (y)
    static inline float RainLodNear = 8.0f;           // camera-distance LOD near
    static inline float RainLodFar = 70.0f;           // camera-distance LOD far
    static inline float RainNearDropDistance = 13.0f; // where larger near drops can appear
    static inline float RainNearDropChance = 0.08f;   // chance for occasional fat near streaks
    static inline float RainNearDropWidthMul = 1.9f;
    static inline float RainNearDropLengthMul = 1.35f;
    static inline float RainNearDropAlphaMul = 1.30f;
    static inline uint8_t RainMinAlpha = 0x66;        // ARGB alpha range
    static inline uint8_t RainMaxAlpha = 0x99;

private:
    static constexpr int StreakCount = 3000;
    static inline std::vector<Streak> ms_streaks;
    static inline CBox ms_box;
    static inline Xrd::Texture* ms_texture = nullptr;   // tapered streak
    static inline std::vector<Xrd::Vertex> ms_vertices;
    static inline float ms_time = 0.0f;

    static inline float Clamp(float v, float low, float high)
    {
        return ((v) < (low) ? (low) : (v) > (high) ? (high) : (v));
    }

    static inline float GetRandomFloat(float range)
    {
        static std::random_device rd;
        static std::mt19937 gen(rd());
        std::uniform_real_distribution<> dis(0.0f, range);
        return static_cast<float>(dis(gen));
    }

    static inline void Randomize(Streak& streak)
    {
        const float spdNorm = GetRandomFloat(1.0f); // [0..1]
        streak.fallSpeed = RainMinSpeed + (RainMaxSpeed - RainMinSpeed) * spdNorm;
        streak.length = RainMinLength + (RainMaxLength - RainMinLength) * spdNorm;
        const uint8_t alpha = (uint8_t)(RainMinAlpha + (RainMaxAlpha - RainMinAlpha) * spdNorm);
        streak.color = (uint32_t(alpha) << 24) | 0x00FFFFFF;

        // Smooth per-drop gust profile.
        streak.gustPhaseX = GetRandomFloat(6.28318f);
        streak.gustPhaseY = GetRandomFloat(6.28318f);
        streak.gustFreqX = 0.5f + GetRandomFloat(1.0f) * 1.1f;
        streak.gustFreqY = 0.4f + GetRandomFloat(1.0f) * 0.9f;
        streak.shimmerPhase = GetRandomFloat(6.28318f);
        streak.shimmerFreq = 1.2f + GetRandomFloat(1.0f) * 2.2f;
        streak.xChange = 0.0f;
        streak.yChange = 0.0f;
    }

    // The shape of one streak, 64x64, straight RGBA which is what the backends upload:
    // a narrow vertical gaussian with tapered ends
    static inline void BuildMask(uint8_t* pixels)
    {
        static constexpr auto MaskSize = 64;
        static constexpr auto sigma = 0.25f;

        for (int y = 0; y < MaskSize; y++)
        {
            float yf = ((y + 0.5f) / MaskSize - 0.5f) * 2.0f; // [-1,1]
            for (int x = 0; x < MaskSize; x++)
            {
                float xf = ((x + 0.5f) / MaskSize - 0.5f) * 2.0f; // [-1,1]
                uint8_t* px = &pixels[(y * MaskSize + x) * 4];

                float core = expf(-(xf * xf) / (2.0f * sigma * sigma));
                float tipTaper = 1.0f - Clamp((fabsf(yf) - 0.6f) / 0.4f, 0.0f, 1.0f);
                float a = Clamp(core * tipTaper, 0.0f, 1.0f);
                float brightness = 0.85f;
                uint8_t alpha = (uint8_t)Clamp(a * 220.0f, 0.0f, 255.0f);
                uint8_t rgb = (uint8_t)Clamp(a * 255.0f * brightness, 0.0f, 255.0f);
                px[0] = rgb;
                px[1] = rgb;
                px[2] = rgb;
                px[3] = alpha;
            }
        }
    }

    static inline Xrd::Texture* CreateMask()
    {
        static constexpr auto MaskSize = 64;
        uint8_t pixels[MaskSize * MaskSize * 4];
        BuildMask(pixels);
        return Xrd::CreateTexture(MaskSize, MaskSize, pixels);
    }

    // row vector maths, as the fixed function pipeline has it
    static inline Xrd::Matrix MakeView(const RwMatrix* view)
    {
        Xrd::Matrix r{};
        r.m[0][0] = view->right.x; r.m[0][1] = view->right.y; r.m[0][2] = view->right.z; r.m[0][3] = 0.0f;
        r.m[1][0] = view->up.x;    r.m[1][1] = view->up.y;    r.m[1][2] = view->up.z;    r.m[1][3] = 0.0f;
        r.m[2][0] = view->at.x;    r.m[2][1] = view->at.y;    r.m[2][2] = view->at.z;    r.m[2][3] = 0.0f;
        r.m[3][0] = view->pos.x;   r.m[3][1] = view->pos.y;   r.m[3][2] = view->pos.z;   r.m[3][3] = 1.0f;
        return r;
    }

    // The whole of the frame is converted into the world of the game here, the position
    // included, since the view matrix of the game is what it is drawn with. Converting
    // only the axes leaves the position in the other world, and the two mixed together
    // slide, rotate and swing around the camera.
    static inline Xrd::Matrix MakeWorld(const RwMatrix* cam, const CVector& pos)
    {
        Xrd::Matrix r{};
        r.m[0][0] = cam->right.x; r.m[0][1] = cam->right.z; r.m[0][2] = cam->right.y; r.m[0][3] = 0.0f;
        r.m[1][0] = cam->up.x;    r.m[1][1] = cam->up.z;    r.m[1][2] = cam->up.y;    r.m[1][3] = 0.0f;
        r.m[2][0] = cam->at.x;    r.m[2][1] = cam->at.z;    r.m[2][2] = cam->at.y;    r.m[2][3] = 0.0f;
        r.m[3][0] = pos.x;        r.m[3][1] = pos.z;        r.m[3][2] = pos.y;        r.m[3][3] = 1.0f;
        return r;
    }

    static inline Xrd::Matrix MakePerspective()
    {
        // D3DXMatrixPerspectiveFovLH(90 degrees, aspect, zn, zf)
        const float aspect = ms_fbHeight > 0 ? (float)ms_fbWidth / (float)ms_fbHeight : 1.0f;
        const float h = 1.0f; // 1 / tan(45 degrees)
        const float w = h / (aspect > 0.0f ? aspect : 1.0f);

        Xrd::Matrix r{};
        r.m[0][0] = w;
        r.m[1][1] = h;
        r.m[2][2] = zf / (zf - zn);
        r.m[2][3] = 1.0f;
        r.m[3][2] = -zn * zf / (zf - zn);
        return r;
    }

    static inline float Transform(const Xrd::Matrix& m, const RwV3d& in, Xrd::Vertex& out)
    {
        // world, view and perspective in one go, including the divide by w
        const float w = in.x * m.m[0][3] + in.y * m.m[1][3] + in.z * m.m[2][3] + m.m[3][3];
        const float iw = w != 0.0f ? 1.0f / w : 0.0f;

        out.x = (in.x * m.m[0][0] + in.y * m.m[1][0] + in.z * m.m[2][0] + m.m[3][0]) * iw;
        out.y = (in.x * m.m[0][1] + in.y * m.m[1][1] + in.z * m.m[2][1] + m.m[3][1]) * iw;
        out.z = (in.x * m.m[0][2] + in.y * m.m[1][2] + in.z * m.m[2][2] + m.m[3][2]) * iw;

        return w;
    }

    // Returns false when the quad reaches behind the near plane.
    static inline bool Push(const Xrd::Matrix& matrix, const StreakVertex* quad, Xrd::Vertex* out)
    {
        for (int i = 0; i < 4; i++)
        {
            if (Transform(matrix, quad[i].position, out[i]) < zn)
                return false;

            out[i].color = quad[i].color;
            out[i].u0 = quad[i].u;
            out[i].v0 = quad[i].v;
            out[i].u1 = 0.0f;
            out[i].v1 = 0.0f;
        }

        return true;
    }

public:
    static inline int32_t ms_fbWidth;
    static inline int32_t ms_fbHeight;

    static inline void Reset()
    {
        Xrd::DestroyTexture(ms_texture);
        ms_texture = nullptr;
        ms_vertices.clear();
        ms_streaks.clear();
        rain = 0.0f;
    }

    // seconds: the frame time of the game
    static inline void Draw(int32_t width, int32_t height, const RwMatrix& cam, const RwMatrix& view, float seconds)
    {
        if (!Xrd::IsActive())
            return;

        ms_fbWidth = width;
        ms_fbHeight = height;

        if (!ms_texture)
            ms_texture = CreateMask();

        if (!ms_texture || (targetRain == 0.0f && rain == 0.0f))
            return;

        if (targetRain == 0.0f)
            rain -= rain / 100.0f;
        else if (rain < targetRain)
            rain += targetRain / 100.0f;
        rain = Clamp(rain, 0.0f, 1.0f);

        ms_time += seconds;

        const auto amount = (int)min(StreakCount, rain * StreakCount);
        if (amount <= 0)
            return;

        // Spawn volume around the camera, z is the height
        ms_box.min = { cam.pos.x - 40.0f, cam.pos.y - 40.0f, cam.pos.z - 15.0f };
        ms_box.max = { cam.pos.x + 40.0f, cam.pos.y + 40.0f, cam.pos.z + 15.0f };

        if (ms_streaks.empty())
        {
            ms_streaks.resize(StreakCount);
            for (auto& streak : ms_streaks)
            {
                // Bias the spawn slightly in front of the camera.
                streak.pos.x = ms_box.min.x + GetRandomFloat(ms_box.max.x - ms_box.min.x) + cam.at.x * 12.0f;
                streak.pos.y = ms_box.min.y + GetRandomFloat(ms_box.max.y - ms_box.min.y) + cam.at.y * 12.0f;
                streak.pos.z = ms_box.min.z + GetRandomFloat(ms_box.max.z - ms_box.min.z);
                Randomize(streak);
            }
        }

        const Xrd::Matrix viewProjection = Xrd::Matrix::Multiply(MakeView(&view), MakePerspective());

        ms_vertices.clear();
        ms_vertices.reserve((size_t)amount * 4);

        const float rainTime = ms_time;
        const float zSpan = (ms_box.max.z - ms_box.min.z);

        for (int i = 0; i < amount; i++)
        {
            Streak& streak = ms_streaks[i];
            float& xPos = streak.pos.x;
            float& yPos = streak.pos.y;
            float& zPos = streak.pos.z;
            float& xChangeRate = streak.xChange;
            float& yChangeRate = streak.yChange;

            // Move down fast, drift with coherent macro gust + smooth per-drop gusts
            const float macroPhase = rainTime * 0.35f + (xPos + yPos) * 0.035f;
            const float macroGustX = sinf(macroPhase) * RainMacroGustStrengthX;
            const float macroGustY = cosf(macroPhase * 1.13f) * RainMacroGustStrengthY;

            const float gustX = sinf(rainTime * streak.gustFreqX + streak.gustPhaseX) * RainGustStrengthX;
            const float gustY = sinf(rainTime * streak.gustFreqY + streak.gustPhaseY) * RainGustStrengthY;

            const float windX = RainWindX + macroGustX + gustX;
            const float windY = RainWindY + macroGustY + gustY;
            xChangeRate = windX;
            yChangeRate = windY;

            const float shimmer = 0.90f + 0.18f * sinf(rainTime * streak.shimmerFreq + streak.shimmerPhase);
            float speed = streak.fallSpeed * shimmer; // units/sec
            zPos -= speed * seconds; // fall along -Z

            xPos += xChangeRate * seconds;
            yPos += yChangeRate * seconds;

            // Wrap/respawn in the local volume
            if (zPos < ms_box.min.z)
            {
                // Respawn at the top with new attributes.
                zPos = ms_box.max.z;
                xPos = ms_box.min.x + GetRandomFloat(ms_box.max.x - ms_box.min.x) + cam.at.x * 10.0f;
                yPos = ms_box.min.y + GetRandomFloat(ms_box.max.y - ms_box.min.y) + cam.at.y * 10.0f;
                Randomize(streak);
            }
            while (zPos > ms_box.max.z)
            {
                zPos -= zSpan;
            }

            const float xSpan = (ms_box.max.x - ms_box.min.x);
            const float ySpan = (ms_box.max.y - ms_box.min.y);
            while (xPos < ms_box.min.x)
            {
                xPos += xSpan;
            }
            while (xPos > ms_box.max.x)
            {
                xPos -= xSpan;
            }
            while (yPos < ms_box.min.y)
            {
                yPos += ySpan;
            }
            while (yPos > ms_box.max.y)
            {
                yPos -= ySpan;
            }

            const CVector particle{ xPos, yPos, zPos };
            const Xrd::Matrix world = MakeWorld(&cam, particle);
            const Xrd::Matrix matrix = Xrd::Matrix::Multiply(world, viewProjection);

            const size_t base = ms_vertices.size();
            ms_vertices.resize(base + 4);
            Xrd::Vertex* out = &ms_vertices[base];

            // 3D velocity-aligned billboard
            // The streak is oriented along its actual world-space velocity vector so
            // it foreshortens naturally when viewed from any angle (dots when looking
            // straight down, long streaks when looking horizontally).

            // Distance-based LOD + speed-based stretching.
            float cdx = xPos - cam.pos.x;
            float cdy = yPos - cam.pos.y;
            float cdz = zPos - cam.pos.z;
            float dist = sqrtf(cdx * cdx + cdy * cdy + cdz * cdz);
            float lodT = Clamp((dist - RainLodNear) / (RainLodFar - RainLodNear), 0.0f, 1.0f);

            const float speedNorm = Clamp((streak.fallSpeed - RainMinSpeed) / (RainMaxSpeed - RainMinSpeed), 0.0f, 1.0f);
            float halfWidth = RainWidth * (1.20f - 0.55f * lodT); // thinner at distance
            float halfLen = streak.length * (0.90f + speedNorm * 0.85f) * (0.95f + lodT * 0.35f);

            // Occasional larger near-camera drops.
            const float nearDropRnd = GetRandomFloat(1.0f);
            const bool isNearFatDrop = (dist < RainNearDropDistance) && (nearDropRnd < RainNearDropChance);
            if (isNearFatDrop)
            {
                halfWidth *= RainNearDropWidthMul;
                halfLen *= RainNearDropLengthMul;
            }

            // --- fall velocity direction in world space (Z-up world) ---
            float vx = streak.xChange;
            float vy = streak.yChange;
            float vz = -streak.fallSpeed;
            float vlen = sqrtf(vx * vx + vy * vy + vz * vz);
            if (vlen < 0.001f) vlen = 0.001f;
            float fdx = vx / vlen, fdy = vy / vlen, fdz = vz / vlen; // fall dir (world)

            // --- camera-to-drop direction in world space ---
            float clen = dist;
            if (clen < 0.001f) clen = 0.001f;
            cdx /= clen; cdy /= clen; cdz /= clen;

            // How much of the fall points at the camera, signed - the shaping below
            // wants the amount of it.
            float facing = fabsf(fdx * cdx + fdy * cdy + fdz * cdz);

            // --- width axis = cross(fallDir, viewDir), gives a vector perpendicular
            //     to the streak that always faces the camera ---
            float wx = fdy * cdz - fdz * cdy;
            float wy = fdz * cdx - fdx * cdz;
            float wz = fdx * cdy - fdy * cdx;
            float wlen = sqrtf(wx * wx + wy * wy + wz * wz);
            if (wlen < 0.001f)
            {
                // fallDir nearly parallel to viewDir (drop falling straight at us):
                // use camera right as width axis instead
                wx = cam.right.x; wy = cam.right.y; wz = cam.right.z;
                wlen = 1.0f;
            }
            wx /= wlen; wy /= wlen; wz /= wlen;

            // --- project both axes into camera local space so the world matrix,
            //     which is built from the camera matrix, positions them correctly ---

            // fall axis in camera local
            const float fl_r = fdx * cam.right.x + fdy * cam.right.y + fdz * cam.right.z;
            const float fl_u = fdx * cam.up.x + fdy * cam.up.y + fdz * cam.up.z;
            const float fl_a = fdx * cam.at.x + fdy * cam.at.y + fdz * cam.at.z;

            // width axis in camera local
            const float wl_r = wx * cam.right.x + wy * cam.right.y + wz * cam.right.z;
            const float wl_u = wx * cam.up.x + wy * cam.up.y + wz * cam.up.z;
            const float wl_a = wx * cam.at.x + wy * cam.at.y + wz * cam.at.z;

            // Subtle brightness/alpha shaping by distance and view angle: facing is how
            // much of the fall points at the camera, taken before it was projected out.
            float nearFade = 1.0f - lodT * 0.55f;
            const float glimmer = 0.88f + 0.22f * sinf(rainTime * streak.shimmerFreq + streak.shimmerPhase);
            float sparkle = (0.84f + (1.0f - facing) * 0.20f) * glimmer;

            uint8_t baseA = uint8_t((streak.color >> 24) & 0xFF);
            float alphaScale = nearFade * glimmer;
            if (isNearFatDrop)
                alphaScale *= RainNearDropAlphaMul;
            uint8_t outA = (uint8_t)Clamp(baseA * alphaScale, 25.0f, 255.0f);
            uint8_t outRGB = (uint8_t)Clamp(230.0f * sparkle, 0.0f, 255.0f);
            const uint32_t col = (uint32_t(outA) << 24) | (uint32_t(outRGB) << 16) | (uint32_t(outRGB) << 8) | uint32_t(outRGB);

            // top-right, top-left, bot-left, bot-right
            StreakVertex v[4];
            v[0] = { RwV3d(wl_r * halfWidth + fl_r * halfLen,  wl_u * halfWidth + fl_u * halfLen,  wl_a * halfWidth + fl_a * halfLen), col, 1.0f, 0.0f };
            v[1] = { RwV3d(-wl_r * halfWidth + fl_r * halfLen, -wl_u * halfWidth + fl_u * halfLen, -wl_a * halfWidth + fl_a * halfLen), col, 0.0f, 0.0f };
            v[2] = { RwV3d(-wl_r * halfWidth - fl_r * halfLen, -wl_u * halfWidth - fl_u * halfLen, -wl_a * halfWidth - fl_a * halfLen), col, 0.0f, 1.0f };
            v[3] = { RwV3d(wl_r * halfWidth - fl_r * halfLen,  wl_u * halfWidth - fl_u * halfLen,  wl_a * halfWidth - fl_a * halfLen), col, 1.0f, 1.0f };

            Push(matrix, v, out);
        }

        if (ms_vertices.empty())
            return;

        // Straight alpha blending, no look at the frame behind it. The vertices are
        // already in clip space, so the backend gets an identity transform.
        static const Xrd::Matrix identity = Xrd::Matrix::Identity();

        Xrd::SetMaskTexture(ms_texture);
        Xrd::SetSceneSampling(false);
        Xrd::SetSceneComplement(false);
        Xrd::SetProjection(Xrd::PROJECTION_WORLD, &identity);
        Xrd::Render(ms_vertices.data(), (int)ms_vertices.size(), Xrd::PRIMITIVE_TRIANGLES);
    }
};
