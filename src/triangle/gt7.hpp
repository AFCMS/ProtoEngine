#ifndef PROTOENGINE_GT7_HPP
#define PROTOENGINE_GT7_HPP

#include "gt7_shared.h"

namespace gt7 {

Gt7Parameters sdr_parameters();
// The published GT7 curve parameters are calibrated for 250–10,000 nits.
Gt7Parameters hdr_parameters(float peak_nits);
float3 map(float3 exposed_bt2020, const Gt7Parameters &parameters);

float3 bt709_to_bt2020(float3 rgb);
float3 bt2020_to_bt709(float3 rgb);
float3 fit_sdr_gamut(float3 linear_bt709);

} // namespace gt7

#endif
