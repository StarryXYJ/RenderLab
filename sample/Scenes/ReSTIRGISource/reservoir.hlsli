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
    float4 secondaryRadiance;
    uint4 receiverNormal;
    float4 receiverMaterial;
};

// contribution already includes the proposal PDF; target is a positive scalar proxy.
bool ReservoirUpdate(inout Reservoir reservoir, float3 contribution, float target,
                     float4 hit, uint4 geometry, uint seed, float random)
{
    if (!all(isfinite(contribution)) || !(target > 0) || !isfinite(target)) return false;
    float total = reservoir.weights.x + target;
    if (!isfinite(total)) return false;
    reservoir.weights.x = total;
    if (random * total < target)
    {
        reservoir.hit = hit;
        reservoir.geometry = geometry;
        reservoir.contribution = float4(contribution, target);
        reservoir.metadata.x = seed;
        return true;
    }
    return false;
}

float3 ReservoirEstimate(Reservoir reservoir, uint candidateCount)
{
    if (!(reservoir.contribution.w > 0) || candidateCount == 0) return 0;
    float total = reservoir.weights.x, target = reservoir.contribution.w;
    if (total > 1e20) { total *= 1e-20; target *= 1e-20; }
    else if (total < 1e-20) { total *= 1e20; target *= 1e20; }
    return reservoir.contribution.xyz * ((total / target) / candidateCount);
}

// The caller must ensure both reservoirs describe the same receiver and scene.
void ReservoirMergeSameReceiver(inout Reservoir current, Reservoir previous, float random)
{
    float previousCount = previous.weights.y;
    if (!(previousCount > 0) || !isfinite(previousCount) ||
        !(previous.weights.x >= 0) || !isfinite(previous.weights.x)) return;
    float cappedCount = min(previousCount, 64);
    float previousWeight = previous.weights.x * (cappedCount / previousCount);
    if (previousWeight > 0 && (!(previous.contribution.w > 0) ||
        !isfinite(previous.contribution.w) || !all(isfinite(previous.contribution.xyz)))) return;
    float total = current.weights.x + previousWeight;
    if (!isfinite(total)) return;
    if (previousWeight > 0 && previous.contribution.w > 0 &&
        random * total < previousWeight)
    {
        current.hit = previous.hit;
        current.geometry = previous.geometry;
        current.contribution = previous.contribution;
        current.metadata = previous.metadata;
        current.secondaryRadiance = previous.secondaryRadiance;
        current.weights.z = previous.weights.z;
    }
    current.weights.x = total;
    current.weights.y += cappedCount;
}
#endif
