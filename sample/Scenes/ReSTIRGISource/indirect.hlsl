#define RENDERLAB_RAY_QUERY_SURFACE
#include "RaySurface.hlsli"
#include "RectAreaLight.hlsli"
#include "reservoir.hlsli"
#include "reconnection.hlsli"
#include "reprojection.hlsli"

RaytracingAccelerationStructure Scene : register(t0);
Texture2D<float> Depth : register(t1);
Texture2D<float4> NormalRoughness : register(t2);
Texture2D<float4> AlbedoMetallic : register(t3);
cbuffer Parameters : register(b4)
{
    row_major float4x4 InverseViewProjection;
    row_major float4x4 ViewProjection;
    float4 Camera, LightDirection, LightColor, Options, Mode;
    float4 AreaLights[10];
    uint SubmissionIndex;
};
#ifdef SPIRV
[[vk::image_format("rgba32f")]]
#endif
RWTexture2D<float4> Output : register(u12);
Texture2D<float4> Direct : register(t13);
RWStructuredBuffer<Reservoir> Reservoirs : register(u14);
StructuredBuffer<Reservoir> PreviousReservoirs : register(t15);
StructuredBuffer<Reservoir> SpatialReservoirs : register(t16);
StructuredBuffer<float4> PreviousView : register(t17);
Texture2D<float4> BaseOutput : register(t18);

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
bool Occluded(float3 origin, float3 direction, float distance, inout uint rayCount)
{
    if (Options.w == 5) ++rayCount;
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

float3 SecondaryLighting(MaterialSurface surface, bool unlit, float3 hitPosition,
                         float3 direction, inout uint state, inout uint rayCount)
{
    float3 radiance = unlit ? surface.baseColor : surface.emission;
    if (!unlit)
    {
        float3 toLight = SafeNormalize(LightDirection.xyz);
        if (LightColor.w > 0 && dot(surface.normalWS, toLight) > 0 &&
            !Occluded(hitPosition + surface.normalWS * .002, toLight, 10000, rayCount))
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
            if (distance <= .002 || Occluded(origin, delta / distance, distance - .001, rayCount)) continue;
            float3 diffuse, specular;
            EvaluateBRDFComponents(surface.baseColor, surface.metallic, surface.perceptualRoughness,
                surface.normalWS, -direction, sample.direction, diffuse, specular);
            radiance += diffuse * AreaLights[i * 5 + 4].rgb / sample.pdfOmega;
        }
    }
    return radiance;
}

float3 Candidate(float3 position, float3 normal, float4 normalData, float4 material,
                 inout uint state, out float4 hit, out uint4 geometry,
                 out float3 geometricNormal, out float3 secondaryRadiance, out float sourcePdf,
                 inout uint rayCount)
{
    hit = 0;
    geometry = 0;
    geometricNormal = 0;
    secondaryRadiance = 0;
    sourcePdf = 0;
    float xiX = Random(state), xiY = Random(state);
    float2 xi = float2(xiX, xiY);
    float3 direction = SampleHemisphere(normal, xi);
    RayDesc ray;
    ray.Origin = position + normal * .002; ray.Direction = direction;
    ray.TMin = .001; ray.TMax = 10000;
    if (Options.w == 5) ++rayCount;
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
    float3 radiance = SecondaryLighting(surface, unlit, hitPosition, direction, state, rayCount);
    float3 diffuse, specular;
    EvaluateBRDFComponents(material.rgb, material.a, normalData.w, normal,
        SafeNormalize(Camera.xyz - position), direction, diffuse, specular);
    float cosine = saturate(dot(normal, direction));
    secondaryRadiance = radiance;
    sourcePdf = cosine / RenderLabPi;
    return cosine > 0 ? radiance * diffuse * (RenderLabPi / cosine) : 0;
}

bool ReconnectCandidate(inout Reservoir current, Reservoir donor, float3 position, float3 normal,
                        float4 normalData, float4 material, inout uint state, out float acceptedRatio,
                        inout uint rayCount);

