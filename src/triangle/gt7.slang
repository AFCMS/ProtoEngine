// GT7 operator adapted from Polyphony Digital's SIGGRAPH 2025 sample, v1.0.
// Copyright (c) 2025 Polyphony Digital Inc. (MIT; see gt7-LICENSE.txt).
// https://blog.selfshadow.com/publications/s2025-shading-course/pdi/supplemental/gt7_tone_mapping.cpp
#include "gt7_shared.h"

static const float gt7M1 = 0.1593017578125;
static const float gt7M2 = 78.84375;
static const float gt7C1 = 0.8359375;
static const float gt7C2 = 18.8515625;
static const float gt7C3 = 18.6875;

// ICtCp uses an unbounded forward PQ conversion. Display encoding imposes
// its own absolute range at the call site.
float3 gt7InversePq(float3 linear)
{
    // Keep scene values above 10,000 nits, as in the reference sample.
    float3 y = pow((linear * 100.0) / 10000.0, gt7M1);
    // Same rational ST 2084 curve, without subtracting nearly equal logs.
    return pow(1.0 + ((gt7C1 - 1.0) + (gt7C2 - gt7C3) * y) /
                     (1.0 + gt7C3 * y), gt7M2);
}

float3 gt7Pq(float3 code)
{
    float3 n = pow(saturate(code), 1.0 / gt7M2);
    float3 y = max(n - gt7C1, 0.0) / ((gt7C2 - gt7C3) + gt7C3 * (1.0 - n));
    return pow(y, 1.0 / gt7M1) * 100.0;
}

float3 gt7ToIctcp(float3 rgb)
{
    float3 lms = float3(dot(rgb, float3(1688, 2146, 262)),
                       dot(rgb, float3(683, 2951, 462)),
                       dot(rgb, float3(99, 309, 3688))) / 4096.0;
    float3 p = gt7InversePq(lms);
    return float3(0.5 * (p.x + p.y),
                  dot(p, float3(6610, -13613, 7003)) / 4096.0,
                  dot(p, float3(17933, -17390, -543)) / 4096.0);
}

float3 gt7FromIctcp(float3 ic)
{
    float3 lms = gt7Pq(float3(dot(ic, float3(1, 0.00860904, 0.11103)),
                             dot(ic, float3(1, -0.00860904, -0.11103)),
                             dot(ic, float3(1, 0.560031, -0.320627))));
    return max(float3(dot(lms, float3(3.43661, -2.50645, 0.0698454)),
                      dot(lms, float3(-0.79133, 1.9836, -0.192271)),
                      dot(lms, float3(-0.0259499, -0.0989137, 1.12486))), 0.0);
}

float gt7Curve(float x, Gt7Parameters p)
{
    if (x >= p.shoulder_start)
        return p.shoulder_a + p.shoulder_b * exp(x * p.shoulder_c);
    const float mid = 0.538;
    float weight = smoothstep(0.0, mid, x);
    float toe = mid * pow(x / mid, 1.280);
    return (1.0 - weight) * toe + weight * x;
}

float gt7Sanitize(float x)
{
    // FP16 scene range at +16 EV, not a clamp to the output peak.
    return isfinite(x) ? clamp(x, 0.0, 65504.0 * 65536.0) : 0.0;
}

float3 gt7Map(float3 exposedBt2020, Gt7Parameters p)
{
    float3 rgb = float3(gt7Sanitize(exposedBt2020.x),
                        gt7Sanitize(exposedBt2020.y),
                        gt7Sanitize(exposedBt2020.z));
    float3 original = gt7ToIctcp(rgb);
    float3 twisted = float3(gt7Curve(rgb.x, p), gt7Curve(rgb.y, p), gt7Curve(rgb.z, p));
    float intensity = gt7ToIctcp(twisted).x;
    float chroma = 1.0 - smoothstep(0.98, 1.16, original.x / p.peak_ictcp);
    float3 untwisted = gt7FromIctcp(float3(intensity, original.yz * chroma));
    return min(0.4 * twisted + 0.6 * untwisted, p.peak) * p.output_scale;
}

// D65 matrices derived through XYZ from W3C CSS Color 4 §19.
float3 bt709ToBt2020(float3 rgb)
{
    return float3(dot(rgb, float3(0.627403896, 0.329283038, 0.043313066)),
                  dot(rgb, float3(0.069097289, 0.919540395, 0.011362316)),
                  dot(rgb, float3(0.016391439, 0.088013308, 0.895595253)));
}

float3 bt2020ToBt709(float3 rgb)
{
    return float3(dot(rgb, float3(1.660491002, -0.587641139, -0.072849863)),
                  dot(rgb, float3(-0.124550474, 1.132899897, -0.008349423)),
                  dot(rgb, float3(-0.018150763, -0.100578898, 1.118729661)));
}

float3 fitSdrGamut(float3 rgb)
{
    float low = min(rgb.x, min(rgb.y, rgb.z));
    float high = max(rgb.x, max(rgb.y, rgb.z));
    if (low >= 0.0 && high <= 1.0)
        return rgb;
    // Reduce saturation along a straight line to equal-luminance neutral.
    float neutral = saturate(dot(rgb, float3(0.212639006, 0.715168679, 0.072192315)));
    float lower = low < 0.0 ? neutral / (neutral - low) : 1.0;
    float upper = high > 1.0 ? (1.0 - neutral) / (high - neutral) : 1.0;
    return saturate(neutral + (rgb - neutral) * min(lower, upper));
}
