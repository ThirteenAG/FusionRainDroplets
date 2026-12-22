#pragma once
// ---------------------------------------------------------------------------
// The shaders of the backend that draws with the drawing of the emulator.
//
// The same maths as every other backend of the effect - the vertex colour is
// modulated with the atlas of the drop shapes and then with the copy of the
// frame behind the drop - but in the shaders the drawing of the emulator asks
// for, see Common/GPU/thin3d.h:
//
//     OpenGL         GLSL, the words and the version come from the description
//                    the drawing carries, see ShaderLanguageDesc. An old
//                    context gets the attribute/varying of version 120, a core
//                    profile the in/out of version 150 and newer.
//     Direct3D 11    HLSL, shader model 5, compiled by the drawing.
//     Vulkan         GLSL 450, compiled by the emulator.
// Static HLSL/GLSL sources are embedded by tools/BuildShaders.ps1.
//
// The vertices are handed over in the layout of the drawing, which knows one
// name for the second texture coordinate set only on Direct3D: the atlas and
// the copy of the frame therefore travel in the two halves of a single float4,
// which every backend of it binds to the same name.
//
//     location 0   vec3   Position    the position, in pixels of the frame
//     location 1   vec4   Color0      the colour of the drop (RGBA in memory)
//     location 3   vec4   TexCoord0   xy atlas, zw copy of the frame
//
// The colour of Xrd::Vertex is a D3DCOLOR in memory, which is BGRA, and the
// drawing takes it as RGBA: the backend swaps the two while it fills the vertex
// buffer, which is the only place the two conventions meet, see
// xrdrender.thin3d.h.
//
// The constants the pipelines all declare, and the names the drawing of the
// emulator looks up for them on a backend that has no constant buffer:
//
//     projection          mat4   the transform of the vertices
//     uvOffset            vec4   where the copy of the frame starts
//     uvScale             vec4   how much of it the drops use
//     sceneMode           vec4   x the frost of a flake of snow, y turns sampling off
// ---------------------------------------------------------------------------

#include <cstdio>
#include <cstring>
#include <string>

// The drawing of the emulator itself: the shaders are written for the language
// it asks for, and the words they are written with (attribute, varying, the
// output of the fragment shader) are what its own description of that language
// says. The header of that drawing is the copy of it in this repository, see
// external/ppsspp/README.md.
#include "Common/GPU/thin3d.h"

namespace Xrd
{
    namespace Shaders
    {
        namespace Thin3D
        {
            // The version directive of the GLSL of the context that is running.
            // The drawing reports the version of the context itself, and a
            // shader of an older version is refused by a core profile, so the
            // one of the context is what is written.
            inline std::string GlslVersion(const ShaderLanguageDesc& language)
            {
                char buffer[64] = {};

                if (language.gles)
                    snprintf(buffer, sizeof(buffer), "#version %d es\n", language.glslES30 ? 300 : 100);
                else
                    snprintf(buffer, sizeof(buffer), "#version %d\n", language.glslVersionNumber > 0 ? language.glslVersionNumber : 120);

                return buffer;
            }

            // The vertex shader: the position, the colour and the two texture
            // coordinates the fragment shader needs, with the copy of the frame
            // scaled and offset into the place of the frame the drops refract.
            inline std::string BuildVertexSource(const ShaderLanguageDesc& language)
            {
                std::string source = GlslVersion(language);
                source += language.attribute;
                source += " vec3 Position;\n";
                source += language.attribute;
                source += " vec4 Color0;\n";
                source += language.attribute;
                source += " vec4 TexCoord0;\n";
                source += "\nuniform mat4 projection;\nuniform vec4 uvOffset;\nuniform vec4 uvScale;\n";
                source += "\n";
                source += language.varying_vs;
                source += " vec4 vColor;\n";
                source += language.varying_vs;
                source += " vec2 vAtlas;\n";
                source += language.varying_vs;
                source += " vec2 vScene;\n";
                source += R"(
void main()
{
    gl_Position = projection * vec4(Position, 1.0);
    vColor = Color0;
    vAtlas = TexCoord0.xy;
    vScene = TexCoord0.zw * uvScale.xy + uvOffset.xy;
}
)";
                return source;
            }

