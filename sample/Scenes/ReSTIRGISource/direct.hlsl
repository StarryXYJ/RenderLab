#include "RaySampling.hlsli"
#include "RectAreaLight.hlsli"
#include "reprojection.hlsli"

RaytracingAccelerationStructure Scene : register(t0);
Texture2D<float> Depth : register(t1);
Texture2D<float4> NormalRoughness : register(t2);
Texture2D<float4> AlbedoMetallic : register(t3);
cbuffer Parameters : register(b4)
{
    row_major float4x4 InverseViewProjection;
    row_major float4x4 ViewProjection;
    float4 Camera;
    uint4 Options; // point count, rectangle count, sample sequence, mode
    float4 Points[16];
    float4 Rectangles[8];
    uint4 Reuse; // previous valid, spatial enabled, submission index, diagnostic mode
    uint4 Sampling; // independent initial estimates
};
#ifdef SPIRV
[[vk::image_format("rgba32f")]]
#endif
RWTexture2D<float4> Output : register(u5);

struct Receiver
{
    float3 position, normal, view, baseColor;
    float metallic, roughness;
};

struct LightSample
{
    uint index;
    float2 uv;
};

struct LightEvaluation
{
    float3 position, contribution;
};

struct DiReservoir
{
    float4 position;
    float4 normalRoughness;
    float4 material;
    float2 uv;
    uint lightIndex;
    uint count;
    float weightSum;
    float selectedTarget;
    float2 pad;
};
StructuredBuffer<DiReservoir> PreviousReservoirs : register(t6);
RWStructuredBuffer<DiReservoir> Reservoirs : register(u7);
StructuredBuffer<float4> PreviousView : register(t8);
StructuredBuffer<DiReservoir> SpatialReservoirs : register(t9);

float Random(inout uint state)
{
    state = RaySampleHash(state + 0x9e3779b9u);
    return (state >> 8) * (1.0 / 16777216.0);
}

RectEmitter RectLight(uint index)
{
    uint first = index * 4;
    RectEmitter light;
    light.center = Rectangles[first].xyz;
    light.area = Rectangles[first].w;
    light.edgeU = Rectangles[first + 1].xyz;
    light.edgeV = Rectangles[first + 2].xyz;
    light.normal = Rectangles[first + 3].xyz;
    return light;
}

// Conditional contribution with the emitter sample's PDF divided out.
// Choosing the emitter is a separate discrete probability.
LightEvaluation EvaluateLight(Receiver receiver, LightSample sample)
{
    LightEvaluation result = (LightEvaluation)0;
    float3 direction, lightRadiance;
    if (sample.index < Options.x)
    {
        float4 positionRange = Points[sample.index * 2];
        float4 colorIntensity = Points[sample.index * 2 + 1];
        float3 delta = positionRange.xyz - receiver.position;
        float distance2 = dot(delta, delta);
        float q = distance2 / (positionRange.w * positionRange.w);
        float falloff = saturate(1 - q * q);
        if (falloff <= 0 || distance2 <= 1e-8) return result;
        direction = delta * rsqrt(distance2);
        result.position = positionRange.xyz;
        lightRadiance = colorIntensity.rgb * colorIntensity.w *
                        (falloff * falloff / max(distance2, 1e-4));
    }
    else
    {
        uint index = sample.index - Options.x;
        uint first = index * 4;
        RectEmitterSample area = SampleRectEmitter(RectLight(index), receiver.position, sample.uv, 1);
        if (area.pdfOmega <= 0) return result;
        direction = area.direction;
        result.position = area.position;
        lightRadiance = float3(Rectangles[first + 1].w, Rectangles[first + 2].w,
                               Rectangles[first + 3].w) / area.pdfOmega;
    }

    result.contribution = EvaluateBRDF(receiver.baseColor, receiver.metallic, receiver.roughness,
                                      receiver.normal, receiver.view, direction) * lightRadiance;
    return result;
}

bool Visible(Receiver receiver, float3 lightPosition, uint lightIndex, inout uint rays)
{
    const float3 origin = receiver.position + receiver.normal * .002;
    const float3 delta = lightPosition - origin;
    const float distance = length(delta);
    if (!(distance > .002)) return false;
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = delta / distance;
    ray.TMin = .001;
    ray.TMax = distance - .001;
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;
    ++rays;
    query.TraceRayInline(Scene, RAY_FLAG_NONE, 1, ray);
    while (query.Proceed()) {}
    if (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT) return false;
    [loop] for (uint index = 0; index < Options.y; ++index)
    {
        float hitDistance;
        if (lightIndex != Options.x + index &&
            IntersectRectEmitter(RectLight(index), ray.Origin, ray.Direction, ray.TMin, ray.TMax,
                                 hitDistance)) return false;
    }
    return true;
}

