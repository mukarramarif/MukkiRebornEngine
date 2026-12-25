// Shared Cook-Torrance BRDF used by the analytic lighting pass and the ray traced hit shading.
// Kept in one place so direct lighting and indirect bounces stay consistent.
static const float kBrdfPi = 3.14159265359;

float3 BrdfFresnelSchlick(float cosTheta, float3 f0)
{
    return f0 + (1.0 - f0) * pow(saturate(1.0 - cosTheta), 5.0);
}

float BrdfDistributionGgx(float nDotH, float roughness)
{
    const float a = roughness * roughness;
    const float a2 = a * a;
    const float denominator = nDotH * nDotH * (a2 - 1.0) + 1.0;
    return a2 / max(kBrdfPi * denominator * denominator, 1e-6);
}

float BrdfGeometrySchlickGgx(float nDotX, float roughness)
{
    const float r = roughness + 1.0;
    const float k = (r * r) / 8.0;
    return nDotX / max(nDotX * (1.0 - k) + k, 1e-4);
}

// Returns the outgoing radiance for `radiance` arriving from `lightDirection`.
float3 EvaluateCookTorrance(
    float3 albedo,
    float3 f0,
    float metalness,
    float roughness,
    float3 normal,
    float3 viewDirection,
    float3 lightDirection,
    float3 radiance)
{
    const float nDotL = dot(normal, lightDirection);
    if (nDotL <= 0.0)
    {
        return 0.0;
    }

    // viewDirection and lightDirection cancel in the retroreflection configuration; normalizing
    // the zero vector would inject NaNs into the traced signal (probes accumulate every ray).
    const float3 halfSum = viewDirection + lightDirection;
    const float halfSumLengthSquared = dot(halfSum, halfSum);
    const float3 halfVector =
        halfSumLengthSquared > 1e-8 ? halfSum * rsqrt(halfSumLengthSquared) : normal;
    const float nDotV = max(dot(normal, viewDirection), 1e-4);
    const float nDotH = max(dot(normal, halfVector), 0.0);
    const float vDotH = max(dot(viewDirection, halfVector), 0.0);

    const float3 fresnel = BrdfFresnelSchlick(vDotH, f0);
    const float distribution = BrdfDistributionGgx(nDotH, roughness);
    const float geometry =
        BrdfGeometrySchlickGgx(nDotV, roughness) * BrdfGeometrySchlickGgx(nDotL, roughness);
    const float3 specular = (distribution * geometry * fresnel) / max(4.0 * nDotV * nDotL, 1e-4);

    const float3 diffuseWeight = (1.0 - fresnel) * (1.0 - metalness);
    return (diffuseWeight * albedo / kBrdfPi + specular) * radiance * nDotL;
}

// KHR_materials_clearcoat: a dielectric coat (IOR 1.5, F0 = 0.04) layered over the base BRDF
// with its own GGX roughness. `baseAttenuation` receives the surviving fraction of the base
// layer (1 - factor * F_coat) so the coat energy is moved rather than duplicated. `nDotL` is the
// light cosine already computed by the caller.
float3 EvaluateClearcoat(
    float clearcoatFactor,
    float clearcoatRoughness,
    float3 normal,
    float3 viewDirection,
    float3 lightDirection,
    float3 radiance,
    float nDotL,
    out float baseAttenuation)
{
    baseAttenuation = 1.0;
    if (clearcoatFactor <= 1e-4 || nDotL <= 0.0)
    {
        return 0.0;
    }

    // Guard the degenerate retroreflection configuration (see EvaluateCookTorrance).
    const float3 halfSum = viewDirection + lightDirection;
    const float halfSumLengthSquared = dot(halfSum, halfSum);
    const float3 halfVector =
        halfSumLengthSquared > 1e-8 ? halfSum * rsqrt(halfSumLengthSquared) : normal;
    const float nDotV = max(dot(normal, viewDirection), 1e-4);
    const float nDotH = max(dot(normal, halfVector), 0.0);
    const float vDotH = max(dot(viewDirection, halfVector), 0.0);
    const float coatRoughness = clamp(clearcoatRoughness, 0.04, 1.0);

    const float fresnel = pow(saturate(1.0 - vDotH), 5.0);
    const float3 coatF = float3(0.04, 0.04, 0.04) + (1.0 - 0.04) * fresnel;
    const float distribution = BrdfDistributionGgx(nDotH, coatRoughness);
    const float geometry =
        BrdfGeometrySchlickGgx(nDotV, coatRoughness) * BrdfGeometrySchlickGgx(nDotL, coatRoughness);
    const float3 specular = (distribution * geometry * coatF) / max(4.0 * nDotV * nDotL, 1e-4);
    baseAttenuation = 1.0 - clearcoatFactor * fresnel;
    return clearcoatFactor * specular * radiance * nDotL;
}

// KHR_materials_diffuse_transmission: the transmitted part of the diffuse lobe is a BTDF that
// carries light from the hemisphere behind the (infinitely thin) surface. Returns the outgoing
// diffuse-transmission radiance for a light with the given raw cosine; the caller scales the
// diffuse BRDF albedo by (1 - factor) so the energy is only moved, not duplicated.
float3 SubsurfaceTransmissionRadiance(
    float3 subsurfaceColor,
    float factor,
    float metalness,
    float rawNdotL,
    float3 radiance)
{
    return subsurfaceColor * (factor / kBrdfPi) * (1.0 - metalness) * saturate(-rawNdotL) *
           radiance;
}
