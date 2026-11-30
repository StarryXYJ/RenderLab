Texture2D<float4> AlbedoMetallic : register(t0);
RWTexture2D<float4> Output : register(u1);
cbuffer ExperimentParameters : register(b2)
{
    float Blue;
    float3 Padding;
};

[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
    uint width, height;
    Output.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) return;
    float3 albedo = AlbedoMetallic.Load(int3(id.xy, 0)).rgb;
    Output[id.xy] = float4(albedo * 0.5 + float3(0, 0, Blue * 0.2), 1);
}