            // The fragment shader: the shape of the drop and the frame behind it, or
            // the frame through the clear ice of a flake of snow.
            inline std::string BuildFragmentSource(const ShaderLanguageDesc& language)
            {
                std::string source = GlslVersion(language);

                // the flakes of snow are turned by how the atlas lies on the screen
                if (language.gles && !language.glslES30)
                    source += "#extension GL_OES_standard_derivatives : enable\n";

                if (language.gles)
                    source += "precision mediump float;\n";

                source += "\n";
                source += language.varying_fs;
                source += " vec4 vColor;\n";
                source += language.varying_fs;
                source += " vec2 vAtlas;\n";
                source += language.varying_fs;
                source += " vec2 vScene;\n";
                source += "\nuniform sampler2D sceneTexture;\nuniform sampler2D maskTexture;\nuniform vec4 sceneMode;\n";

                // A context that only knows gl_FragColor has no output to
                // declare, one of version 3 and newer has no gl_FragColor.
                const bool declaresOutput = language.fragColor0 && strcmp(language.fragColor0, "gl_FragColor") != 0;

                if (declaresOutput)
                {
                    source += "\nout vec4 ";
                    source += language.fragColor0;
                    source += ";\n";
                }

                source += R"(
// The frame turned into light, the way an exposure would see it, and back.
vec3 ToLight(vec3 c) { c = min(c, vec3(0.96)); return c / (1.0 - c); }

// The frame past its own edges, which is the frame turned round there. A drop near an
// edge shows more of the picture than there is on that side of it, and the last row or
// column of the frame drawn out over it would be stripes.
vec2 Mirrored(vec2 at)
{
    return 1.0 - abs(1.0 - abs(at));
}

// What a drop shows, see source/shaders/d3d10/drops.hlsl: the frame round a point, mixed
// in light over a patch, so that the lamps and the sky in it outweigh its shade.
vec3 LensLight(vec2 at, vec2 reach)
{
    vec3 light = 2.0 * ToLight()";
                source += language.texture;
                source += R"((sceneTexture, Mirrored(at)).rgb);
    for (int i = 0; i < 8; ++i)
    {
        float turn = (float(i) + 0.5) * 0.785398;
        vec2 way = vec2(cos(turn), sin(turn)) * reach;
        light += ToLight()";
                source += language.texture;
                source += R"((sceneTexture, Mirrored(at + way)).rgb);
        light += ToLight()";
                source += language.texture;
                source += R"((sceneTexture, Mirrored(at + way.yx * 0.5)).rgb);
    }
    light /= 18.0;
    return light / (1.0 + light);
}

// The light of a speck of ice of a flake of snow, see source/shaders/d3d10/drops.hlsl:
// it shows the frame from close to it, bent by its normal, and its edge glints with the
// light of what is further off on the side it faces. n is its normal in the copy of the
// frame, up how much it faces up, height how thick it is (none at its edge), frost how
// much light the thickest ice scatters.
vec3 FlakeLight(vec2 at, vec2 n, float up, float height, float frost, vec2 reach)
{
    float nz = sqrt(max(1.0 - dot(n, n), 0.0));
    vec2 bend = -(sqrt(1.0 - 0.64 * (1.0 - nz * nz)) - 0.8 * nz) * n * 0.48;

    vec3 behind = ToLight()";
                source += language.texture;
                source += R"((sceneTexture, at).rgb);
    vec3 through = max(ToLight()";
                source += language.texture;
                source += R"((sceneTexture, at + bend).rgb), behind * 0.6);

    // the light around the flake
    vec3 around = vec3(0.0);
    for (int i = 0; i < 8; ++i)
    {
        float turn = (float(i) + 0.5) * 0.785398;
        around += ToLight()";
                source += language.texture;
                source += R"((sceneTexture, at + vec2(cos(turn), sin(turn)) * (0.02 + 0.025 * mod(float(i), 2.0))).rgb);
    }
    around *= 0.125;

    // what its edge finds, of a part of the frame and not of a point of it
    vec2 side = vec2(-n.y, n.x) * reach * 0.15;
    vec3 facing = vec3(0.0);
    for (int j = 1; j <= 3; ++j)
    {
        vec2 far = at + n * reach * float(j);
        facing = max(facing, 0.5 * (ToLight()";
                source += language.texture;
                source += R"((sceneTexture, far + side * float(j)).rgb) + ToLight()";
                source += language.texture;
                source += R"((sceneTexture, far - side * float(j)).rgb)));
    }

    float edge = clamp(1.0 - height, 0.0, 1.0);
    edge = mix(0.25, 1.0, edge * edge);
    up = clamp(up * 1.5, 0.0, 1.0);

    vec3 light = mix(through, max(facing * 2.0 - behind, through), edge * 0.85);
    light += around * (edge * 1.6 * up * up + frost * height * height);
    return light / (1.0 + light);
}

)";

                source += "void main()\n{\n";
                source += "    vec4 mask = ";
                source += language.texture;
                source += "(maskTexture, vAtlas);\n";
                source += "    vec2 lens = max(0.05 * sceneMode.z * vec2(sceneMode.w, 1.0), 0.5 * fwidth(vScene));\n";
                source += R"(
    vec4 color = vColor * mask;

    // sceneMode.x is the frost of a flake of snow, .y turns the sampling off,
    // .z is how blurred a drop is and .w the height of the frame over its width
    vec3 backdrop = vec3(1.0);
    if (sceneMode.y > 0.5)
        backdrop = LensLight(vScene, lens);

    // A flake of snow: clear ice where the atlas has any, and the frame between its
    // specks. The normals of the atlas (rg) are turned the way the flake lies.
    if (sceneMode.x > 0.0)
    {
        vec2 right = dFdx(vAtlas);
        vec2 down = dFdy(vAtlas);
        vec2 scale = vec2(dFdx(vScene.x), dFdy(vScene.y));
        if (mask.a < 0.004)
            discard;

        // along the screen, the way the frame goes
        vec2 normal = mask.rg * 2.0 - 1.0;
        normal = vec2(dot(normal, right / max(length(right), 1e-8)), dot(normal, down / max(length(down), 1e-8)));
        float up = -normal.y * sign(scale.y);
        normal *= sign(scale);
        vec2 reach = 0.12 * vec2(abs(scale.x / max(abs(scale.y), 1e-8)), 1.0);
        color.rgb = vColor.rgb * FlakeLight(vScene, normal, up, mask.b, sceneMode.x, reach);
    }
    else
        color.rgb *= backdrop;
)";
                source += "    ";
                source += language.fragColor0;
                source += " = color;\n}\n";
                return source;
            }

        }
    }
}
