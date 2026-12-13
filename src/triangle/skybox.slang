#include <NoGraphicsAPI/shader.slang>
#include "triangle_shared.h"

GPU_ROOT(TriangleFrame, root);

struct SkyVertex
{
    float4 position : SV_Position;
    float3 direction : TEXCOORD0;
};

[shader("vertex")]
SkyVertex skyVertex(uint vertex_id : SV_VertexID)
{
    float2 corner = float2((vertex_id << 1) & 2, vertex_id & 2);
    float2 clip = corner * 2.0 - 1.0;
    float2 ray = (clip - root.clip_jitter) / root.camera_projection.xy;
    SkyVertex output;
    output.position = float4(clip, 1.0, 1.0);
    // At infinity only the camera rotation and projection affect the ray.
    output.direction = root.camera_forward.xyz + ray.x * root.camera_right.xyz
                       + ray.y * root.camera_down.xyz;
    return output;
}

float4 skyColor(float3 direction)
{
    TextureCube<float4> sky = gpu_texture<TextureCube<float4>>(root.skybox_slot);
    float3 radiance = sky.Sample(gpu_sampler(root.skybox_slot), direction).rgb;
    // Compress HDR highlights for the demo's SDR sRGB scene target.
    return float4(radiance / (1.0 + max(radiance.r, max(radiance.g, radiance.b))), 1.0);
}

[shader("fragment")]
[earlydepthstencil]
float4 skyFragment(SkyVertex input) : SV_Target0
{
    return skyColor(input.direction);
}

struct SkyTemporalOutput
{
    float4 color : SV_Target0;
    float2 velocity : SV_Target1;
};

[shader("fragment")]
[earlydepthstencil]
SkyTemporalOutput skyTemporal(SkyVertex input)
{
    SkyTemporalOutput output;
    output.color = skyColor(input.direction);
    // Camera orbit resets history; the horizontal scene animation doesn't move the sky.
    output.velocity = float2(0.0, 0.0);
    return output;
}