[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
    uint width, height; Output.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) return;
    uint pixel = id.x + id.y * width;
    Reservoir reservoir = (Reservoir)0;
    const bool historyValid = Options.z > 0 && asuint(PreviousView[4].x) + 1u == SubmissionIndex;
    float4 direct = Mode.y > 0 ? float4(0, 0, 0, 1) : Direct.Load(int3(id.xy, 0));
    float depth = Depth.Load(int3(id.xy, 0));
    float4 normalData = NormalRoughness.Load(int3(id.xy, 0));
    if (depth <= 1e-7 || normalData.w < 0)
    {
        Output[id.xy] = Options.w == 5 ? float4(direct.rgb, 0) :
                        Options.w > 1.5 ? 0 :
                        Options.w > 0 ? float4(0, historyValid, 0, 1) : direct;
        Reservoirs[pixel] = reservoir;
        return;
    }
    float2 ndc = float2((id.x + .5) * 2 / width - 1, 1 - (id.y + .5) * 2 / height);
    float4 position4 = mul(InverseViewProjection, float4(ndc, depth, 1));
    float3 position = position4.xyz / position4.w;
    if (Options.w == 4)
    {
        Output[id.xy] = float4(position, 1);
        Reservoirs[pixel] = reservoir;
        return;
    }
    uint rayCount = 0;
    float4 material = AlbedoMetallic.Load(int3(id.xy, 0));
    float3 normal = SafeNormalize(normalData.xyz);
    uint state = Hash(pixel + (uint)Options.y * 0x632be5ab);
    reservoir.receiver = float4(position, depth);
    reservoir.receiverNormal = uint4(asuint(normal), asuint(normalData.w));
    reservoir.receiverMaterial = material;
    const uint candidateCount = (uint)Mode.z;
    float3 sum = 0;
    bool reuseAccepted = false;
    [loop] for (uint i = 0; i < candidateCount; ++i)
    {
        uint seed = state;
        float4 hit;
        uint4 geometry;
        float3 geometricNormal, secondaryRadiance;
        float sourcePdf;
        float3 contribution = Candidate(position, normal, normalData, material, state, hit, geometry,
                                        geometricNormal, secondaryRadiance, sourcePdf, rayCount);
        float selectionSample = Random(state);
        if (Mode.w > 0 || Mode.x > 0) sum += contribution;
        if (Mode.w > 0) continue;
        float target = dot(max(contribution, 0), float3(.2126, .7152, .0722));
        if (ReservoirUpdate(reservoir, contribution, target, hit, geometry, seed, selectionSample))
        {
            reservoir.metadata.yzw = asuint(geometricNormal);
            reservoir.secondaryRadiance = float4(secondaryRadiance, 0);
            reservoir.weights.z = sourcePdf;
        }
    }
    reservoir.weights.y = candidateCount;
    if (historyValid)
    {
        if (Mode.x <= 0)
            ReservoirMergeSameReceiver(reservoir, PreviousReservoirs[pixel], Random(state));
        else
        {
            float4x4 oldView = float4x4(PreviousView[0], PreviousView[1], PreviousView[2], PreviousView[3]);
            int2 oldPixel;
            if (ReprojectPixel(position, oldView, uint2(width, height), oldPixel))
            {
                Reservoir donor = PreviousReservoirs[oldPixel.x + oldPixel.y * width];
                float3 sourceNormal = asfloat(donor.receiverNormal.xyz);
                float3 delta = donor.receiver.xyz - position;
                bool compatible = donor.weights.y > 0 && dot(normal, sourceNormal) > .97 &&
                                  length(delta) < .1 && abs(dot(delta, normal)) < .02 &&
                                  all(abs(material - donor.receiverMaterial) < .04) &&
                                  abs(normalData.w - asfloat(donor.receiverNormal.w)) < .04;
                if (compatible)
                {
                    bool sameView = all(PreviousView[0] == ViewProjection[0]) &&
                                    all(PreviousView[1] == ViewProjection[1]) &&
                                    all(PreviousView[2] == ViewProjection[2]) &&
                                    all(PreviousView[3] == ViewProjection[3]);
                    if (sameView && oldPixel.x == (int)id.x && oldPixel.y == (int)id.y)
                    {
                        float previousCount = reservoir.weights.y;
                        ReservoirMergeSameReceiver(reservoir, donor, Random(state));
                        reuseAccepted = reservoir.weights.y > previousCount;
                    }
                    else if (donor.weights.x > 0 && donor.contribution.w > 0 && donor.weights.z > 0)
                    {
                        float ratio;
                        reuseAccepted = ReconnectCandidate(reservoir, donor, position, normal, normalData,
                                                           material, state, ratio, rayCount);
                    }
                }
            }
        }
    }
    // Keep the reservoir for future reuse, but avoid its extra variance without accepted history.
    float3 indirect = (Mode.w > 0 || (Mode.x > 0 && !reuseAccepted)) ? sum / candidateCount :
                      ReservoirEstimate(reservoir, (uint)reservoir.weights.y);
    if (Options.w == 5)
    {
        reservoir.secondaryRadiance.w = (float)rayCount;
        Output[id.xy] = float4(direct.rgb + indirect, (float)rayCount);
    }
    Reservoirs[pixel] = reservoir;
    if (Options.w == 5) return;
    if (Options.w > 1.5)
        Output[id.xy] = reservoir.contribution.w > 0
            ? float4(length(asfloat(reservoir.metadata.yzw)), reservoir.weights.z,
                     dot(reservoir.secondaryRadiance.xyz, float3(.2126, .7152, .0722)), 1)
            : 0;
    else
        Output[id.xy] = Options.w > 0 ? float4(reservoir.weights.y, historyValid, 0, 1)
                                     : direct + float4(indirect, 0);
}

