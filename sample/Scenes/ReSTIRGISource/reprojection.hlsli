#ifndef RENDERLAB_RESTIR_REPROJECTION_INCLUDED
#define RENDERLAB_RESTIR_REPROJECTION_INCLUDED

// Project a world-space point into a previous viewport using the engine's clip convention.
bool ReprojectPixel(float3 world, row_major float4x4 previousViewProjection, uint2 size,
                    out int2 pixel)
{
    pixel = 0;
    float4 clip = mul(previousViewProjection, float4(world, 1));
    if (!all(isfinite(clip)) || clip.w <= 1e-7 || clip.z <= 0 || clip.z > clip.w ||
        any(size == 0)) return false;
    float2 uv = float2(clip.x / clip.w * .5 + .5, .5 - clip.y / clip.w * .5);
    if (any(uv < 0) || any(uv >= 1)) return false;
    pixel = int2(floor(uv * size));
    return true;
}
#endif
