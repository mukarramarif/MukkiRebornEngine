// Shared water surface math. Include this before declaring the water pass bindings. The wave
// function mirrors `Renderer/Water/WaterSurface.cpp` so the surface shading and the CPU tests stay
// in sync.

// Matches mukki::WaterUniform in Renderer/Water/WaterSettings.h.
struct WaterUniform
{
    float4 levelBounds;        // x: level (m), y/z: footprint min (xz), w: active flag
    float4 footprintMax;       // x/y: footprint max (xz), z/w: unused
    float4 absorption;         // rgb: absorption colour (per metre), a: scattering density
    float4 scattering;         // rgb: scattering colour, a: unused
    float4 waves;              // x: wind direction radians, y: scale, z: amplitude, w: choppiness
    float4 waves2;             // x: detail normal strength, y: wind speed, z: time, w: unused
    float4 fresnelRefraction;  // x: roughness, y: reflection strength, z: refraction strength, w: ior
    float4 foam;               // x: foam threshold (m), y: foam intensity, z: enabled, w: unused
    float4 caustics;           // x: enabled, y: strength, z: scale, w: speed
    float4 debug;              // x: debug view (0 off, 1 normals, 2 thickness), y/w: unused
    float4 terrainParams;      // x: heightfield size (m), y: half size, z: resolution, w: unused
    float4 shadingParams;      // x: surface opacity, y: underwater fog density, z: mean squared slope, w: unused
    float4 oceanParams;        // x: patch size (m), y: half size, z: resolution, w: enabled
};

static const float kWaveTwoPi = 6.28318530718;

// Approximate world-space pixel footprint on the horizontal water plane from the view distance
// and grazing angle (about 2 * tan(35 deg) / 720 px). Distant/grazing water gets a large
// footprint, which the wave and detail filters use to suppress sub-pixel waves.
float WaterFootprint(float distanceMeters, float3 ray)
{
    const float pixelAngle = 0.002;
    return max(distanceMeters, 0.0) * pixelAngle / max(abs(ray.y), 0.1);
}

// 1 while a wave of `wavelength` is resolved by the pixel footprint, fading to 0 once the footprint
// approaches the wavelength so the component would alias (shimmer).
float WaterWaveFilter(float wavelength, float footprint)
{
    return 1.0 - smoothstep(0.12 * wavelength, 0.6 * wavelength, footprint);
}

// Wave spectrum: seven directional components spread around the wind direction. Long swells get
// more amplitude, and every component travels at the deep-water gravity dispersion speed
// sqrt(g * k) so ripples outrun the swell instead of moving as one rigid pattern.
void WaterWaveSample(
    float2 position,
    float time,
    WaterUniform u,
    float footprint,
    out float height,
    out float2 gradient,
    out float jacobian,
    out float breaking)
{
    const float spread[7] = { 0.0, 0.34, -0.42, 0.61, -0.68, 0.19, -0.27 };
    const float frequencyScale[7] = { 1.0, 1.63, 2.31, 3.14, 4.07, 5.23, 6.41 };
    const float amplitudeScale[7] = { 0.62, 0.35, 0.27, 0.20, 0.15, 0.12, 0.09 };

    const float wind = u.waves.x;
    const float scale = max(u.waves.y, 1e-4);
    const float amplitude = max(u.waves.z, 0.0);
    const float choppiness = saturate(u.waves.w);
    const float windSpeed = max(u.waves2.y, 0.0);

    height = 0.0;
    gradient = float2(0.0, 0.0);
    float rawJacobian = 1.0;
    [unroll]
    for (int wave = 0; wave < 7; ++wave)
    {
        const float angle = wind + spread[wave];
        const float2 direction = float2(cos(angle), sin(angle));
        const float frequency = scale * frequencyScale[wave];
        const float waveNumber = kWaveTwoPi * frequency;
        // Deep-water dispersion: omega = sqrt(g * k). Scaled by the wind speed setting so the
        // scene's sea state controls how fast the surface evolves.
        const float angularSpeed = sqrt(9.81 * waveNumber) * windSpeed * 0.25;
        const float phase = dot(direction, position) * waveNumber + angularSpeed * time;
        // Low-pass each component by its wavelength against the pixel footprint so short waves drop
        // out at distance instead of aliasing into a shimmering normal.
        const float wavelength = 1.0 / max(frequency, 1e-5);
        const float weight = amplitude * amplitudeScale[wave] * WaterWaveFilter(wavelength, footprint);
        const float sine = sin(phase);
        const float cosine = cos(phase);

        height += weight * sine;
        gradient += direction * (weight * waveNumber * cosine);
        // Gerstner-style crest sharpening: horizontal particle displacement compresses the surface
        // near crests, which steepens the normal there without moving the mean water level.
        rawJacobian -= choppiness * weight * waveNumber * sine * 1.5;
    }

    // Breaking factor: a crest is crashing when the horizontal compression is strong while the
    // crest itself is tall. Calm/rolling waves stay at zero, so foam only forms once a wave breaks.
    const float compression = saturate((1.0 - rawJacobian - 0.22) / 0.30);
    const float crest = saturate((height / max(amplitude, 1e-3) - 0.35) / 0.75);
    breaking = saturate(compression * crest);
    jacobian = max(rawJacobian, 0.3);
}