bool ReconnectCandidate(inout Reservoir current, Reservoir donor, float3 position, float3 normal,
                        float4 normalData, float4 material, inout uint state, out float acceptedRatio,
                        inout uint rayCount)
{
    acceptedRatio = 0;
    float3 sourceNormal = asfloat(donor.receiverNormal.xyz);
            float3 origin = position + normal * .002;
            float3 delta = donor.hit.xyz - origin;
            float distance = length(delta);
            float3 direction = delta / max(distance, 1e-8);
            float destinationPdf = saturate(dot(normal, direction)) / RenderLabPi;
            float ratio = ReconnectionDensityRatio(donor.receiver.xyz + sourceNormal * .002,
                origin, donor.hit.xyz, asfloat(donor.metadata.yzw), donor.weights.z, destinationPdf);
            if (distance > .004 && ratio >= .1 && ratio <= 10)
            {
                RayDesc ray;
                ray.Origin = origin; ray.Direction = direction; ray.TMin = .001; ray.TMax = distance + .005;
                if (Options.w == 5) ++rayCount;
                RayQuery<RAY_FLAG_NONE> query;
                query.TraceRayInline(Scene, RAY_FLAG_NONE, 2, ray);
                while (query.Proceed()) {}
                bool visible = query.CommittedStatus() == COMMITTED_TRIANGLE_HIT &&
                               query.CommittedInstanceID() == donor.geometry.x &&
                               query.CommittedPrimitiveIndex() == donor.geometry.y &&
                               abs(query.CommittedRayT() - distance) < .005;
                [loop] for (uint i = 0; i < min((uint)Options.x, 2u) && visible; ++i)
                {
                    float lightDistance;
                    if (IntersectRectEmitter(Light(i), origin, direction, ray.TMin,
                                             distance - .001, lightDistance)) visible = false;
                }
                if (visible)
                {
                    bool unlit;
                    MaterialSurface surface = EvaluateRaySurfaceData(donor.geometry.x, donor.geometry.y,
                        asfloat(donor.geometry.zw), query.CommittedWorldToObject3x4(),
                        query.CommittedObjectToWorld3x4(), direction, unlit);
                    uint replay = donor.metadata.x;
                    float ignoredX = Random(replay), ignoredY = Random(replay);
                    float3 radiance = SecondaryLighting(surface, unlit, donor.hit.xyz, direction, replay, rayCount);
                    float3 diffuse, specular;
                    EvaluateBRDFComponents(material.rgb, material.a, normalData.w, normal,
                        SafeNormalize(Camera.xyz - position), direction, diffuse, specular);
                    float cosine = saturate(dot(normal, direction));
                    float3 contribution = cosine > 0 ? radiance * diffuse * (RenderLabPi / cosine) : 0;
                    float target = dot(max(contribution, 0), float3(.2126, .7152, .0722));
                    // Limit reconnected history to reduce variance from highly correlated samples.
                    float donorCount = min(donor.weights.y, 16);
                    float donorWeight = donor.weights.x * (donorCount / donor.weights.y) *
                                        (target / donor.contribution.w) * ratio;
                    float total = current.weights.x + donorWeight;
                    if (all(isfinite(contribution)) && target > 0 && isfinite(donorWeight) &&
                        donorWeight > 0 && isfinite(total))
                    {
                        if (Random(state) * total < donorWeight)
                        {
                            current.hit = donor.hit;
                            current.geometry = donor.geometry;
                            current.metadata = donor.metadata;
                            current.secondaryRadiance = float4(radiance, 0);
                            current.contribution = float4(contribution, target);
                            current.weights.z = destinationPdf;
                        }
                        current.weights.x = total;
                        current.weights.y += donorCount;
                        acceptedRatio = ratio;
                        return true;
                    }
                }
            }

    return false;
}

