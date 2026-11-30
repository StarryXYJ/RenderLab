#include "reservoir.hlsli"
#include "reconnection.hlsli"
#include "reprojection.hlsli"
RWStructuredBuffer<float4> Results : register(u0);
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
[numthreads(64, 1, 1)]
void CSMain(uint3 id : SV_DispatchThreadID)
{
    Reservoir reservoir = (Reservoir)0;
    if (id.x == 65527)
    {
        float4x4 matrix = float4x4(1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1);
        int2 pixel;
        bool valid = ReprojectPixel(float3(0, 0, .5), matrix, uint2(100, 50), pixel);
        int2 invalidPixel;
        bool invalid = ReprojectPixel(float3(2, 0, .5), matrix, uint2(100, 50), invalidPixel);
        Results[id.x] = float4(pixel, valid ? 1 : 0, invalid ? 1 : 0);
        return;
    }
    if (id.x == 65528)
    {
        float3 source = float3(0, 0, 0), destination = float3(0, 0, 1);
        float3 secondary = float3(0, 0, 2), normal = float3(0, 0, 1);
        Results[id.x] = float4(ReconnectionDensityRatio(source, destination, secondary, normal, .5, .5),
                               ReconnectionDensityRatio(source, secondary, secondary, normal, .5, .5),
                               ReconnectionDensityRatio(source, destination, secondary, normal, 0, .5), 0);
        return;
    }
    if (id.x >= 65529 && id.x <= 65531)
    {
        ReservoirUpdate(reservoir, float3(1, 0, 0), 1, 0, 0, 1, 0);
        reservoir.weights.y = 4;
        Reservoir previous = (Reservoir)0;
        if (id.x != 65530)
            ReservoirUpdate(previous, float3(0, 1, 0), id.x == 65529 ? 500 : 2, 0, 0, 2, 0);
        previous.weights.y = id.x == 65529 ? 1000 : 8;
        ReservoirMergeSameReceiver(reservoir, previous, 0);
        float3 estimate = ReservoirEstimate(reservoir, (uint)reservoir.weights.y);
        Results[id.x] = float4(id.x == 65530 ? estimate.x : estimate.y,
                               reservoir.weights.y, reservoir.weights.x, reservoir.metadata.x);
        return;
    }
    if (id.x == 65532)
    {
        ReservoirUpdate(reservoir, float3(1, 0, 0), 1e-35, 0, 0, 3, 0);
        Results[id.x] = float4(ReservoirEstimate(reservoir, 1).x, reservoir.metadata.x, 0, 0);
        return;
    }
    if (id.x == 65533)
    {
        ReservoirUpdate(reservoir, float3(1, 0, 0), 0, 0, 0, 9, .5);
        Results[id.x] = float4(ReservoirEstimate(reservoir, 1), reservoir.weights.x);
        return;
    }
    if (id.x == 65534)
    {
        ReservoirUpdate(reservoir, float3(1, 0, 0), 3e38, 0, 0, 4, 0);
        ReservoirUpdate(reservoir, float3(0, 1, 0), 3e38, 0, 0, 5, 0);
        Results[id.x] = float4(ReservoirEstimate(reservoir, 1).x,
                               reservoir.metadata.x, reservoir.weights.x, 0);
        return;
    }
    if (id.x == 65535)
    {
        ReservoirUpdate(reservoir, float3(asfloat(0x7f800000), 0, 0), 1, 0, 0, 9, 0);
        Results[id.x] = float4(ReservoirEstimate(reservoir, 1), reservoir.weights.x);
        return;
    }
    uint state = Hash(id.x + 1);
    ReservoirUpdate(reservoir, float3(1, 0, 0), 1, 0, 0, 0, Random(state));
    ReservoirUpdate(reservoir, float3(0, 1, 0), 2, 0, 0, 1, Random(state));
    ReservoirUpdate(reservoir, float3(0, 0, 1), 7, 0, 0, 2, Random(state));
    Results[id.x] = float4(ReservoirEstimate(reservoir, 3), reservoir.metadata.x);
}
