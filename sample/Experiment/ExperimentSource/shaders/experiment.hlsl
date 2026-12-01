Texture2D<float4> AlbedoMetallic : register(t0);
RWTexture2D<float4> Output : register(u1);
Texture2D<float4> Previous : register(t3);
cbuffer ExperimentParameters : register(b2)
{
    float Blue;
    float HasHistory;
    float2 Padding;
};

[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
    uint width, height;
    Output.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) return;
    float3 albedo = AlbedoMetallic.Load(int3(id.xy, 0)).rgb;
    float3 current = albedo * 0.5 + float3(0, 0, Blue * 0.2);
    // A visible temporal signal makes the history lifecycle easy to inspect.
    if (HasHistory > 0)
        current = lerp(current + float3(0.1, 0, 0), Previous.Load(int3(id.xy, 0)).rgb, 0.5);
    Output[id.xy] = float4(current, 1);
}
