#include "binding/binding.hlsli"
#include "common/fullscreen.hlsli"
#include "lighting/lighting.hlsli"
#include "shared/sky/local_fog_volume_data.hlsli"
#include "sky/fog_common.hlsli"

/**
 * volumetric_fog.hlsl — 볼륨 안개의 froxel 패스 둘(RenderPassKind::VolumetricFog · VolumetricFogIntegrate). 언리얼 Volumetric Fog(Wronski 2014)와 같은 구조다:
 * 주입(지터한 자리의 소멸 계수 · 빛 + 지난 froxel 재투영) → 깊이 방향 누적 → 안개 패스가 픽셀의 시선 거리까지의 누적을 읽는다.
 *
 * 격자는 주 시점의 화면 칸(SW_FOG_VOLUME_DIM_X × DIM_Y) × 시선 거리의 로그 조각(DIM_Z, FogMath::computeBoundaryDistance)이고, 고정 크기 2D 아틀라스의 텍셀 하나가 칸 하나다
 * (텍셀 (x, 조각 × Y + y) — FogMath::computeAtlasUv). 픽셀 패스인 까닭: 에뮬 백엔드(DX11 · GL · WebGPU)의 컴퓨트는 그림자 아틀라스(깊이 텍스처)를 읽지 못한다.
 *
 * 주입(기본 변형): 칸 안 자리를 프레임마다 비켜(텍셀 안 xy 는 g_TemporalSample.xy — TemporalJitterSequence 의 Halton, 깊이는 interleaved gradient noise + 황금비 걸음 g_TemporalSample.z)
 *   σt = 그 높이의 안개 밀도 + 그 자리를 덮는 지역 안개 볼륨(LocalFogVolumeData — 상자 안 높이 감쇠 밀도, 산란 색은 볼륨마다), 빛 L = 1(앰비언트: 안개 색이 곧 앰비언트라 빛이 없으면 평범한 안개와 같다) + 산란 배율 × ( 해 × 그림자 + 지역 빛 ) 을 구해 (σt × 안개 색 × L, σt) 를 쓴다.
 *   해: 키 라이트 색 × 세기 × 위상(FogMath::computePhase) × 방향광 그림자 맵(Shadow::sampleAtWorld — 표면과 같은 캐스케이드 · 필터, 조각 깊이를 따라 g_FogVolumeTemporal.y 번).
 *   지역 빛: 점광 · 스폿을 라이트 그리드에서 읽는다(LightCursor — 조명 식과 같은 순서). 감쇠는 lighting.hlsli 와 같은 반경 창 (1 - d / r)² + 스폿 원뿔(ShadingMath)이고 그림자는 읽지 않는다.
 *   기록: 칸 중심을 지난 뷰-투영(g_PreviousViewProj)과 지난 눈(g_PreviousViewPosition)으로 지난 칸에 옮겨 아틀라스 기록(GBufferAlbedo 역할 — TAA 와 같은 칸)을 조각 둘 사이 선형으로 읽고
 *   g_FogVolumeTemporal.x 비율로 섞는다(Hillaire 2015 의 소멸 계수 · 산란 계수를 섞는다 — 누적값을 섞지 않는다). 기록이 없는 프레임(처음 · 컷)이나 지난 격자 밖이면 이번 표본만이다.
 *   그림자를 내는 뒤 자리는 구름 그림자 맵(다른 갈래)을 곱할 자리다(VolumetricFog::computeSunVisibility).
 * 누적(SW_PASS_VOLUMETRIC_FOG_INTEGRATE): 칸마다 원본(주입 출력)의 조각 0..자기 조각을 앞에서 뒤로 더한다. 조각의 산란 = (rgb / σt) × ( 1 - 조각 투과율 ) × 지금까지의 투과율 —
 *   빛이 1 이면 합이 안개 색 × (1 - 전체 투과율) 이라 평범한 안개 식(fog.hlsl)과 같다. 시작 거리 안쪽은 조각 길이에서 뺀다.
 *
 * 바인딩 계약: 엔진 상수 g_FogColorDensity · g_FogHeightParams · g_FogVolumeParams(y 볼륨 거리, z 산란 배율, w 이방성) · g_FogVolumeTemporal · g_KeyLight* · g_Shadow* · g_TemporalSample ·
 * g_PreviousViewProj · g_PreviousViewPosition, 지역 안개 볼륨 t11(g_SwLocalFogVolumes — 수가 0 이면 걸지 않고 읽지 않는다), 역할 ShadowMap(선택) · GBufferAlbedo(주입의 기록) · SourceColor(누적의 원본), 라이트 버퍼 · 그리드(t8 · t12). C++: FrameRecorder::executeVolumetricFogPass.
 */