[numthreads(8, 8, 1)]
void SpatialMain(uint3 id : SV_DispatchThreadID)
{
    uint width, height; Output.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) return;
    uint pixel = id.x + id.y * width;
    Reservoir current = SpatialReservoirs[pixel];
    float4 direct = Mode.y > 0 ? float4(0, 0, 0, 1) : Direct.Load(int3(id.xy, 0));
    float depth = Depth.Load(int3(id.xy, 0));
    float4 normalData = NormalRoughness.Load(int3(id.xy, 0));
    if (depth <= 1e-7 || normalData.w < 0)
    {
        Output[id.xy] = Options.w == 5 ? float4(direct.rgb, 0) : Options.w > 2.5 ? 0 : direct;
        return;
    }
    uint rayCount = Options.w == 5 ? (uint)current.secondaryRadiance.w : 0;
    float3 position = current.receiver.xyz;
    float3 normal = SafeNormalize(normalData.xyz);
    float4 material = AlbedoMetallic.Load(int3(id.xy, 0));
    uint state = Hash(pixel ^ ((uint)Options.y * 0x9e3779b9) ^ 0xa511e9b3);
    bool accepted = false;
    float acceptedRatio = 0;
    const int2 offsets[4] = {int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1)};
    int2 neighborPixel = int2(id.xy) + offsets[min((uint)(Random(state) * 4), 3u)];
    if (all(neighborPixel >= 0) && neighborPixel.x < (int)width && neighborPixel.y < (int)height)
    {
        Reservoir donor = SpatialReservoirs[neighborPixel.x + neighborPixel.y * width];
        float4 neighborMaterial = AlbedoMetallic.Load(int3(neighborPixel, 0));
        float4 neighborNormal = NormalRoughness.Load(int3(neighborPixel, 0));
        float3 sourceNormal = asfloat(donor.receiverNormal.xyz);
        bool similar = donor.weights.x > 0 && donor.weights.y > 0 && donor.contribution.w > 0 &&
                       donor.weights.z > 0 && dot(normal, sourceNormal) > .9 &&
                       abs(dot(donor.receiver.xyz - position, normal)) < .05 &&
                       length(donor.receiver.xyz - position) < 1 &&
                       all(abs(material - neighborMaterial) < .15) &&
                       abs(normalData.w - neighborNormal.w) < .15;
        if (similar)
            accepted = ReconnectCandidate(current, donor, position, normal, normalData, material,
                                          state, acceptedRatio, rayCount);
    }
    float3 indirect = ReservoirEstimate(current, (uint)current.weights.y);
    // Preserve the motion fallback when no spatial sample was accepted.
    bool useBase = !accepted && Mode.x > 0 && (Options.w == 0 || Options.w == 5);
    float3 color = useBase ? BaseOutput.Load(int3(id.xy, 0)).rgb : direct.rgb + indirect;
    Output[id.xy] = Options.w == 5 ? float4(color, (float)rayCount) :
                    Options.w > 2.5 ? float4(accepted ? 1 : 0, acceptedRatio, 0, 1) :
                    float4(color, direct.a);
}
