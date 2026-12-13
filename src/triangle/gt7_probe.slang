#include <NoGraphicsAPI/shader.slang>
#include "gt7.slang"

GPU_ROOT(Gt7ProbeRoot, root);

[shader("compute")]
[numthreads(64, 1, 1)]
void gt7Probe(uint3 thread : SV_DispatchThreadID)
{
    if (thread.x >= root.count)
        return;
    Gt7ProbeSample sample = root.samples[thread.x];
    root.mapped[thread.x] = float4(gt7Map(sample.exposed_bt2020.rgb, sample.parameters), 1.0);
}