static const float kFogMinExtinction  = 1.0e-6f;                // 나눗셈 보호 — σt 가 0 이면 rgb 도 0 이다
static const float kSmokeEdgeSoftness = SW_SMOKE_EDGE_SOFTNESS; // 연막 타원체 가장자리의 옅어지는 폭(SmokeCloudComponent 의 시야 적분과 같은 정의)
static const float kSmokeHoleSoftness = SW_SMOKE_HOLE_SOFTNESS; // 구멍 가장자리 폭(반경에 대한 비율, SmokeHole::computeClearance 와 같은 정의)
static const float kSmokeHoleHistory  = 0.5f;                   // 구멍 근처 칸의 기록 비율 상한 — 0.9 대로 두면 구멍이 열 프레임 넘게 뭉개져 보인다

SW_DECLARE_STRUCTURED_BUFFER( LocalFogVolumeData, g_SwLocalFogVolumes, SW_SLOT_PASS_SRV );

/** @brief froxel 패스의 식 묶음입니다. */
struct VolumetricFog
{
    static void   addLocalVolumes( float3 worldPosition, float2 screenUv, inout float inoutExtinction, inout float3 inoutScattering, inout float inoutHistoryCap );
    static float  computeHoleClearance( float3 worldPosition, inout float inoutHistoryCap );
    static void   computeRay( float2 screenUv, out float3 outOrigin, out float3 outDirection, out bool outPerspective );
    static float3 computeLocalLight( LightData light, float3 worldPosition, float3 viewDirection, float anisotropy );
    static float  computeSunVisibility( float3 origin, float3 direction, float startDistance, float endDistance, float jitter );
    static float4 loadHistory( float3 worldPosition, float centerDistance, bool bPerspective, out bool outValid );
};

/**
 * @brief 연막 구멍(캡슐)이 이 자리를 걷은 비율(0..1)입니다. 구멍 원소는 볼륨 원소 뒤에 g_FogVolumeTemporal.w 개다(SmokeHole::computeClearance 와 같은 식).
 * @details 구멍 반지름의 두 배 안이면 @p inoutHistoryCap 을 내린다 — 막 뚫리고 다시 차는 칸은 지난 기록을 덜 섞는다.
 */
static float VolumetricFog::computeHoleClearance( float3 worldPosition, inout float inoutHistoryCap )
{
    const uint first     = (uint)( g_FogVolumeTemporal.z + 0.5f );
    const uint count     = (uint)( g_FogVolumeTemporal.w + 0.5f );
    float      clearance = 0.0f;
    SW_LOOP for ( uint holeIndex = 0u; holeIndex < count; ++holeIndex )
    {
        const LocalFogVolumeData hole     = g_SwLocalFogVolumes[first + holeIndex];
        const float3             start    = hole._colorDensity.xyz;
        const float              radius   = hole._colorDensity.w;
        const float3             axis     = hole._heightParams.xyz - start;
        const float              lengthSq = dot( axis, axis );
        const float              along    = lengthSq > 0.0f ? saturate( dot( worldPosition - start, axis ) / lengthSq ) : 0.0f;
        const float              distance = length( worldPosition - ( start + axis * along ) );
        clearance                         = max( clearance, hole._heightParams.w * saturate( ( radius - distance ) / max( radius * kSmokeHoleSoftness, 1.0e-4f ) ) );
        inoutHistoryCap                   = distance < radius * 2.0f ? min( inoutHistoryCap, kSmokeHoleHistory ) : inoutHistoryCap;
    }
    return clearance;
}

/**
 * @brief 이 자리를 덮는 지역 안개 볼륨의 소멸 계수와 산란(σ × 색)을 더합니다. 볼륨 수는 g_FogVolumeTemporal.z 이고 0 이면 버퍼를 읽지 않는다(C++ 가 걸지 않은 프레임).
 * @details 연막(_heightParams.z = 1)은 상자에 내접한 타원체이고 구멍이 밀도를 뺀다.
 */
