/*
 * Copyright (C) 2026 WarcraftXL
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <https://www.gnu.org/licenses/>.
 */

#ifndef MP_GRASS_WIND_HLSLI
#define MP_GRASS_WIND_HLSLI

cbuffer GrassWind : register(b13)
{
    float4 windWave;
    float4 windCrossWave;
    float4 windTime;
    float4 windPlant;
    float4 partingUnit;
    float4 partingShape;
};

static const float kTurn = 6.2831853;
static const float kYardsAtFullWeight = 1.5;
static const float kLeastHeight = 0.3;

float WaveAt(float2 place, float2 cycles, float offset)
{
    precise float turns = frac(dot(place, cycles) + offset);
    return sin(turns * kTurn);
}

float2 SwayAt(float2 place, float plant, float yardsAway)
{
    float jitter = plant * windPlant.z;
    float main = WaveAt(place, windWave.zw, jitter + windTime.x) + windTime.z;
    float cross = WaveAt(place, windCrossWave.zw, jitter + windTime.y);
    float strength = (windPlant.x + plant * windPlant.y) / (1.0 + yardsAway * windPlant.w);
    return (windWave.xy * main + windCrossWave.xy * cross) * strength;
}

float2 PartingAt(float3 place, float3 camera)
{
    float3 away = place - camera - partingUnit.xyz;
    float yards = sqrt(dot(away.xy, away.xy) + 1.0e-6);
    float push = partingShape.x * saturate(1.0 - yards * partingShape.y);
    return away.xy / yards * push * saturate((away.z - partingShape.z) * partingShape.w);
}

float3 BlownGrass(float3 place, float weight, float plant, float3 camera)
{
    float height = weight * kYardsAtFullWeight;
    precise float2 away = (SwayAt(place.xy, plant, length(place - camera)) + PartingAt(place, camera)) * height;
    precise float drop = dot(away, away) / (2.0 * max(height, kLeastHeight));
    precise float3 blown = float3(place.xy + away, place.z - drop);
    return blown;
}

#endif
