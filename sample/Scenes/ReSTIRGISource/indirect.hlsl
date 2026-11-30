#define RENDERLAB_RAY_QUERY_SURFACE
#include "RaySurface.hlsli"
#include "RectAreaLight.hlsli"
#include "reservoir.hlsli"

RaytracingAccelerationStructure Scene : register(t0);
Texture2D<float> Depth : register(t1);
Texture2D<float4> NormalRoughness : register(t2);
Texture2D<float4> AlbedoMetallic : register(t3);
cbuffer Parameters : register(b4)
{
    row_major float4x4 InverseViewProjection;
    float4 Camera, LightDirection, LightColor, Options;
    float4 AreaLights[10];
};
#ifdef SPIRV
[[vk::image_format("rgba32f")]]
#endif
RWTexture2D<float4> Output : register(u12);
Texture2D<float4> Direct : register(t13);
RWStructuredBuffer<Reservoir> Reservoirs : register(u14);
StructuredBuffer<Reservoir> PreviousReservoirs : register(t15);

uint Hash(uint x)
{
    x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16;
    return x;
}
float Random(inout uint state)
{
    state = Hash(state + 0x9e3779b9);
    return (state >> 8) * (1.0 / 16777216.0);
}
RectEmitter Light(uint index)
{
    RectEmitter light;
    light.center = AreaLights[index * 5].xyz;
    light.area = AreaLights[index * 5].w;
    light.edgeU = AreaLights[index * 5 + 1].xyz;
    light.edgeV = AreaLights[index * 5 + 2].xyz;
    light.normal = AreaLights[index * 5 + 3].xyz;
    return light;
}
bool Occluded(float3 origin, float3 direction, float distance)
{
    RayDesc ray;
    ray.Origin = origin; ray.Direction = direction; ray.TMin = .001; ray.TMax = distance;
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;
    query.TraceRayInline(Scene, RAY_FLAG_NONE, 1, ray);
    while (query.Proceed()) {}
    if (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT) return true;
    [loop] for (uint i = 0; i < min((uint)Options.x, 2u); ++i)
    {
        float hitDistance;
        if (IntersectRectEmitter(Light(i), origin, direction, ray.TMin, distance, hitDistance))
            return true;
    }
    return false;
}
float3 SampleHemisphere(float3 normal, float2 xi)
{
    float radius = sqrt(xi.x), phi = 2 * RenderLabPi * xi.y;
    float3 tangent = SafeNormalize(cross(abs(normal.z) < .999 ? float3(0, 0, 1) : float3(0, 1, 0), normal));
    float3 bitangent = cross(normal, tangent);
    return SafeNormalize(tangent * (radius * cos(phi)) + bitangent * (radius * sin(phi)) +
                         normal * sqrt(max(0, 1 - xi.x)));
}

float3 Candidate(float3 position, float3 normal, float4 normalData, float4 material,
                 inout uint state, out float4 hit, out uint4 geometry,
                 out float3 geometricNormal, out float3 secondaryRadiance, out float sourcePdf)
{
    hit = 0;
    geometry = 0;
    geometricNormal = 0;
    secondaryRadiance = 0;
    sourcePdf = 0;
    float2 xi = float2(Random(state), Random(state));
    float3 direction = SampleHemisphere(normal, xi);
    RayDesc ray;
    ray.Origin = position + normal * .002; ray.Direction = direction;
    ray.TMin = .001; ray.TMax = 10000;
    RayQuery<RAY_FLAG_NONE> query;
    query.TraceRayInline(Scene, RAY_FLAG_NONE, 2, ray);
    while (query.Proceed()) {}
    if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT) return 0;
    float hitDistance = query.CommittedRayT();
    [loop] for (uint i = 0; i < min((uint)Options.x, 2u); ++i)
    {
        float lightDistance;
        if (IntersectRectEmitter(Light(i), ray.Origin, direction, ray.TMin, hitDistance, lightDistance))
        return 0;
    }
    float3 hitPosition = ray.Origin + direction * hitDistance;
    hit = float4(hitPosition, hitDistance);
    geometry = uint4(query.CommittedInstanceID(), query.CommittedPrimitiveIndex(),
                     asuint(query.CommittedTriangleBarycentrics()));
    RayInstanceData hitInstance = RayInstances[geometry.x];
    RayMeshData hitMesh = RayMeshes[hitInstance.mesh];
    uint first = hitMesh.indexOffset + geometry.y * 3;
    uint3 vertices = uint3(RayIndices[first], RayIndices[first + 1], RayIndices[first + 2]) +
                     hitMesh.vertexOffset;
    float3 p0 = RayVertices[vertices.x].positionNormalX.xyz;
    float3 p1 = RayVertices[vertices.y].positionNormalX.xyz;
    float3 p2 = RayVertices[vertices.z].positionNormalX.xyz;
    float3x4 objectToWorld = query.CommittedObjectToWorld3x4();
    geometricNormal = SafeNormalize(cross(mul(objectToWorld, float4(p1 - p0, 0)),
                                          mul(objectToWorld, float4(p2 - p0, 0))));
    bool unlit;
    MaterialSurface surface = EvaluateRaySurfaceData(query.CommittedInstanceID(),
        query.CommittedPrimitiveIndex(), query.CommittedTriangleBarycentrics(),
        query.CommittedWorldToObject3x4(), query.CommittedObjectToWorld3x4(), direction, unlit);
    float3 radiance = unlit ? surface.baseColor : surface.emission;
    if (!unlit)
    {
        float3 toLight = SafeNormalize(LightDirection.xyz);
        if (LightColor.w > 0 && dot(surface.normalWS, toLight) > 0 &&
            !Occluded(hitPosition + surface.normalWS * .002, toLight, 10000))
        {
            float3 diffuse, specular;
            EvaluateBRDFComponents(surface.baseColor, surface.metallic, surface.perceptualRoughness,
                surface.normalWS, -direction, toLight, diffuse, specular);
            radiance += diffuse * LightColor.rgb * LightColor.w;
        }
        [loop] for (uint i = 0; i < min((uint)Options.x, 2u); ++i)
        {
            RectEmitter light = Light(i);
            RectEmitterSample sample = SampleRectEmitter(light, hitPosition,
                                                         float2(Random(state), Random(state)), 1);
            if (sample.pdfOmega <= 0 || dot(surface.normalWS, sample.direction) <= 0) continue;
            float3 origin = hitPosition + surface.normalWS * .002;
            float3 delta = sample.position - origin;
            float distance = length(delta);
            if (distance <= .002 || Occluded(origin, delta / distance, distance - .001)) continue;
            float3 diffuse, specular;
            EvaluateBRDFComponents(surface.baseColor, surface.metallic, surface.perceptualRoughness,
                surface.normalWS, -direction, sample.direction, diffuse, specular);
            radiance += diffuse * AreaLights[i * 5 + 4].rgb / sample.pdfOmega;
        }
    }
    float3 diffuse, specular;
    EvaluateBRDFComponents(material.rgb, material.a, normalData.w, normal,
        SafeNormalize(Camera.xyz - position), direction, diffuse, specular);
    float cosine = saturate(dot(normal, direction));
    secondaryRadiance = radiance;
    sourcePdf = cosine / RenderLabPi;
    return cosine > 0 ? radiance * diffuse * (RenderLabPi / cosine) : 0;
}