static void VolumetricFog::addLocalVolumes( float3 worldPosition, float2 screenUv, inout float inoutExtinction, inout float3 inoutScattering, inout float inoutHistoryCap )
{
    const uint count = (uint)( g_FogVolumeTemporal.z + 0.5f );
    SW_LOOP for ( uint volumeIndex = 0u; volumeIndex < count; ++volumeIndex )
    {
        const LocalFogVolumeData volume  = g_SwLocalFogVolumes[volumeIndex];
        const bool               bOnTile = all( screenUv >= volume._screenRect.xy ) && all( screenUv <= volume._screenRect.zw );
        SW_BRANCH if ( bOnTile )
        {
            const float3 local   = mul( float4( worldPosition, 1.0f ), volume._worldToLocal ).xyz;
            const bool   bInside = all( abs( local ) <= 0.5f );
            const float  above   = ( local.y + 0.5f ) * volume._heightParams.y; // 바닥에서 잰 월드 높이(m)
            float        density = bInside ? volume._colorDensity.a * exp( -volume._heightParams.x * above ) : 0.0f;
            SW_BRANCH if ( volume._heightParams.z > 0.5f && bInside )
            {
                const float edge = saturate( ( 1.0f - length( local ) * 2.0f ) / kSmokeEdgeSoftness );
                density          = volume._colorDensity.a * edge * ( 1.0f - VolumetricFog::computeHoleClearance( worldPosition, inoutHistoryCap ) );
            }
            inoutExtinction += density;
            inoutScattering += volume._colorDensity.rgb * density;
        }
    }
}

/** @brief 화면 uv 의 시선입니다 — 원근은 눈에서, 직교는 화면 점의 가까운 면 점에서 쏜다(fog.hlsl 과 같다). */
static void VolumetricFog::computeRay( float2 screenUv, out float3 outOrigin, out float3 outDirection, out bool outPerspective )
{
    const float2 ndcXy           = screenUv * float2( 2.0f, -2.0f ) + float2( -1.0f, 1.0f );
    const float4 nearHomogeneous = mul( float4( ndcXy, 0.0f, 1.0f ), g_InvViewProj );
    const float4 farHomogeneous  = mul( float4( ndcXy, 1.0f, 1.0f ), g_InvViewProj );
    const float4 eyeHomogeneous  = mul( float4( 0.0f, 0.0f, 1.0f, 0.0f ), g_InvViewProj );
    outPerspective               = abs( eyeHomogeneous.w ) > 1.0e-6f;
    const float3 nearPoint       = nearHomogeneous.xyz / nearHomogeneous.w;
    const float3 farPoint        = farHomogeneous.xyz / farHomogeneous.w;
    outOrigin                    = outPerspective ? eyeHomogeneous.xyz / eyeHomogeneous.w : nearPoint;
    outDirection                 = normalize( farPoint - outOrigin );
}

/** @brief 점광 · 스폿 하나가 이 자리에 비추는 산란 기여(rgb)입니다. 다른 종류(방향광 · 2D 빛 · 프로브)는 0 이다. 감쇠는 ShadingMath 의 점 근사 빛 식이다(lighting.hlsli LightData::computeIncidence 와 한 벌). */
static float3 VolumetricFog::computeLocalLight( LightData light, float3 worldPosition, float3 viewDirection, float anisotropy )
{
    const uint   lightType = (uint)( light._directionType.w + 0.5f );
    const bool   bLocal    = LightKindMask::has( SW_LIGHT_KIND_VOLUMETRIC_FOG_MASK, lightType ); // 받는 종류는 C++ LightKindTable 이 정한다
    const float3 delta     = light._positionRadius.xyz - worldPosition;
    const float  distance  = length( delta );
    const float3 toLight   = delta / max( distance, kLightFalloffEpsilon );
    const float  falloff   = ShadingMath::computeRadiusFalloff( distance, light._positionRadius.w );
    const float  cone      = ShadingMath::computeSpotConeFalloff( dot( light._directionType.xyz, -toLight ), light._params.y, light._params.z );
    const float  spot      = lightType == SW_LIGHT_TYPE_SPOT ? cone : 1.0f;
    const float  phase     = FogMath::computePhase( dot( viewDirection, toLight ), anisotropy );
    const float  weight    = bLocal ? falloff * spot * phase * light._colorIntensity.a : 0.0f;
    return light._colorIntensity.rgb * weight;
}

/**
 * @brief 조각 구간 [@p startDistance, @p endDistance] 에서 해가 보이는 정도(1 = 그림자 없음)입니다. 구간을 g_FogVolumeTemporal.y 개로 나눠 지터한 자리마다 그림자 맵을 읽는다.
 * @details 표면 그림자와 같은 함수다(캐스케이드 고르기 · 경계 섞기 · 거리 끝 옅어짐 · 세기). 노멀 오프셋은 없다(받는 면이 없다). 표본 수 0 이면 읽지 않는다(안개의 그림자 끔).
 */
