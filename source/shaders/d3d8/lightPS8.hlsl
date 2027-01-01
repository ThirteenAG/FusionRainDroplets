#ifndef XRD_LIGHT_RAMP
#define XRD_LIGHT_RAMP 1
#endif

sampler lightSampler : register(s0);
sampler frameSampler : register(s1);
float4 mean : register(c0);
float3 luma : register(c1);
float4 chroma : register(c2);
float4 peak : register(c3);

float4 main(float4 lightUV : TEXCOORD0, float4 frameUV : TEXCOORD1) : COLOR
{
    float4 candidate = tex2D(lightSampler, lightUV.xy);
    float3 frame = tex2D(frameSampler, frameUV.xy).rgb;

    // Below 15% saturation, squared deviation stays below 2% of mean squared.
    float brightness = dot(frame, mean.xyz);
    float3 tint = (frame - brightness) * 4;
    float threshold = brightness * chroma.z;
    float contrast = saturate((dot(tint, tint) * 2 - threshold * threshold) * 4);
    // Reject channel differences up to three 8-bit levels.
#if XRD_LIGHT_RAMP
    float strength = saturate((contrast * candidate.a + peak.w) * 4);
#else
    float strength = saturate((contrast + peak.w) * 4);
#endif
    float grey = dot(candidate.rgb, luma);
    float3 light = lerp(grey, candidate.rgb, strength);
#if XRD_LIGHT_RAMP
    float ramp = dot(light, peak.xyz);
    return float4(light * saturate(ramp + ramp + ramp + ramp + chroma.w), 1);
#else
    return float4(light, 1);
#endif
}
