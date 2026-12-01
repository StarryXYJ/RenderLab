#ifndef RENDERLAB_RESTIR_RECONNECTION_INCLUDED
#define RENDERLAB_RESTIR_RECONNECTION_INCLUDED

// Ratio of destination to source area densities for the same secondary vertex.
// pdf values are directional densities at each primary surface; the normal is geometric.
float ReconnectionDensityRatio(float3 source, float3 destination, float3 secondary,
                               float3 geometricNormal, float sourcePdf, float destinationPdf)
{
    float3 sourceDelta = secondary - source;
    float3 destinationDelta = secondary - destination;
    float sourceDistance2 = dot(sourceDelta, sourceDelta);
    float destinationDistance2 = dot(destinationDelta, destinationDelta);
    if (!(sourceDistance2 > 1e-8) || !(destinationDistance2 > 1e-8) ||
        !(sourcePdf > 0) || !(destinationPdf > 0)) return 0;
    float sourceCosine = abs(dot(geometricNormal, -sourceDelta * rsqrt(sourceDistance2)));
    float destinationCosine = abs(dot(geometricNormal, -destinationDelta * rsqrt(destinationDistance2)));
    if (!(sourceCosine > 1e-6) || !(destinationCosine > 1e-6)) return 0;
    float sourceDensity = sourcePdf * sourceCosine / sourceDistance2;
    float destinationDensity = destinationPdf * destinationCosine / destinationDistance2;
    if (!(sourceDensity > 0) || !isfinite(sourceDensity) || !isfinite(destinationDensity)) return 0;
    float ratio = destinationDensity / sourceDensity;
    return isfinite(ratio) && ratio > 0 ? ratio : 0;
}
#endif
