#pragma once

#include <spatial/ImpulseResponseGenerator.h>
#include <spatial/RayTracingEngine.h>
#include <spatial/SimulationScene.h>

#include <string>

namespace spatial::cli
{

// The inputs and results of one spatial_cli run as JSON (--report-json),
// for comparing with another implementation
// (scripts/compare-pyroomacoustics.py, docs/validation.md):
//
// - the room, the material of each face (its absorption in the 8
//   simulation bands and its scattering coefficient), the source and the
//   listener, the medium (temperature, humidity, speed of sound, the
//   pure-tone air attenuation of each band in dB/m);
// - the simulation settings (sample rate, IR length and origin, N_ism,
//   rays, maximum reflections, receiver radius, seed);
// - every image source of the IR: order, reflections per face, position,
//   path length, arrival time t_emit, the amplitude a_b of each band and the
//   part of it that is air absorption (sqrt of Medium::airEnergyFactors);
// - the analysis of the mono channel (analyzeImpulseResponse) and the
//   Sabine and Eyring reverberation times.
//
// Numbers are written with 17 significant digits; values that are missing
// or not finite are written as null. Bands follow nominalBandFrequenciesHz,
// faces allFaces.
[[nodiscard]] std::string reportJson (const SimulationScene& scene, const RayTracingSettings& settings, double receiverRadiusM,
                                      const ImpulseResponse& response);

} // namespace spatial::cli
