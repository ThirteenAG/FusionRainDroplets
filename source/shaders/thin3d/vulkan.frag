
#version 450

layout(binding = 0, std140) uniform XrdConstants
{
    mat4 projection;
    vec4 uvOffset;
    vec4 uvScale;
    vec4 sceneMode;
};

layout(binding = 1) uniform sampler2D sceneTexture;
layout(binding = 2) uniform sampler2D maskTexture;

layout(location = 0) in vec4 vColor;
layout(location = 1) in vec2 vAtlas;
layout(location = 2) in vec2 vScene;

layout(location = 0) out vec4 fragColor0;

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
    vec3 light = 2.0 * ToLight(texture(sceneTexture, Mirrored(at)).rgb);
    for (int i = 0; i < 8; ++i)
    {
        float turn = (float(i) + 0.5) * 0.785398;
        vec2 way = vec2(cos(turn), sin(turn)) * reach;
        light += ToLight(texture(sceneTexture, Mirrored(at + way)).rgb);
        light += ToLight(texture(sceneTexture, Mirrored(at + way.yx * 0.5)).rgb);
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

    vec3 behind = ToLight(texture(sceneTexture, at).rgb);
    vec3 through = max(ToLight(texture(sceneTexture, at + bend).rgb), behind * 0.6);

    // the light around the flake
    vec3 around = vec3(0.0);
    for (int i = 0; i < 8; ++i)
    {
        float turn = (float(i) + 0.5) * 0.785398;
        around += ToLight(texture(sceneTexture, at + vec2(cos(turn), sin(turn)) * (0.02 + 0.025 * mod(float(i), 2.0))).rgb);
    }
    around *= 0.125;

    // what its edge finds, of a part of the frame and not of a point of it
    vec2 side = vec2(-n.y, n.x) * reach * 0.15;
    vec3 facing = vec3(0.0);
    for (int j = 1; j <= 3; ++j)
    {
        vec2 far = at + n * reach * float(j);
        facing = max(facing, 0.5 * (ToLight(texture(sceneTexture, far + side * float(j)).rgb) + ToLight(texture(sceneTexture, far - side * float(j)).rgb)));
    }

    float edge = clamp(1.0 - height, 0.0, 1.0);
    edge = mix(0.25, 1.0, edge * edge);
    up = clamp(up * 1.5, 0.0, 1.0);

    vec3 light = mix(through, max(facing * 2.0 - behind, through), edge * 0.85);
    light += around * (edge * 1.6 * up * up + frost * height * height);
    return light / (1.0 + light);
}

void main()
{
    vec4 mask = texture(maskTexture, vAtlas);
    vec2 lens = max(0.05 * sceneMode.z * vec2(sceneMode.w, 1.0), 0.5 * fwidth(vScene));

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
    fragColor0 = color;
}
