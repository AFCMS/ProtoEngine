#include <NoGraphicsAPI/shader.slang>
#include "triangle_shared.h"
#include "scene_color.slang"

GPU_ROOT(TriangleFrame, root);

struct VertexOutput
{
    float4 position : SV_Position;
    float4 base_color : COLOR0;
    float2 uv : TEXCOORD0;
    nointerpolation uint texture_index : TEXCOORD1;
};

[shader("vertex")]
VertexOutput modelVertex(uint vertex_id : SV_VertexID)
{
    ModelVertex vertex = root.model_vertices[vertex_id];
    float2 view_xy = float2(dot(vertex.position.xyz, root.camera_right.xyz),
                            dot(vertex.position.xyz, root.camera_down.xyz));
    float view_z = dot(vertex.position.xyz, root.camera_forward.xyz) + root.camera_projection.z;
    VertexOutput output;
    // Infinite far plane; finite geometry has depth below the sky's depth of 1.
    output.position = float4(view_xy * root.camera_projection.xy + root.transform.xy * view_z,
                             view_z - root.camera_projection.w, view_z);
    output.base_color = vertex.base_color;
    output.uv = vertex.uv;
    output.texture_index = vertex.texture;
    return output;
}

[shader("fragment")]
float4 modelFragment(VertexOutput input) : SV_Target0
{
    uint slot = gpu_nonuniform_index(input.texture_index);
    Texture2D<float4> texture = gpu_texture<Texture2D<float4>>(slot);
    SamplerState sampler = gpu_sampler(slot);
    return storeSceneColor(texture.Sample(sampler, input.uv).rgb * input.base_color.rgb);
}

struct TemporalOutput
{
    float4 color : SV_Target0;
    float2 velocity : SV_Target1;
};

[shader("fragment")]
TemporalOutput modelTemporal(VertexOutput input)
{
    TemporalOutput output;
    output.color = modelFragment(input);
    output.velocity = root.transform.zw;
    return output;
}
