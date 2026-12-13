#include <NoGraphicsAPI/shader.slang>
#include "triangle_shared.h"

GPU_ROOT(TriangleFrame, root);

#define SMAA_CUSTOM_SL
#define SMAA_PRESET_HIGH
#define SMAA_RT_METRICS root.metrics
#define SMAATexture2D(tex) Texture2D<float4> tex
#define SMAATexturePass2D(tex) tex

float4 sampleSmaaPoint(Texture2D<float4> tex, float2 uv)
{
    float4 color = tex.SampleLevel(gpu_sampler(uint(SmaaSampler::point_clamp)), uv, 0);
#if defined(SMAA_HDR_EDGES)
    // Only the edge entry point sees this exposed, bounded luma proxy.
    // An on-demand proxy avoids allocating another fullscreen attachment.
    float y = dot(color.rgb, float3(0.2126, 0.7152, 0.0722)) * root.exposure_gain;
    float proxy = sqrt(y / (1.0 + y));
    return float4(proxy.xxx, 1.0);
#else
    return color;
#endif
}

#define SMAASampleLevelZero(tex, uv) tex.SampleLevel(gpu_sampler(uint(SmaaSampler::linear_clamp)), (uv), 0)
#define SMAASampleLevelZeroPoint(tex, uv) sampleSmaaPoint(tex, uv)
#define SMAASampleLevelZeroOffset(tex, uv, offset) tex.SampleLevel(gpu_sampler(uint(SmaaSampler::linear_clamp)), (uv), 0, (offset))
#define SMAASample(tex, uv) SMAASampleLevelZero(tex, uv)
#define SMAASamplePoint(tex, uv) SMAASampleLevelZeroPoint(tex, uv)
#define SMAASampleOffset(tex, uv, offset) SMAASampleLevelZeroOffset(tex, uv, offset)
#define SMAA_FLATTEN [flatten]
#define SMAA_BRANCH [branch]
#include "smaa_reference/SMAA.hlsl"

[ForceInline]
Texture2D<float4> sampledTexture(SmaaTexture slot)
{
    return gpu_texture<Texture2D<float4>>(uint(slot));
}

[shader("fragment")]
float2 edgesMain(float4 position : SV_Position) : SV_Target0
{
    float2 uv = position.xy * root.metrics.xy;
    float4 offsets[3];
    SMAAEdgeDetectionVS(uv, offsets);
    return SMAALumaEdgeDetectionPS(uv, offsets, sampledTexture(SmaaTexture::color_linear));
}

[shader("fragment")]
float4 weightsMain(float4 position : SV_Position) : SV_Target0
{
    float2 uv = position.xy * root.metrics.xy;
    float2 pixel;
    float4 offsets[3];
    SMAABlendingWeightCalculationVS(uv, pixel, offsets);
    return SMAABlendingWeightCalculationPS(uv, pixel, offsets,
        sampledTexture(SmaaTexture::edges), sampledTexture(SmaaTexture::area),
        sampledTexture(SmaaTexture::search), root.subsample_indices);
}

[shader("fragment")]
float4 neighborhoodMain(float4 position : SV_Position) : SV_Target0
{
    float2 uv = position.xy * root.metrics.xy;
    float4 offset;
    SMAANeighborhoodBlendingVS(uv, offset);
    return SMAANeighborhoodBlendingPS(uv, offset,
        sampledTexture(SmaaTexture::color_linear), sampledTexture(SmaaTexture::weights)
#if SMAA_REPROJECTION
        , sampledTexture(SmaaTexture::velocity)
#endif
    );
}

#if SMAA_REPROJECTION
[shader("fragment")]
float4 resolveMain(float4 position : SV_Position) : SV_Target0
{
    float2 uv = position.xy * root.metrics.xy;
    Texture2D<float4> current = gpu_texture<Texture2D<float4>>(root.current_history);
    if (root.history_valid != 0) {
        Texture2D<float4> velocity = sampledTexture(SmaaTexture::velocity);
        float2 previousUv = uv - SMAASamplePoint(velocity, uv).rg;
        if (all(previousUv >= 0.0) && all(previousUv < 1.0)) {
            Texture2D<float4> previous = gpu_texture<Texture2D<float4>>(root.previous_history);
            return float4(SMAAResolvePS(uv, current, previous, velocity).rgb, 1.0);
        }
    }

    return float4(SMAASamplePoint(current, uv).rgb, 1.0);
}
#endif