static float VolumetricFog::computeSunVisibility( float3 origin, float3 direction, float startDistance, float endDistance, float jitter )
{
    const uint count = (uint)( g_FogVolumeTemporal.y + 0.5f );
    float      sum   = 0.0f;
    SW_LOOP for ( uint sampleIndex = 0u; sampleIndex < count; ++sampleIndex )
    {
        const float distance = lerp( startDistance, endDistance, ( (float)sampleIndex + jitter ) / (float)count );
        sum += Shadow::sampleAtWorld( origin + direction * distance, float3( 0.0f, 0.0f, 0.0f ) );
    }
    return count > 0u ? sum / (float)count : 1.0f;
}

/**
 * @brief 칸 중심 @p worldPosition 이 지난 프레임에 있던 칸의 기록(σt × 안개 색 × L, σt)입니다. 지난 화면 밖 · 카메라 뒤 · 지난 격자의 거리 밖이면 @p outValid 가 false 다.
 * @details 지난 거리 조각은 지난 눈까지의 거리로 고른다(원근). 직교는 시선이 평행이라 이번 거리를 그대로 쓴다 — shortcut: 직교 카메라가 시선 쪽으로 움직이면 조각이 한 프레임 어긋난다, 직교 볼륨 안개 씬이 생기면 지난 가까운 면 점을 상수로 받는다.
 */
static float4 VolumetricFog::loadHistory( float3 worldPosition, float centerDistance, bool bPerspective, out bool outValid )
{
    const float4 previousClip     = mul( float4( worldPosition, 1.0f ), g_PreviousViewProj );
    const float2 previousUv       = previousClip.xy / max( previousClip.w, 1.0e-4f ) * float2( 0.5f, -0.5f ) + 0.5f;
    const float  previousDistance = bPerspective ? length( worldPosition - g_PreviousViewPosition.xyz ) : centerDistance;
    const float  slicePosition    = FogMath::computeSlicePosition( previousDistance, g_FogVolumeParams.y ) - 0.5f; // 조각 중심이 정수다
    outValid                      = previousClip.w > 1.0e-4f && all( previousUv >= 0.0f ) && all( previousUv <= 1.0f ) && slicePosition >= -0.5f && slicePosition <= (float)SW_FOG_VOLUME_DIM_Z - 0.5f;
    const float  lowerSlice       = clamp( floor( slicePosition ), 0.0f, (float)SW_FOG_VOLUME_DIM_Z - 1.0f );
    const float  blend            = saturate( slicePosition - lowerSlice );
    const uint   lower            = (uint)lowerSlice;
    const float4 nearer           = Bindless::sampleIndexLevelZero( SW_ENGINE_ROLE( GBufferAlbedo ), FogMath::computeAtlasUv( previousUv, lower ) );
    const float4 farther          = Bindless::sampleIndexLevelZero( SW_ENGINE_ROLE( GBufferAlbedo ), FogMath::computeAtlasUv( previousUv, lower + 1u ) );
    return lerp( nearer, farther, blend );
}

