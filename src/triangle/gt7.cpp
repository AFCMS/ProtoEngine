// GT7 operator adapted from Polyphony Digital's SIGGRAPH 2025 sample, v1.0.
// Copyright (c) 2025 Polyphony Digital Inc. (MIT; see gt7-LICENSE.txt).
// https://blog.selfshadow.com/publications/s2025-shading-course/pdi/supplemental/gt7_tone_mapping.cpp
#include "gt7.hpp"

#include <algorithm>
#include <cmath>

namespace {

constexpr float m1 = 0.1593017578125F;
constexpr float m2 = 78.84375F;
constexpr float c1 = 0.8359375F;
constexpr float c2 = 18.8515625F;
constexpr float c3 = 18.6875F;
constexpr float mid_point = 0.538F;
constexpr float toe_strength = 1.280F;
constexpr float nits_per_unit = 100.0F;
constexpr float pq_peak_nits = 10000.0F;
constexpr float sdr_peak_nits = 250.0F;
// Engine input domain: the largest FP16 scene value at the maximum +16 EV.
constexpr float max_exposed_value = 65504.0F * 65536.0F;

float inverse_pq(float linear) {
  const float y = linear * nits_per_unit / pq_peak_nits;
  const float ym = std::pow(y, m1);
  return std::exp2(m2 * (std::log2(c1 + c2 * ym) - std::log2(1.0F + c3 * ym)));
}

float pq(float code) {
  const float np = std::pow(std::clamp(code, 0.0F, 1.0F), 1.0F / m2);
  const float l = std::max(np - c1, 0.0F) / (c2 - c3 * np);
  return std::pow(l, 1.0F / m1) * pq_peak_nits / nits_per_unit;
}

float dot(float3 a, float3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

float3 to_ictcp(float3 rgb) {
  const float3 p{inverse_pq(dot(rgb, {1688, 2146, 262}) / 4096.0F),
                 inverse_pq(dot(rgb, {683, 2951, 462}) / 4096.0F),
                 inverse_pq(dot(rgb, {99, 309, 3688}) / 4096.0F)};
  return {0.5F * (p.x + p.y), dot(p, {6610, -13613, 7003}) / 4096.0F,
          dot(p, {17933, -17390, -543}) / 4096.0F};
}

float3 from_ictcp(float3 color) {
  const float3 lms{pq(dot(color, {1, 0.00860904F, 0.11103F})),
                   pq(dot(color, {1, -0.00860904F, -0.11103F})),
                   pq(dot(color, {1, 0.560031F, -0.320627F}))};
  return {
      std::max(dot(lms, {3.43661F, -2.50645F, 0.0698454F}), 0.0F),
      std::max(dot(lms, {-0.79133F, 1.9836F, -0.192271F}), 0.0F),
      std::max(dot(lms, {-0.0259499F, -0.0989137F, 1.12486F}), 0.0F),
  };
}

float smoothstep(float start, float end, float x) {
  const float t = std::clamp((x - start) / (end - start), 0.0F, 1.0F);
  return t * t * (3.0F - 2.0F * t);
}

float curve(float x, const Gt7Parameters &p) {
  if (x >= p.shoulder_start)
    return p.shoulder_a + p.shoulder_b * std::exp(x * p.shoulder_c);
  const float w = smoothstep(0.0F, mid_point, x);
  const float toe = mid_point * std::pow(x / mid_point, toe_strength);
  return (1.0F - w) * toe + w * x;
}

float sanitize(float x) {
  return std::isfinite(x) ? std::clamp(x, 0.0F, max_exposed_value) : 0.0F;
}

} // namespace

Gt7Parameters gt7::hdr_parameters(float peak_nits) {
  const float peak = peak_nits / nits_per_unit;
  constexpr float alpha = 0.25F;
  constexpr float linear_section = 0.444F;
  constexpr float k = (linear_section - 1.0F) / (alpha - 1.0F);
  const float shoulder_start = peak * linear_section;
  return {
      .peak = peak,
      .peak_ictcp = inverse_pq(peak), // A neutral has identical L, M and S.
      .output_scale = 1.0F,
      .shoulder_start = shoulder_start,
      .shoulder_a = shoulder_start + peak * k,
      .shoulder_b = -peak * k * std::exp(linear_section / k),
      .shoulder_c = -1.0F / (k * peak),
  };
}

Gt7Parameters gt7::sdr_parameters() {
  auto parameters = hdr_parameters(sdr_peak_nits);
  parameters.output_scale = 1.0F / parameters.peak;
  return parameters;
}

float3 gt7::map(float3 exposed_bt2020, const Gt7Parameters &p) {
  const float3 rgb{sanitize(exposed_bt2020.x), sanitize(exposed_bt2020.y),
                   sanitize(exposed_bt2020.z)};
  const float3 original = to_ictcp(rgb);
  const float3 twisted{curve(rgb.x, p), curve(rgb.y, p), curve(rgb.z, p)};
  const float intensity = to_ictcp(twisted).x;
  const float chroma =
      1.0F - smoothstep(0.98F, 1.16F, original.x / p.peak_ictcp);
  const float3 untwisted =
      from_ictcp({intensity, original.y * chroma, original.z * chroma});
  const auto blend = [&p](float a, float b) {
    return std::min(0.4F * a + 0.6F * b, p.peak) * p.output_scale;
  };
  return {blend(twisted.x, untwisted.x), blend(twisted.y, untwisted.y),
          blend(twisted.z, untwisted.z)};
}

// D65 matrices derived through XYZ from W3C CSS Color 4 §19.
float3 gt7::bt709_to_bt2020(float3 rgb) {
  return {dot(rgb, {0.627403896F, 0.329283038F, 0.043313066F}),
          dot(rgb, {0.069097289F, 0.919540395F, 0.011362316F}),
          dot(rgb, {0.016391439F, 0.088013308F, 0.895595253F})};
}

float3 gt7::bt2020_to_bt709(float3 rgb) {
  return {dot(rgb, {1.660491002F, -0.587641139F, -0.072849863F}),
          dot(rgb, {-0.124550474F, 1.132899897F, -0.008349423F}),
          dot(rgb, {-0.018150763F, -0.100578898F, 1.118729661F})};
}

float3 gt7::fit_sdr_gamut(float3 rgb) {
  const auto [low, high] = std::minmax({rgb.x, rgb.y, rgb.z});
  if (low >= 0.0F && high <= 1.0F)
    return rgb;
  const float neutral = std::clamp(
      dot(rgb, {0.212639006F, 0.715168679F, 0.072192315F}), 0.0F, 1.0F);
  const float lower = low < 0.0F ? neutral / (neutral - low) : 1.0F;
  const float upper = high > 1.0F ? (1.0F - neutral) / (high - neutral) : 1.0F;
  const float chroma = std::min(lower, upper);
  const auto fit = [&](float x) {
    return std::clamp(neutral + (x - neutral) * chroma, 0.0F, 1.0F);
  };
  return {fit(rgb.x), fit(rgb.y), fit(rgb.z)};
}
