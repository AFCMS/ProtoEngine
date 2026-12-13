#include <NoGraphicsAPI/shader.slang>
#include "triangle_shared.h"
#include "gt7.slang"

GPU_ROOT(TriangleFrame, root);

[shader("vertex")]
float4 fullscreenMain(uint vertexIndex : SV_VertexID) : SV_Position
{
    float2 corner = float2((vertexIndex << 1) & 2, vertexIndex & 2);
    return float4(corner * 2.0 - 1.0, 0.0, 1.0);
}

float3 encodeHdr(float3 bt2020)
{
    // Both HDR paths take linear BT.2020 in GT7's 100-nit units.
    if (root.output_encoding == OutputEncoding::scrgb)
        return bt2020ToBt709(bt2020) * (100.0 / 80.0); // Keep signed values.

    // Full-range ST 2084 uses 10,000 nits, not the calibrated display peak.
    return gt7InversePq(clamp(bt2020, 0.0, 100.0));
}

[shader("fragment")]
float4 outputMain(float4 position : SV_Position) : SV_Target0
{
    float2 uv = position.xy * root.metrics.xy;
    if (root.display_patch.pattern == PatchPattern::sdr_codes) {
        // Relative display-linear SDR patches, not nits. Bypass scene and mapping.
        static const float whites[8] = {0, 0.0031308, 0.018, 0.18, 0.5, 0.75, 0.9, 1};
        uint patch = min(uint(uv.x * 8.0), 7u);
        return float4(whites[patch].xxx, 1.0);
    }
    if (root.display_patch.pattern == PatchPattern::hdr_ramp) {
        static const float3 patches[8] = {
            float3(0), float3(0.01), float3(80), float3(100),
            float3(203), float3(600), float3(1000), float3(80, 0, 0)
        };
        uint patch = min(uint(uv.x * 8.0), 7u);
        return float4(encodeHdr(patches[patch] / 100.0), 1.0);
    }
    if (root.display_patch.pattern == PatchPattern::hdr_single) {
        bool inWindow = all(abs(uv - 0.5) <= 0.5 * sqrt(root.display_patch.coverage));
        float nits = inWindow ? root.display_patch.nits : 0.0;
        return float4(encodeHdr(float3(nits / 100.0)), 1.0);
    }

    Texture2D<float4> hdr = gpu_texture<Texture2D<float4>>(root.output_slot);
    float3 scene = hdr.Load(int3(int2(position.xy), 0)).rgb;
    float3 exposed = bt709ToBt2020(scene * root.exposure_gain);
    float3 mapped = gt7Map(exposed, root.gt7);
    if (root.output_encoding != OutputEncoding::sdr)
        return float4(encodeHdr(mapped), 1.0);

    // The sRGB attachment, not the tone mapper, encodes the output once.
    return float4(fitSdrGamut(bt2020ToBt709(mapped)), 1.0);
}
