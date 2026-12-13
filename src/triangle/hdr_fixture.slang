#include <NoGraphicsAPI/shader.slang>
#include "triangle_shared.h"
#include "scene_color.slang"

GPU_ROOT(TriangleFrame, root);

float3 materialSphere(float2 uv)
{
    float cell = uv.x * 6.0;
    float2 p = 2.45 * float2(frac(cell) - 0.5,
                            (uv.y - 0.625) * 6.0 * root.metrics.w * root.metrics.x);
    if (dot(p, p) >= 1.0)
        return float3(0.02);

    // Diagnostic lobes, not the glTF lighting model planned for S1.
    static const float powers[3] = {128.0, 24.0, 6.0};
    uint column = min(uint(cell), 5u);
    float3 normal = float3(p.x, -p.y, sqrt(1.0 - dot(p, p)));
    float3 light = normalize(float3(-0.4, 0.5, 1.0));
    float3 halfway = normalize(light + float3(0.0, 0.0, 1.0));
    float diffuse = saturate(dot(normal, light));
    float specular = pow(saturate(dot(normal, halfway)), powers[column % 3]);
    if (column < 3)
        return float3(0.42, 0.21, 0.12) * (0.10 + diffuse) + 1.5 * specular;
    return float3(9.0, 5.5, 2.4) * specular;
}

bool movingEdge(float2 uv)
{
    float offset = 0.5 * (root.transform.x - root.clip_jitter.x);
    float center = 0.32 + 0.6 * (uv.y - 0.8) + offset;
    return uv.y >= 0.8 && uv.y < 0.96 && abs(uv.x - center) < 0.03;
}

float3 fixtureColor(float2 uv, bool edge)
{
    uint patch = min(uint(uv.x * 8.0), 7u);
    static const float neutral[8] = {0, 0.0009765625, 0.015625, 0.125, 0.5, 1, 2, 16};
    static const float3 emissive[8] = {
        float3(12, 0, 0), float3(0, 12, 0), float3(0, 0, 12), float3(12, 3, 0),
        float3(0, 6, 12), float3(12, 0, 6), float3(3, 0, 12), float3(12, 12, 0)
    };
    if (uv.y < 0.22)
        return neutral[patch].xxx;
    if (uv.y < 0.42)
        return emissive[patch];
    if (uv.y < 0.8)
        return materialSphere(uv);
    return edge ? float3(8.0) : float3(0.02);
}

float2 fixtureUv(float4 position)
{
    return saturate(position.xy * root.metrics.xy - 0.5 * root.clip_jitter);
}

[shader("fragment")]
float4 fixtureMain(float4 position : SV_Position) : SV_Target0
{
    float2 uv = fixtureUv(position);
    return storeSceneColor(fixtureColor(uv, movingEdge(uv)));
}

struct FixtureTemporalOutput
{
    float4 color : SV_Target0;
    float2 velocity : SV_Target1;
};

[shader("fragment")]
FixtureTemporalOutput fixtureTemporal(float4 position : SV_Position)
{
    float2 uv = fixtureUv(position);
    bool edge = movingEdge(uv);
    FixtureTemporalOutput output;
    output.color = storeSceneColor(fixtureColor(uv, edge));
    output.velocity = edge ? root.transform.zw : float2(0.0);
    return output;
}
