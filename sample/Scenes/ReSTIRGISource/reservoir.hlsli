#ifndef RENDERLAB_RESTIR_RESERVOIR_INCLUDED
#define RENDERLAB_RESTIR_RESERVOIR_INCLUDED
struct Reservoir
{
    float4 receiver;
    float4 hit;
    float4 contribution;
    float4 weights;
    uint4 geometry;
    uint4 metadata;
};

// contribution already includes the proposal PDF; target is a positive scalar proxy.
void ReservoirUpdate(inout Reservoir reservoir, float3 contribution, float target,
                     float4 hit, uint4 geometry, uint seed, float random)
{
    if (!all(isfinite(contribution)) || !(target > 0) || !isfinite(target)) return;
    float total = reservoir.weights.x + target;
    if (!isfinite(total)) return;
    reservoir.weights.x = total;
    if (random * total < target)
    {
        reservoir.hit = hit;
        reservoir.geometry = geometry;
        reservoir.contribution = float4(contribution, target);
        reservoir.metadata.x = seed;
    }
}

float3 ReservoirEstimate(Reservoir reservoir, uint candidateCount)
{
    if (!(reservoir.contribution.w > 0) || candidateCount == 0) return 0;
    float total = reservoir.weights.x, target = reservoir.contribution.w;
    if (total > 1e20) { total *= 1e-20; target *= 1e-20; }
    else if (total < 1e-20) { total *= 1e20; target *= 1e20; }
    return reservoir.contribution.xyz * ((total / target) / candidateCount);
}
#endif
