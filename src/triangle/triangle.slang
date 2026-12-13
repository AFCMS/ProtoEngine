#include <NoGraphicsAPI/shader.slang>
#include "triangle_shared.h"
#include "scene_color.slang"

GPU_ROOT(TriangleFrame, root);

static const float2 positions[3] = {
    float2(0.0, -0.65),
    float2(0.59, 0.53),
    float2(-0.59, 0.53),
};

static const float3 colors[3] = {
    float3(1.0, 0.24, 0.08),
    float3(0.08, 0.75, 0.48),
    float3(0.15, 0.30, 1.0),
};

struct VertexOutput
{
    float4 position : SV_Position;
    float3 color : COLOR0;
};

[shader("vertex")]
VertexOutput vertexMain(uint vertexIndex : SV_VertexID)
{
    VertexOutput output;
    output.position = float4(positions[vertexIndex] + root.transform.xy, 0.0, 1.0);
    output.color = colors[vertexIndex];
    return output;
}

[shader("fragment")]
float4 fragmentMain(VertexOutput input) : SV_Target0
{
    return storeSceneColor(input.color);
}

struct TemporalOutput
{
    float4 color : SV_Target0;
    float2 velocity : SV_Target1;
};

[shader("fragment")]
TemporalOutput sceneTemporal(VertexOutput input)
{
    TemporalOutput output;
    output.color = fragmentMain(input);
    output.velocity = root.transform.zw;
    return output;
}