[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
    uint width, height; Output.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) return;
    uint pixel = id.x + id.y * width;
    Reservoir reservoir = (Reservoir)0;
    float4 direct = Direct.Load(int3(id.xy, 0));
    float depth = Depth.Load(int3(id.xy, 0));
    if (depth <= 1e-7)
    {
        Output[id.xy] = Options.w > 1.5 ? 0 :
                        Options.w > 0 ? float4(0, Options.z, 0, 1) : direct;
        Reservoirs[pixel] = reservoir;
        return;
    }
    float2 ndc = float2((id.x + .5) * 2 / width - 1, 1 - (id.y + .5) * 2 / height);
    float4 position4 = mul(InverseViewProjection, float4(ndc, depth, 1));
    float3 position = position4.xyz / position4.w;
    float4 normalData = NormalRoughness.Load(int3(id.xy, 0));
    float4 material = AlbedoMetallic.Load(int3(id.xy, 0));
    float3 normal = SafeNormalize(normalData.xyz);
    uint state = Hash(pixel + (uint)Options.y * 0x632be5ab);
    reservoir.receiver = float4(position, depth);
    reservoir.receiverNormal = uint4(asuint(normal), 0);
    const uint candidateCount = 4;
    [loop] for (uint i = 0; i < candidateCount; ++i)
    {
        uint seed = state;
        float4 hit;
        uint4 geometry;
        float3 geometricNormal, secondaryRadiance;
        float sourcePdf;
        float3 contribution = Candidate(position, normal, normalData, material, state, hit, geometry,
                                        geometricNormal, secondaryRadiance, sourcePdf);
        float target = dot(max(contribution, 0), float3(.2126, .7152, .0722));
        if (ReservoirUpdate(reservoir, contribution, target, hit, geometry, seed, Random(state)))
        {
            reservoir.metadata.yzw = asuint(geometricNormal);
            reservoir.secondaryRadiance = float4(secondaryRadiance, 0);
            reservoir.weights.z = sourcePdf;
        }
    }
    reservoir.weights.y = candidateCount;
    if (Options.z > 0)
        ReservoirMergeSameReceiver(reservoir, PreviousReservoirs[pixel], Random(state));
    float3 indirect = ReservoirEstimate(reservoir, (uint)reservoir.weights.y);
    Reservoirs[pixel] = reservoir;
    if (Options.w > 1.5)
        Output[id.xy] = reservoir.contribution.w > 0
            ? float4(length(asfloat(reservoir.metadata.yzw)), reservoir.weights.z,
                     dot(reservoir.secondaryRadiance.xyz, float3(.2126, .7152, .0722)), 1)
            : 0;
    else
        Output[id.xy] = Options.w > 0 ? float4(reservoir.weights.y, Options.z, 0, 1)
                                     : direct + float4(indirect, 0);
}
