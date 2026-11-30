#include "RaySampling.hlsli"
#include "RectAreaLight.hlsli"

RaytracingAccelerationStructure Scene : register(t0);
Texture2D<float> Depth : register(t1);
Texture2D<float4> NormalRoughness : register(t2);
Texture2D<float4> AlbedoMetallic : register(t3);
cbuffer Parameters : register(b4)
{
    row_major float4x4 InverseViewProjection;
    float4 Camera;
    uint4 Options; // point count, rectangle count, sample sequence, mode
    float4 Points[16];
    float4 Rectangles[8];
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

bool Visible(Receiver receiver, float3 lightPosition, uint lightIndex)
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
            if (Target(light.contribution) > 0 && Visible(receiver, light.position, index))
                sum += light.contribution / count;
        }
    }
    return sum;
}

float3 InitialReservoir(Receiver receiver, uint pixel)
{
    uint state = RaySampleHash(pixel ^ RaySampleHash(Options.z));
    const uint candidateCount = 4;
    const uint lightCount = Options.x + Options.y;
    LightEvaluation selected = (LightEvaluation)0;
    uint selectedIndex = 0;
    float total = 0, selectedTarget = 0;
    [unroll] for (uint i = 0; i < candidateCount; ++i)
    {
        LightSample sample;
        sample.index = min((uint)(Random(state) * lightCount), lightCount - 1);
        sample.uv.x = Random(state);
        sample.uv.y = Random(state);
        LightEvaluation candidate = EvaluateLight(receiver, sample);
        candidate.contribution *= lightCount;
        const float target = Target(candidate.contribution);
        const float selectionSample = Random(state);
        if (!(target > 0) || !isfinite(total + target)) continue;
        total += target;
        if (selectionSample * total < target)
        {
            selected = candidate;
            selectedIndex = sample.index;
            selectedTarget = target;
        }
    }
    // Visibility is evaluated at the receiver after resampling, with the same
    // normalization used to select the unoccluded candidates.
    if (selectedTarget > 0 && Visible(receiver, selected.position, selectedIndex))
        return (selected.contribution / selectedTarget) * (total / candidateCount);
    return 0;
}

[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
    uint width, height;
    Output.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) return;
    const float depth = Depth.Load(int3(id.xy, 0));
    const float4 normal = NormalRoughness.Load(int3(id.xy, 0));
    if (depth <= 1e-7 || normal.w < 0 || Options.x + Options.y == 0)
    {
        Output[id.xy] = float4(0, 0, 0, 1);
        return;
    }
    const float2 ndc = float2((id.x + .5) * 2 / width - 1, 1 - (id.y + .5) * 2 / height);
    const float4 world = mul(InverseViewProjection, float4(ndc, depth, 1));
    const float4 material = AlbedoMetallic.Load(int3(id.xy, 0));
    Receiver receiver;
    receiver.position = world.xyz / world.w;
    receiver.view = SafeNormalize(Camera.xyz - receiver.position);
    receiver.normal = SafeNormalize(normal.xyz);
    receiver.baseColor = max(material.rgb, 0);
    receiver.metallic = saturate(material.a);
    receiver.roughness = clamp(normal.w, .045, 1);
    const uint pixel = id.x + id.y * width;
    const float3 radiance = Options.w != 0 ? Reference(receiver, pixel)
                                         : InitialReservoir(receiver, pixel);
    Output[id.xy] = float4(radiance, 1);
}