float4 PSMain( PSInput input ) SW_RETURN_SEMANTIC( SV_TARGET )
{
    const uint2 texel       = uint2( input._position.xy );
    const uint  slice       = texel.y / SW_FOG_VOLUME_DIM_Y;
    const uint2 tile        = uint2( texel.x, texel.y - slice * SW_FOG_VOLUME_DIM_Y );
    const float farDistance = g_FogVolumeParams.y;

#if defined( SW_PASS_VOLUMETRIC_FOG_INTEGRATE )
    // 누적 — 원본(주입 출력)의 이 칸 조각 0..slice 를 앞에서 뒤로 더한다.
    float4 accumulated = float4( 0.0f, 0.0f, 0.0f, 1.0f );
    SW_LOOP for ( uint sliceIndex = 0u; sliceIndex <= slice; ++sliceIndex )
    {
        const float4 froxel        = Bindless::loadEngineTexel( SW_ENGINE_ROLE( SourceColor ), int2( tile.x, sliceIndex * SW_FOG_VOLUME_DIM_Y + tile.y ) );
        const float  startDistance = FogMath::computeBoundaryDistance( (float)sliceIndex, farDistance );
        const float  endDistance   = FogMath::computeBoundaryDistance( (float)sliceIndex + 1.0f, farDistance );
        // 시작 거리 안쪽은 안개가 없다 — 조각 중 시작 거리 밖의 길이만 센다.
        const float segmentLength = max( endDistance - max( startDistance, g_FogHeightParams.z ), 0.0f );
        const float extinction    = max( froxel.a, 0.0f );
        const float sliceTransmit = exp( -extinction * segmentLength );
        accumulated.rgb += accumulated.a * ( froxel.rgb / max( extinction, kFogMinExtinction ) ) * ( 1.0f - sliceTransmit );
        accumulated.a *= sliceTransmit;
    }
    return accumulated;
#else
    // 주입 — 칸 안 자리를 비켜 표본 하나를 구하고 지난 칸의 기록과 섞는다.
    const float2 grid          = float2( (float)SW_FOG_VOLUME_DIM_X, (float)SW_FOG_VOLUME_DIM_Y );
    const float  startDistance = FogMath::computeBoundaryDistance( (float)slice, farDistance );
    const float  endDistance   = FogMath::computeBoundaryDistance( (float)slice + 1.0f, farDistance );
    const float  depthJitter   = frac( CommonMath::computeInterleavedGradientNoise( float2( texel ) ) + g_TemporalSample.z );
    float3       origin;
    float3       direction;
    bool         bPerspective;
    const float2 sampleUv = ( float2( tile ) + 0.5f + g_TemporalSample.xy ) / grid;
    VolumetricFog::computeRay( sampleUv, origin, direction, bPerspective );
    const float  sampleDistance = lerp( startDistance, endDistance, depthJitter );
    const float3 position       = origin + direction * sampleDistance;
    // 소멸 계수와 산란 — 전역 안개(색 × 밀도)에 지역 안개 볼륨을 더한다. 빛은 둘이 같다.
    float  extinction = FogMath::computeDensityAt( g_FogColorDensity, g_FogHeightParams, position.y );
    float3 scattering = g_FogColorDensity.rgb * extinction;
    float  historyCap = 1.0f;
    VolumetricFog::addLocalVolumes( position, sampleUv, extinction, scattering, historyCap );

    // 빛 — 앰비언트 1 + 산란 배율 × ( 해 × 그림자 + 지역 빛 ). 키 라이트가 없으면 세기 0 이라 방향은 무엇이든 기여가 없다.
    const float3 lightTravel  = g_KeyLightDirIntensity.xyz;
    const float  travelLength = length( lightTravel );
    const float3 toSun        = travelLength > 1.0e-6f ? -lightTravel / travelLength : float3( 0.0f, 1.0f, 0.0f );
    const float3 sunRadiance  = g_KeyLightColor.rgb * g_KeyLightDirIntensity.w;
    const float  sunPhase     = FogMath::computePhase( dot( direction, toSun ), g_FogVolumeParams.w );
    const float  sunVisible   = VolumetricFog::computeSunVisibility( origin, direction, startDistance, endDistance, depthJitter );
    float3       light        = sunRadiance * ( sunPhase * sunVisible );
    LightCursor  cursor       = LightCursor::begin( position, SW_LIGHTING_CHANNEL_ALL_MASK ); // 안개는 조명 채널이 없다 — 언리얼 볼륨 안개도 조명 채널로 거르지 않는다
    LightData    localLight;
    while ( cursor.next( localLight ) )
    {
        light += VolumetricFog::computeLocalLight( localLight, position, direction, g_FogVolumeParams.w );
    }
    const float3 lighting = float3( 1.0f, 1.0f, 1.0f ) + g_FogVolumeParams.z * light;
    float4       result   = float4( scattering * lighting, extinction );

    // 기록 — 칸 중심(지터 없음)을 지난 칸으로 옮긴다. 기록 비율 0(처음 · 컷 · 쉬던 패스)이면 읽지 않는다.
    SW_BRANCH if ( g_FogVolumeTemporal.x > 0.0f )
    {
        float3 centerOrigin;
        float3 centerDirection;
        bool   bCenterPerspective;
        VolumetricFog::computeRay( ( float2( tile ) + 0.5f ) / grid, centerOrigin, centerDirection, bCenterPerspective );
        const float  centerDistance = FogMath::computeBoundaryDistance( (float)slice + 0.5f, farDistance );
        bool         bValid         = false;
        const float4 history        = VolumetricFog::loadHistory( centerOrigin + centerDirection * centerDistance, centerDistance, bCenterPerspective, bValid );
        result                      = lerp( result, history, bValid ? min( g_FogVolumeTemporal.x, historyCap ) : 0.0f );
    }
    return result;
#endif
}