float Hash21(float2 p)
{
    p = frac(p * float2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return frac(p.x * p.y);
}

float ValueNoise(float2 p)
{
    const float2 cell = floor(p);
    const float2 f = frac(p);
    const float2 u = f * f * (3.0 - 2.0 * f);
    const float a = Hash21(cell);
    const float b = Hash21(cell + float2(1.0, 0.0));
    const float c = Hash21(cell + float2(0.0, 1.0));
    const float d = Hash21(cell + float2(1.0, 1.0));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}

// Three octave value-noise fbm in roughly [-0.875, 0.875]. Used for the wind-advected swell
// component of the wave height and for the layered surface detail normals.
float WaterFbm(float2 p)
{
    float value = 0.0;
    float amplitude = 1.0;
    float frequency = 1.0;
    [unroll]
    for (int octave = 0; octave < 3; ++octave)
    {
        value += (ValueNoise(p * frequency) - 0.5) * amplitude;
        frequency *= 2.07;
        amplitude *= 0.5;
    }
    return value;
}

// Low-frequency fbm swell blended into the displaced wave surface. It breaks the directional
// sine palette into irregular rolling shapes and drifts downwind; the amplitude scales with the
// authored wave amplitude so a calm surface stays calm. Mirrored on the CPU in WaterSurface.cpp.
float WaterFbmSwellHeight(float2 position, float time, WaterUniform u)
{
    const float scale = max(u.waves.y, 1e-4);
    const float amplitude = max(u.waves.z, 0.0);
    const float2 wind = float2(cos(u.waves.x), sin(u.waves.x));
    const float2 p = position * (scale * 0.6) + wind * (time * 0.22) + float2(9.7, 2.3);
    return WaterFbm(p) * amplitude * 1.1;
}

float WaterWaveHeight(float2 position, float time, WaterUniform u, float footprint)
{
    float height;
    float2 gradient;
    float jacobian;
    float breaking;
    WaterWaveSample(position, time, u, footprint, height, gradient, jacobian, breaking);
    const float swellWavelength = 1.0 / max(max(u.waves.y, 1e-4) * 0.6, 1e-5);
    return height + WaterFbmSwellHeight(position, time, u) * WaterWaveFilter(swellWavelength, footprint);
}

// Y-up world normal from the analytic partial derivatives of the wave height plus the fbm swell
// gradient, tilted further by the choppiness compression term. `footprint` low-passes the wave
// spectrum in world-space pixel units (see WaterFootprint).
float3 WaterWaveNormal(float2 position, float time, WaterUniform u, float footprint)
{
    float height;
    float2 gradient;
    float jacobian;
    float breaking;
    WaterWaveSample(position, time, u, footprint, height, gradient, jacobian, breaking);

    const float eps = 0.6;
    const float base = WaterFbmSwellHeight(position, time, u);
    const float dx = WaterFbmSwellHeight(position + float2(eps, 0.0), time, u);
    const float dz = WaterFbmSwellHeight(position + float2(0.0, eps), time, u);
    const float swellWavelength = 1.0 / max(max(u.waves.y, 1e-4) * 0.6, 1e-5);
    gradient += (float2(dx - base, dz - base) / eps) * WaterWaveFilter(swellWavelength, footprint);

    return normalize(float3(-gradient.x, jacobian, -gradient.y));
}

// 0 when the surface is merely rolling, rising toward 1 where a crest is compressing/breaking.
float WaterWaveBreaking(float2 position, float time, WaterUniform u, float footprint)
{
    float height;
    float2 gradient;
    float jacobian;
    float breaking;
    WaterWaveSample(position, time, u, footprint, height, gradient, jacobian, breaking);
    return breaking;
}

// Snell's law. `eta` is n1 / n2 (1.0 / ior entering water); returns the reflected direction on
// total internal reflection.
float3 WaterRefract(float3 incident, float3 normal, float eta)
{
    const float cosTheta = dot(normal, incident);
    const float sinThetaSquared = eta * eta * (1.0 - cosTheta * cosTheta);
    if (sinThetaSquared > 1.0)
    {
        return incident - 2.0 * cosTheta * normal;
    }
    const float root = sqrt(max(0.0, 1.0 - sinThetaSquared));
    return normalize(eta * incident - (eta * cosTheta + root) * normal);
}

// Unpolarised dielectric Fresnel reflectance for a wave crossing from medium n1 to n2.
// `cosIncident` is the absolute cosine between the incident ray and the surface normal; `eta` is
// n1 / n2 (e.g. 1.0 / ior for air -> water, ior for water -> air). Returns 1 on total internal
// reflection.
float WaterFresnel(float cosIncident, float eta)
{
    const float cosI = saturate(cosIncident);
    const float sinTransmittedSquared = eta * eta * max(0.0, 1.0 - cosI * cosI);
    if (sinTransmittedSquared >= 1.0)
    {
        return 1.0;
    }
    const float cosT = sqrt(max(0.0, 1.0 - sinTransmittedSquared));
    const float rs = (eta * cosI - cosT) / max(eta * cosI + cosT, 1e-5);
    const float rp = (cosI - eta * cosT) / max(cosI + eta * cosT, 1e-5);
    return 0.5 * (rs * rs + rp * rp);
}

// Beer-Lambert transmittance through the water volume over `distanceMeters` (RGB per-channel).
// The density multiplier is `shadingParams.y` (underwater fog density).
float3 WaterVolumeTransmittance(float distanceMeters, WaterUniform u)
{
    const float density = max(u.shadingParams.y, 0.0);
    const float3 sigma = max(u.absorption.rgb, float3(0.0)) * (max(distanceMeters, 0.0) * density);
    return exp(-sigma);
}

// In-scattered water radiance along `distanceMeters`: the scattering colour times the incident
// light, saturating as the path grows.
float3 WaterVolumeInscatter(float distanceMeters, float3 lightRadiance, WaterUniform u)
{
    const float density = max(u.shadingParams.y, 0.0);
    const float opticalDepth = max(u.absorption.a, 0.0) * max(distanceMeters, 0.0) * density;
    return max(u.scattering.rgb, float3(0.0)) * lightRadiance * (1.0 - exp(-opticalDepth));
}

// Scene radiance seen through the water volume: absorbed along the path plus in-scattered light.
float3 WaterVolumeRadiance(
    float distanceMeters,
    float3 sceneRadiance,
    float3 lightRadiance,
    WaterUniform u)
{
    return sceneRadiance * WaterVolumeTransmittance(distanceMeters, u) +
           WaterVolumeInscatter(distanceMeters, lightRadiance, u);
}

// Animated caustic filament network (iterated warped sine web). `uv` is in tile units (the pattern
// repeats every 1.0); returns bright filaments in [0, ~3]. Evaluated on underwater receivers in the
// lighting pass.
float WaterCausticPattern(float2 uv, float time)
{
    const float kTwoPi = 6.28318530718;
    float2 p = frac(uv) * kTwoPi - 250.0;
    float2 i = p;
    float c = 1.0;
    const float inten = 0.005;
    [unroll]
    for (int n = 0; n < 4; ++n)
    {
        const float t = time * (1.0 - (3.5 / float(n + 1)));
        i = p + float2(cos(t - i.x) + sin(t + i.y), sin(t - i.y) + cos(t + i.x));
        c += 1.0 / length(float2(p.x / (sin(i.x + t) / inten), p.y / (cos(i.y + t) / inten)));
    }
    c /= 4.0;
    c = 1.17 - pow(c, 1.4);
    return min(pow(abs(c), 8.0), 3.0);
}