float Target(float3 contribution)
{
    return dot(max(contribution, 0), float3(.2126, .7152, .0722));
}

float3 Reference(Receiver receiver, uint pixel)
{
    uint rays = 0;
    float3 sum = 0;
    [loop] for (uint index = 0; index < Options.x + Options.y; ++index)
    {
        LightSample sample;
        sample.index = index;
        const uint count = index < Options.x ? 1 : 256;
        [loop] for (uint i = 0; i < count; ++i)
        {
            sample.uv = ReflectionSample(i, PathSamplePixel(pixel, Options.z) ^ RaySampleHash(index));
            const LightEvaluation light = EvaluateLight(receiver, sample);
            if (Target(light.contribution) > 0 && Visible(receiver, light.position, index, rays))
                sum += light.contribution / count;
        }
    }
    return sum;
}

// A positive target on every emitter keeps proposal support when samples move to
// a different receiver, including when the source was outside a point lamp range.
float ReuseTarget(float3 contribution)
{
    return max(Target(contribution), 1e-8);
}

void Update(inout DiReservoir reservoir, LightSample sample, float target, float weight,
            uint count, float selectionSample)
{
    const float total = reservoir.weightSum + weight;
    if (!(weight > 0) || !isfinite(total)) return;
    reservoir.weightSum = total;
    reservoir.count += count;
    if (selectionSample * total < weight)
    {
        reservoir.uv = sample.uv;
        reservoir.lightIndex = sample.index;
        reservoir.selectedTarget = target;
    }
}

DiReservoir InitialReservoir(Receiver receiver, inout uint state)
{
    DiReservoir reservoir = (DiReservoir)0;
    reservoir.position = float4(receiver.position, 1);
    reservoir.normalRoughness = float4(receiver.normal, receiver.roughness);
    reservoir.material = float4(receiver.baseColor, receiver.metallic);
    const uint candidateCount = 4;
    const uint lightCount = Options.x + Options.y;
    [unroll] for (uint i = 0; i < candidateCount; ++i)
    {
        LightSample sample;
        sample.index = min((uint)(Random(state) * lightCount), lightCount - 1);
        sample.uv.x = Random(state);
        sample.uv.y = Random(state);
        const LightEvaluation light = EvaluateLight(receiver, sample);
        const float target = ReuseTarget(light.contribution);
        Update(reservoir, sample, target, target * lightCount, 1, Random(state));
    }
    return reservoir;
}

LightSample Selected(DiReservoir reservoir)
{
    LightSample sample;
    sample.index = reservoir.lightIndex;
    sample.uv = reservoir.uv;
    return sample;
}

float3 Resolve(Receiver receiver, DiReservoir reservoir, inout uint rays)
{
    if (reservoir.count == 0) return 0;
    const LightEvaluation light = EvaluateLight(receiver, Selected(reservoir));
    if (Target(light.contribution) <= 0) return 0;
    if (Visible(receiver, light.position, reservoir.lightIndex, rays))
        return (light.contribution / reservoir.selectedTarget) *
               (reservoir.weightSum / reservoir.count);
    return 0;
}

bool Similar(Receiver receiver, DiReservoir donor)
{
    const float3 delta = donor.position.xyz - receiver.position;
    return donor.count > 0 && donor.lightIndex < Options.x + Options.y &&
           dot(donor.normalRoughness.xyz, receiver.normal) > .97 &&
           dot(delta, delta) < .0144 && abs(dot(delta, receiver.normal)) < .02 &&
           abs(donor.normalRoughness.w - receiver.roughness) < .04 &&
           all(abs(donor.material - float4(receiver.baseColor, receiver.metallic)) < .04);
}

void Merge(Receiver receiver, inout DiReservoir reservoir, DiReservoir donor, inout uint state)
{
    if (!Similar(receiver, donor)) return;
    const LightSample sample = Selected(donor);
    const float target = ReuseTarget(EvaluateLight(receiver, sample).contribution);
    const uint count = min(donor.count, 32u);
    const float weight = donor.weightSum * (float(count) / donor.count) *
                         (target / donor.selectedTarget);
    Update(reservoir, sample, target, weight, count, Random(state));
}

