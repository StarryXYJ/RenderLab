Texture2D<float4> Source : register(t0);
Texture2D<float4> Base : register(t1);
Texture2D<float4> Previous : register(t2);
cbuffer Parameters : register(b3)
{
    row_major float4x4 ViewProjection;
    uint4 Flags;
};
StructuredBuffer<float4> PreviousView : register(t4);
#ifdef SPIRV
[[vk::image_format("rgba32f")]]
#endif
RWTexture2D<float4> Output : register(u5);
#ifdef SPIRV
[[vk::image_format("rgba32f")]]
#endif
RWTexture2D<float4> Current : register(u6);

[numthreads(8, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
    uint width, height;
    Output.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) return;
    float4 source = Source.Load(int3(id.xy, 0));
    float3 base = Flags.z != 0 ? Base.Load(int3(id.xy, 0)).rgb : 0;
    float3 sample = source.rgb - base;
    bool valid = Flags.x != 0 && asuint(PreviousView[4].y) + 1u == Flags.y &&
                 all(PreviousView[0] == ViewProjection[0]) &&
                 all(PreviousView[1] == ViewProjection[1]) &&
                 all(PreviousView[2] == ViewProjection[2]) &&
                 all(PreviousView[3] == ViewProjection[3]);
    float4 previous = valid ? Previous.Load(int3(id.xy, 0)) : 0;
    float count = min(previous.a + 1, 16777216.0);
    float3 average = previous.rgb + (sample - previous.rgb) / count;
    Current[id.xy] = float4(average, count);
    Output[id.xy] = float4(base + average, source.a);
}
