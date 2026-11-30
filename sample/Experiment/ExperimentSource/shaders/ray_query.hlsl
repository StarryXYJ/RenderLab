RaytracingAccelerationStructure Scene : register(t0);
Texture2D<float> CameraDepth : register(t1);
Texture2D<float4> NormalRoughness : register(t2);
cbuffer RayParameters : register(b3)
{
    row_major float4x4 InverseViewProjection;
    float4 DirectionToLight;
    float4 ShadowOptions;
};
#ifdef SPIRV
[[vk::image_format("rgba32f")]]
#endif
RWTexture2D<float4> Output : register(u4);

[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
    uint width, height;
    Output.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) return;
    float depth = CameraDepth.Load(int3(id.xy, 0));
    if (depth <= 1e-7)
    {
        Output[id.xy] = float4(0, 0, 0, 1);
        return;
    }
    float2 ndc = float2((id.x + 0.5) * 2 / width - 1, 1 - (id.y + 0.5) * 2 / height);
    float4 world = mul(InverseViewProjection, float4(ndc, depth, 1));
    float3 normal = normalize(NormalRoughness.Load(int3(id.xy, 0)).xyz);
    RayDesc ray;
    ray.Origin = world.xyz / world.w + normal * 0.002;
    ray.Direction = normalize(DirectionToLight.xyz);
    ray.TMin = 0.001;
    ray.TMax = 10000;
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;
    query.TraceRayInline(Scene, RAY_FLAG_NONE, 0x01, ray);
    while (query.Proceed()) {}
    bool hit = query.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
    Output[id.xy] = hit ? float4(1, 0, 0, 1) : float4(0, 1, 0, 1);
}
