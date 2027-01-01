// Keep the lamp response in a separate pass to fit both shader profiles.
sampler frameSampler : register(s0);
sampler aroundSampler : register(s1);
float4 mean : register(c0);
float3 luma : register(c1);
float4 chroma : register(c2);

float4 main(float4 frameUV : TEXCOORD0, float4 aroundUV : TEXCOORD1) : COLOR
{
    float3 frame = tex2D(frameSampler, frameUV.xy).rgb;
    float3 around = tex2D(aroundSampler, aroundUV.xy).rgb;
    float3 excess = saturate(frame + frame * frame - around);
    float3 beyond = excess - dot(excess, luma);
    // Give dim lamps more gain in the colour pass.
    float dark = 1 - saturate(dot(frame, mean.xyz));
    float gain = dark * dark * dark + mean.w;
    return float4(saturate(excess + beyond + beyond * chroma.y), gain);
}