bool ReadReceiver(uint2 pixel, uint2 extent, out Receiver receiver)
{
    receiver = (Receiver)0;
    const float depth = Depth.Load(int3(pixel, 0));
    const float4 normal = NormalRoughness.Load(int3(pixel, 0));
    if (depth <= 1e-7 || normal.w < 0 || Options.x + Options.y == 0) return false;
    const float2 ndc = float2((pixel.x + .5) * 2 / extent.x - 1, 1 - (pixel.y + .5) * 2 / extent.y);
    const float4 world = mul(InverseViewProjection, float4(ndc, depth, 1));
    const float4 material = AlbedoMetallic.Load(int3(pixel, 0));
    receiver.position = world.xyz / world.w;
    receiver.view = SafeNormalize(Camera.xyz - receiver.position);
    receiver.normal = SafeNormalize(normal.xyz);
    receiver.baseColor = max(material.rgb, 0);
    receiver.metallic = saturate(material.a);
    receiver.roughness = clamp(normal.w, .045, 1);
    return true;
}

[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
    uint2 extent;
    Output.GetDimensions(extent.x, extent.y);
    if (any(id.xy >= extent)) return;
    Receiver receiver;
    uint rays = 0;
    float3 radiance = 0;
    if (ReadReceiver(id.xy, extent, receiver))
    {
        const uint pixel = id.x + id.y * extent.x;
        uint state = RaySampleHash(pixel ^ RaySampleHash(Options.z));
        if (Options.w != 0) radiance = Reference(receiver, pixel);
        else
        {
            [loop] for (uint i = 0; i < Sampling.x; ++i)
                radiance += Resolve(receiver, InitialReservoir(receiver, state), rays);
            radiance /= Sampling.x;
        }
    }
    Output[id.xy] = float4(radiance, Reuse.w == 2 ? rays : 1);
}

[numthreads(8, 8, 1)]
void TemporalMain(uint3 id : SV_DispatchThreadID)
{
    uint2 extent;
    Output.GetDimensions(extent.x, extent.y);
    if (any(id.xy >= extent)) return;
    const uint pixel = id.x + id.y * extent.x;
    Receiver receiver;
    DiReservoir reservoir = (DiReservoir)0;
    uint rays = 0;
    float3 radiance = 0;
    if (ReadReceiver(id.xy, extent, receiver))
    {
        uint state = RaySampleHash(pixel ^ RaySampleHash(Options.z));
        reservoir = InitialReservoir(receiver, state);
        if (Reuse.x != 0 && asuint(PreviousView[4].w) + 1u == Reuse.z)
        {
            const float4x4 oldView =
                float4x4(PreviousView[0], PreviousView[1], PreviousView[2], PreviousView[3]);
            const float3 movement = Camera.xyz - PreviousView[4].xyz;
            const bool compatibleView = dot(movement, movement) <= .09 &&
                dot(oldView[3].xyz, ViewProjection[3].xyz) >= .9848;
            int2 oldPixel;
            if (compatibleView && ReprojectPixel(receiver.position, oldView, extent, oldPixel))
                Merge(receiver, reservoir, PreviousReservoirs[oldPixel.x + oldPixel.y * extent.x],
                      state);
        }
        if (Reuse.y == 0 && Reuse.w != 1) radiance = Resolve(receiver, reservoir, rays);
    }
    Reservoirs[pixel] = reservoir;
    Output[id.xy] = Reuse.w == 1 ? float4(reservoir.count, Reuse.x, 0, 1) :
                                  float4(radiance, Reuse.w == 2 ? rays : 1);
}

[numthreads(8, 8, 1)]
void SpatialMain(uint3 id : SV_DispatchThreadID)
{
    uint2 extent;
    Output.GetDimensions(extent.x, extent.y);
    if (any(id.xy >= extent)) return;
    Receiver receiver;
    uint rays = 0;
    float3 radiance = 0;
    DiReservoir reservoir = (DiReservoir)0;
    if (ReadReceiver(id.xy, extent, receiver))
    {
        const uint pixel = id.x + id.y * extent.x;
        uint state = RaySampleHash(pixel ^ RaySampleHash(Options.z ^ 0xa511e9b3u));
        reservoir = SpatialReservoirs[pixel];
        const int2 offsets[4] = {int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1)};
        const int2 neighbor = int2(id.xy) + offsets[min((uint)(Random(state) * 4), 3u)];
        if (all(neighbor >= 0) && all(neighbor < int2(extent)))
            Merge(receiver, reservoir, SpatialReservoirs[neighbor.x + neighbor.y * extent.x],
                  state);
        if (Reuse.w != 1) radiance = Resolve(receiver, reservoir, rays);
    }
    Output[id.xy] = Reuse.w == 1 ? float4(reservoir.count, Reuse.x, 0, 1) :
                                  float4(radiance, Reuse.w == 2 ? rays : 1);
}
