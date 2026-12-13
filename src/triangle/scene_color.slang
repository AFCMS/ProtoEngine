// Current working space: nonnegative, scene-linear BT.709 / D65. Keep the
// math in FP32; the attachment is the only FP16 conversion.
float4 storeSceneColor(float3 radiance)
{
    if (!all(isfinite(radiance)) || any(radiance < 0.0) || any(radiance > 65504.0))
        return float4(1.0, 0.0, 1.0, 2.0); // Diagnostic magenta; alpha flags bad input for readback.
    return float4(radiance, 1.0);
}
