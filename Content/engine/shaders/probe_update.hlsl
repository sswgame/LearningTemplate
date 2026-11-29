#include "common.hlsli"
#include "light_data.hlsli"
#include "octahedral.hlsli"
#include "pack.hlsli"
#include "shading_math.hlsli"

/**
 * probe_update.hlsl — 실시간 라이트 프로브 갱신 컴퓨트(RenderPassKind::ProbeUpdate, RealtimeGlobalIllumination.md R6). 유니티 APV 의 갱신, 언리얼 Lumen 의 프로브 갱신 자리다.
 *
 * 스레드 하나가 프로브 하나다(볼륨들의 프로브를 이어 붙인 번호). 프로브마다 프레임에 두 가지를 한다.
 *   (1) 이번 프레임의 조(프로브 번호 % 갱신 주기 == 프레임 번호 % 갱신 주기)면 광선 N 개를 쏘아 SH9 계수를 새로 구해 기록(history)에 섞는다.
 *   (2) 기록(원시 SH9 계수 27 개 → float4 일곱)을 소비 셰이더가 읽는 프로브 원소(SH9Color::makeGPUElement 와 같은 배치)로 바꿔 프로브 버퍼에 쓴다.
 *       프로브 버퍼는 CPU 가 프레임마다 0 으로 올리므로 갱신하지 않는 프레임에도 모든 프로브를 쓴다.
 *
 * 광선은 점유 복셀(scene_voxelize.hlsl 이 칠한다 — traceVoxelRay 가 CPU 기준 구현 SceneVoxelReference::traceRay 와 같은 식)을 걷는다. 닿으면 그 면이 받는 직접광(방향광 · 점광 · 스폿 — 라이트 버퍼의 앞 몇 개,
 * 감쇠는 LightProbeBaker::computeLightIncidence 와 같다, 가림은 같은 복셀로 본다) × 볼륨의 반사율이 그 방향의 복사휘도다. 닿지 않으면 하늘 SH 를 읽는다 — 베이커와 같은 규칙(한 번 튐 + 하늘).
 * 방향은 프로브 · 프레임마다 회전한 피보나치 구라서 갱신마다 달라 기록과 섞이며 잡음이 평균된다.
 * 닿은 칸이 발광 칸(발광 순위 — SceneVoxelizeInput::_listEmissionPalette)이면 그 순위의 빛(입력 행 끝의 RGB9E5 목록) × 볼륨의 발광 배율을 더한다(배율 0 이면 읽지 않는다 — 이전 그림).
 * 하늘로 나간 광선의 몫(하늘 보임)을 기록의 남는 칸(원시 계수 뒤 28 번째)에 함께 섞고 프로브 원소 6 의 w 에 싣는다 — 소비 셰이더가 볼륨의 하늘 가림 세기로 반사 앰비언트를 가린다.
 * 빛샘 막기(DDGI 의 거리 모먼트): 광선마다 닿은 거리(칸 하나 너머까지, 닿지 않거나 멀면 셀 대각선. 칸 안에서 떠난 광선은 적지 않는다)의 (d, d²) 를 그 방향의 옥타헤드럴 텍셀(binding_slots.hlsli 8 절 SW_PROBE_VISIBILITY_*)에
 * 기록과 같은 비율로 섞는다. 기록은 프로브마다 SH9 일곱 뒤에 모먼트 묶음이 붙고, 프레임마다 모먼트 묶음을 프로브 버퍼의 볼륨 모먼트 자리(kVolVisibility)로 옮긴다.
 * 소비 셰이더(lighting.hlsli LightData::sampleProbeVolume)가 체비쇼프 가시성으로 벽 너머 프로브를 줄인다. 거리²가 0 인 텍셀은 아직 모르는 것이다.
 *
 * 바인딩 계약: 읽기 t0 라이트(g_SwLights 와 같은 버퍼) · t1 입력 행(g_ProbeParams) · t2 복셀 단어(볼륨들의 비트 격자와 발광 순위를 이어 붙임), 쓰기 u0 기록(float4, 프로브마다 kHistoryFloat4Count) · u1 프로브 버퍼.
 * 입력 행 배치는 아래 kRow*, C++: FrameRenderer::dispatchProbeUpdate(RealtimeProbeUpdater) — dispatchThreads( 총 프로브 수를 한 줄 kThreadsPerRow 로 접은 x, y, 1 ).
 */

SW_DECLARE_STRUCTURED_BUFFER( LightData, g_ProbeLights, 0 );
SW_DECLARE_STRUCTURED_BUFFER( float4, g_ProbeParams, 1 );
SW_DECLARE_STRUCTURED_BUFFER( uint, g_ProbeVoxels, 2 );
SW_DECLARE_RW_STRUCTURED_BUFFER( float4, g_ProbeHistoryRW, 0 );
SW_DECLARE_RW_STRUCTURED_BUFFER( float4, g_ProbeOutRW, 1 );

// 입력 행 배치(C++ RealtimeProbeUpdater 가 같은 순서로 올린다).
static const uint kRowHeader      = 0u; // asuint( 볼륨 수, 프레임 번호, 라이트 수, 디스패치 한 줄의 스레드 수 )
static const uint kRowSky         = 1u; // 하늘 SH 의 원시 계수 27 개를 float4 일곱에(1..7)
static const uint kRowFirstVolume = SW_PROBE_UPDATE_HEADER_ROW_COUNT;
static const uint kVolumeRowCount = SW_PROBE_UPDATE_VOLUME_ROW_COUNT;
static const uint kVolOrigin      = 0u;                   // 프로브 시작점 xyz, 반사율
static const uint kVolSpacing     = 1u;                   // 프로브 간격 xyz, 새 값 섞는 비율
static const uint kVolCounts      = 2u;                   // asuint( 프로브 수 X, Y, Z, 프로브 버퍼 안의 첫 float4 번호 )
static const uint kVolVoxelOrigin = 3u;                   // 복셀 시작점 xyz, 칸 크기
static const uint kVolVoxelDim    = 4u;                   // asuint( 복셀 칸 수 X, Y, Z, 복셀 단어 버퍼 안의 첫 단어 )
static const uint kVolHistory     = 5u;                   // asuint( 기록의 첫 float4 번호, 첫 스레드 번호, 프로브 수, 광선 수 )
static const uint kVolSchedule    = 6u;                   // asuint( 갱신 주기, 기록이 쌓인 프레임 수, 발광 단어의 첫 단어(없으면 kNoEmission), asuint( 발광 배율 ) )
static const uint kVolVisibility  = 7u;                   // asuint( 프로브 버퍼 안의 모먼트 첫 float4 번호, 발광 목록의 첫 행(순위 1 부터 행마다 RGB9E5 넷), 0, 0 )
static const uint kNoEmission     = SW_VOXEL_NO_EMISSION; // C++ SceneVoxelizer::kNoEmission · scene_voxelize.hlsl 과 같은 값

static const uint kProbeFloat4Count   = SW_LIGHT_PROBE_FLOAT4_COUNT;
static const uint kMomentFloat4Count  = SW_PROBE_VISIBILITY_FLOAT4_COUNT;
static const uint kHistoryFloat4Count = kProbeFloat4Count + kMomentFloat4Count; // 프로브 하나의 기록 — SH9 원시 계수 일곱 뒤에 모먼트(C++ RealtimeProbeHistoryAllocator::kFloat4PerProbe)
static const uint kMaxDirectLights    = SW_PROBE_MAX_DIRECT_LIGHTS;             // 닿은 면을 비추는 라이트의 상한(앞에서부터)
// 원주율은 common.hlsli 의 kPi 를 쓴다.
static const float kSurfaceOffset   = 0.05f;                     // 닿은 칸 안쪽으로 파고들지 않게 면에서 띄우는 칸 크기 비율
static const float kParallelEpsilon = SW_VOXEL_PARALLEL_EPSILON; // 광선 방향 성분이 이보다 작으면 그 축은 평행(C++ SceneVoxelReference 와 같은 값)
static const float kFarDistance     = 1.0e30f;

// SH9 기저 상수(SphericalHarmonics.cpp 의 Band0/1/2 — 1/(2√π), √3/(2√π), √15/(2√π), √5/(4√π), √15/(4√π)).
static const float kBand0  = 0.2820947918f;
static const float kBand1  = 0.4886025119f;
static const float kCross  = 1.0925484306f;
static const float kZonal  = 0.3153915653f;
static const float kSquare = 0.5462742153f;
// 소비 셰이더 배치용 곱(코사인 로브 Â_l / π 를 곱한 것 — SH9Color::makeGPUElement).
static const float kPackBand0  = 0.2820947918f; // kBand0 * 1
static const float kPackBand1  = 0.3257350079f; // kBand1 * 2/3
static const float kPackCross  = 0.2731371077f; // kCross * 1/4
static const float kPackZonal  = 0.0788478913f; // kZonal * 1/4
static const float kPackSquare = 0.1365685538f; // kSquare * 1/4

struct VoxelGrid
{
    float3 _origin;
    float  _cellSize;
    uint3  _dimension;
    uint   _wordOffset;
};

uint hashUint( uint value )
{
    value ^= value >> 16u;
    value *= 0x7feb352du;
    value ^= value >> 15u;
    value *= 0x846ca68bu;
    value ^= value >> 16u;
    return value;
}

/** @brief 해시를 [0, 1) 로 바꿉니다(위 24 비트). */
float hashToUnit( uint value )
{
    return (float)( value >> 8u ) * ( 1.0f / 16777216.0f );
}

bool isVoxelOccupied( VoxelGrid grid, int3 cell )
{
    if ( any( cell < int3( 0, 0, 0 ) ) || any( cell >= (int3)grid._dimension ) )
        return false;
    const uint index = ( (uint)cell.z * grid._dimension.y + (uint)cell.y ) * grid._dimension.x + (uint)cell.x;
    return ( ( g_ProbeVoxels[grid._wordOffset + ( index >> 5u )] >> ( index & 31u ) ) & 1u ) != 0u;
}

/** @brief 광선이 처음 만나는 켜진 칸입니다. CPU 기준 구현(테스트 SceneVoxelReference::traceRay)과 같은 식이다(식을 고치면 두 곳을 함께 고친다). */
bool traceVoxelRay( VoxelGrid grid, float3 origin, float3 direction, float maxDistance, out float outHitDistance, out float3 outHitNormal )
{
    outHitDistance         = 0.0f;
    outHitNormal           = float3( 0.0f, 1.0f, 0.0f );
    const float3 local     = origin - grid._origin;
    const float3 extent    = (float3)grid._dimension * grid._cellSize;
    float        tNear     = 0.0f;
    float        tFar      = maxDistance;
    int          entryAxis = -1;
    // 펼친 루프 안에서 continue 를 쓰지 않는다 — FXC(DX11)는 그것을 바깥 SW_LOOP(CSMain 의 광선 루프)까지 펼치려다 X3531 로 진다.
    SW_UNROLL for ( int axis = 0; axis < 3; ++axis )
    {
        const float component  = direction[axis];
        const float offset     = local[axis];
        const float extentAxis = extent[axis];
        if ( abs( component ) < kParallelEpsilon )
        {
            if ( offset < 0.0f || offset > extentAxis )
                return false;
        }
        else
        {
            const float inverse = 1.0f / component;
            float       tEnter  = ( 0.0f - offset ) * inverse;
            float       tExit   = ( extentAxis - offset ) * inverse;
            if ( tEnter > tExit )
            {
                const float swapped = tEnter;
                tEnter              = tExit;
                tExit               = swapped;
            }
            if ( tEnter > tNear )
            {
                tNear     = tEnter;
                entryAxis = axis;
            }
            tFar = min( tFar, tExit );
            if ( tNear > tFar )
                return false;
        }
    }

    int3 cell = (int3)clamp( floor( ( local + direction * tNear ) / grid._cellSize ), float3( 0.0f, 0.0f, 0.0f ), (float3)grid._dimension - 1.0f );
    if ( isVoxelOccupied( grid, cell ) )
    {
        int normalAxis = entryAxis;
        if ( normalAxis < 0 )
        {
            const float3 magnitude = abs( direction );
            normalAxis             = ( magnitude.x >= magnitude.y && magnitude.x >= magnitude.z ) ? 0 : ( ( magnitude.y >= magnitude.z ) ? 1 : 2 );
        }
        outHitDistance        = tNear;
        const float3 axisMask = float3( normalAxis == 0 ? 1.0f : 0.0f, normalAxis == 1 ? 1.0f : 0.0f, normalAxis == 2 ? 1.0f : 0.0f ); // 동적 첨자 쓰기 대신 마스크(FXC)
        outHitNormal          = axisMask * ( dot( direction, axisMask ) >= 0.0f ? -1.0f : 1.0f );
        return true;
    }

    int3   stepDirection = int3( 0, 0, 0 );
    float3 tMax          = float3( kFarDistance, kFarDistance, kFarDistance );
    float3 tDelta        = float3( kFarDistance, kFarDistance, kFarDistance );
    SW_UNROLL for ( int stepAxis = 0; stepAxis < 3; ++stepAxis )
    {
        const float component = direction[stepAxis];
        if ( abs( component ) >= kParallelEpsilon )
        {
            const bool  bForward    = component > 0.0f;
            const float boundary    = (float)( bForward ? cell[stepAxis] + 1 : cell[stepAxis] ) * grid._cellSize;
            stepDirection[stepAxis] = bForward ? 1 : -1;
            tMax[stepAxis]          = ( boundary - local[stepAxis] ) / component;
            tDelta[stepAxis]        = grid._cellSize / abs( component );
        }
    }
    const uint maxStepCount = grid._dimension.x + grid._dimension.y + grid._dimension.z + 3u;
    // 고를 축은 축 마스크로 고르고 루프 가운데서 return 하지 않고 break 한다(하나의 출구 — 위 펼친 루프의 continue 와 같은 까닭으로 FXC 가 바깥 루프를 펼치지 않게).
    bool bHit = false;
    SW_LOOP for ( uint stepIndex = 0u; stepIndex < maxStepCount; ++stepIndex )
    {
        const bool  bAxisX        = tMax.x <= tMax.y && tMax.x <= tMax.z;
        const bool  bAxisY        = bAxisX == false && tMax.y <= tMax.z;
        const int3  axisMask      = int3( bAxisX ? 1 : 0, bAxisY ? 1 : 0, ( bAxisX || bAxisY ) ? 0 : 1 );
        const float enterDistance = dot( tMax, (float3)axisMask );
        if ( enterDistance > tFar )
            break;
        cell += stepDirection * axisMask;
        if ( any( cell < int3( 0, 0, 0 ) ) || any( cell >= (int3)grid._dimension ) )
            break;
        tMax += tDelta * (float3)axisMask;
        if ( isVoxelOccupied( grid, cell ) )
        {
            outHitDistance = enterDistance;
            outHitNormal   = -(float3)( stepDirection * axisMask );
            bHit           = true;
            break;
        }
    }
    return bHit;
}

/** @brief 닿은 칸(면 바로 안쪽 점 @p insidePoint)의 발광입니다. 발광 칸이 없는 볼륨은 0 이다. */
float3 findEmission( VoxelGrid grid, uint emissionOffset, uint paletteRow, float3 insidePoint )
{
    float3 emission = float3( 0.0f, 0.0f, 0.0f );
    if ( emissionOffset != kNoEmission )
    {
        const int3 cell = (int3)floor( ( insidePoint - grid._origin ) / grid._cellSize );
        if ( all( cell >= int3( 0, 0, 0 ) ) && all( cell < (int3)grid._dimension ) )
        {
            const uint index = ( (uint)cell.z * grid._dimension.y + (uint)cell.y ) * grid._dimension.x + (uint)cell.x;
            const uint rank  = g_ProbeVoxels[emissionOffset + index]; // 0 이면 발광하지 않는 칸
            if ( rank != 0u )
            {
                const uint4 palette = asuint( g_ProbeParams[paletteRow + ( ( rank - 1u ) >> 2u )] );
                emission            = PackUtil::unpackRGB9E5( palette[( rank - 1u ) & 3u] );
            }
        }
    }
    return emission;
}

/** @brief 방향의 SH9 기저 아홉 개입니다(SH9Color::computeBasis 와 같다). */
void computeBasis( float3 direction, out float outBasis[9] )
{
    outBasis[0] = kBand0;
    outBasis[1] = kBand1 * direction.y;
    outBasis[2] = kBand1 * direction.z;
    outBasis[3] = kBand1 * direction.x;
    outBasis[4] = kCross * direction.x * direction.y;
    outBasis[5] = kCross * direction.y * direction.z;
    outBasis[6] = kZonal * ( 3.0f * direction.z * direction.z - 1.0f );
    outBasis[7] = kCross * direction.x * direction.z;
    outBasis[8] = kSquare * ( direction.x * direction.x - direction.y * direction.y );
}

/** @brief 하늘 SH(원시 계수 27 개)가 이 방향에서 주는 복사휘도입니다. */
float3 evaluateSkyRadiance( float3 direction )
{
    float arrBasisWeight[9];
    computeBasis( direction, arrBasisWeight );
    float3 radiance = float3( 0.0f, 0.0f, 0.0f );
    SW_UNROLL for ( uint coefficient = 0u; coefficient < 9u; ++coefficient )
    {
        const uint   first = coefficient * 3u;
        const float4 rowA  = g_ProbeParams[kRowSky + ( first >> 2u )];
        const float4 rowB  = g_ProbeParams[kRowSky + ( ( first + 1u ) >> 2u )];
        const float4 rowC  = g_ProbeParams[kRowSky + ( ( first + 2u ) >> 2u )];
        const float3 value = float3( rowA[first & 3u], rowB[( first + 1u ) & 3u], rowC[( first + 2u ) & 3u] );
        radiance += value * arrBasisWeight[coefficient];
    }
    return radiance;
}

/**
 * @brief 라이트 하나가 이 위치에 닿는 방향 · 감쇠 · 거리입니다(LightProbeBaker::computeLightIncidence 와 같다). 처리 마스크 RealtimeProbe 밖의 종류면 false 입니다. 방향광의 거리는 음수(끝이 없다)입니다.
 */
bool computeIncidence( LightData light, float3 position, out float3 outToLight, out float outAttenuation, out float outDistance )
{
    const uint lightType = (uint)( light._directionType.w + 0.5f );
    outToLight           = -light._directionType.xyz;
    outAttenuation       = 1.0f;
    outDistance          = -1.0f;
    // 받는 종류는 처리 마스크가 정한다(C++ LightKindTable — RealtimeProbeUpdater::makeInputRows 가 같은 표로 고른다).
    if ( LightKindMask::has( SW_LIGHT_KIND_REALTIME_PROBE_MASK, lightType ) == false )
        return false;
    if ( lightType == SW_LIGHT_TYPE_DIRECTIONAL )
        return true;
    const float3 delta     = light._positionRadius.xyz - position;
    outDistance            = length( delta );
    const float radius     = max( light._positionRadius.w, 1.0e-4f );
    outToLight             = delta / max( outDistance, 1.0e-4f );
    const float normalized = saturate( 1.0f - outDistance / radius );
    outAttenuation         = normalized * normalized;
    if ( lightType == SW_LIGHT_TYPE_SPOT )
    {
        const float cosAngle = dot( light._directionType.xyz, -outToLight );
        const float cone     = saturate( ( cosAngle - light._params.y ) / max( light._params.z - light._params.y, 1.0e-4f ) );
        outAttenuation *= cone * cone;
    }
    return true;
}

/** @brief 닿은 면(위치 @p position, 노멀 @p normal)이 직접 받는 빛입니다. 가림은 같은 복셀 격자로 본다(LightProbeBaker::computeDirectLight 와 같다). */
float3 computeDirectLight( VoxelGrid grid, uint lightCount, float3 position, float3 normal )
{
    float3     result = float3( 0.0f, 0.0f, 0.0f );
    const uint count  = min( lightCount, kMaxDirectLights );
    SW_LOOP for ( uint lightIndex = 0u; lightIndex < count; ++lightIndex )
    {
        const LightData light = g_ProbeLights[lightIndex];
        float3          toLight;
        float           attenuation;
        float           distance;
        if ( computeIncidence( light, position, toLight, attenuation, distance ) == false )
            continue;
        const float strength = max( dot( normal, toLight ), 0.0f ) * attenuation * light._colorIntensity.a;
        if ( strength <= 0.0f )
            continue;
        const float maxDistance = distance < 0.0f ? length( (float3)grid._dimension * grid._cellSize ) : max( distance - grid._cellSize * kSurfaceOffset, 0.0f );
        float       blockerDistance;
        float3      blockerNormal;
        if ( maxDistance > 0.0f && traceVoxelRay( grid, position, toLight, maxDistance, blockerDistance, blockerNormal ) )
            continue;
        result += light._colorIntensity.rgb * strength;
    }
    return result;
}

/**
 * @brief 광선 하나의 거리 @p distance 를 방향 @p direction 의 모먼트 텍셀(기록 @p momentAt 부터)에 비율 @p blend 로 섞습니다. 아직 모르는 텍셀(거리² 0)은 이 값으로 바로 채운다.
 *        @p distance 가 0 이면 텍셀을 그대로 둔다(`ShadingMath::computeProbeMomentDistance` 가 칸 안 광선에 준 값).
 */
void accumulateMoment( uint momentAt, float3 direction, float distance, float blend )
{
    const uint   resolution = SW_PROBE_VISIBILITY_RESOLUTION;
    const uint2  cell       = min( uint2( Octahedral::encodeTexture( direction ) * (float)resolution ), uint2( resolution - 1u, resolution - 1u ) );
    const uint   texel      = cell.y * resolution + cell.x;
    const uint   at         = momentAt + ( texel >> 1u );
    const float4 stored     = g_ProbeHistoryRW[at];
    const bool   bOdd       = ( texel & 1u ) != 0u;
    const float2 previous   = bOdd ? stored.zw : stored.xy;
    const float2 fresh      = float2( distance, distance * distance );
    const float2 known      = previous.y > 0.0f ? lerp( previous, fresh, blend ) : fresh;
    const float2 mixed      = distance > 0.0f ? known : previous; // 거리 0(칸 안에서 떠난 광선)은 적지 않는다 — 분기 대신 값 선택(GL, shading_math.hlsli 체비쇼프 주석)
    g_ProbeHistoryRW[at]    = bOdd ? float4( stored.xy, mixed ) : float4( mixed, stored.zw );
}

/** @brief 원시 SH9 계수(28 칸, 27 개 + 0)를 소비 셰이더의 프로브 원소 일곱으로 바꿉니다(SH9Color::makeGPUElement 와 같다). */
void packProbeElement( float coefficient[28], out float4 outElement[7] )
{
    SW_UNROLL for ( uint channel = 0u; channel < 3u; ++channel )
    {
        outElement[channel]      = float4( coefficient[9u + channel] * kPackBand1, coefficient[3u + channel] * kPackBand1, coefficient[6u + channel] * kPackBand1,
                                           coefficient[channel] * kPackBand0 - coefficient[18u + channel] * kPackZonal );
        outElement[3u + channel] = float4( coefficient[12u + channel] * kPackCross, coefficient[15u + channel] * kPackCross, coefficient[18u + channel] * kPackZonal * 3.0f,
                                           coefficient[21u + channel] * kPackCross );
    }
    // w 는 하늘 보임(원시 칸 27) — 조도 배치와 무관한 0 ~ 1 값이다(베이크 원소는 0, 볼륨의 하늘 가림 세기가 0 이면 소비 셰이더가 읽지 않는다).
    outElement[6] = float4( coefficient[24] * kPackSquare, coefficient[25] * kPackSquare, coefficient[26] * kPackSquare, coefficient[27] );
}

SW_NUMTHREADS( 64, 1, 1 )
void CSMain( uint3 dispatchID : SV_DispatchThreadID )
{
    const uint4 header      = asuint( g_ProbeParams[kRowHeader] );
    const uint  volumeCount = header.x;
    const uint  frameIndex  = header.y;
    const uint  lightCount  = header.z;
    // 프로브가 한 줄(header.w — C++ SceneVoxelizer::kThreadsPerRow)을 넘으면 디스패치가 y 축으로 접힌다.
    const uint thread = dispatchID.y * header.w + dispatchID.x;

    // 이 스레드의 볼륨 — 첫 스레드 번호 이상 · 첫 스레드 번호 + 프로브 수 미만. 범위 밖(올림한 남는 스레드)은 아무것도 하지 않는다.
    uint volumeBase = 0u;
    bool bFound     = false;
    SW_LOOP for ( uint volumeIndex = 0u; volumeIndex < volumeCount; ++volumeIndex )
    {
        const uint  row     = kRowFirstVolume + volumeIndex * kVolumeRowCount;
        const uint4 history = asuint( g_ProbeParams[row + kVolHistory] );
        if ( thread >= history.y && thread < history.y + history.z )
        {
            volumeBase = row;
            bFound     = true;
        }
    }
    if ( bFound == false )
        return;

    const float4 originAlbedo = g_ProbeParams[volumeBase + kVolOrigin];
    const float4 spacingBlend = g_ProbeParams[volumeBase + kVolSpacing];
    const uint4  counts       = asuint( g_ProbeParams[volumeBase + kVolCounts] );
    const float4 voxelOrigin  = g_ProbeParams[volumeBase + kVolVoxelOrigin];
    const uint4  voxelDim     = asuint( g_ProbeParams[volumeBase + kVolVoxelDim] );
    const uint4  history      = asuint( g_ProbeParams[volumeBase + kVolHistory] );
    const uint4  schedule     = asuint( g_ProbeParams[volumeBase + kVolSchedule] );
    const uint4  visibility   = asuint( g_ProbeParams[volumeBase + kVolVisibility] );

    const uint probe       = thread - history.y;
    const uint historyAt   = history.x + probe * kHistoryFloat4Count;
    const uint momentAt    = historyAt + kProbeFloat4Count;
    const uint outAt       = counts.w + probe * kProbeFloat4Count;
    const uint outMomentAt = visibility.x + probe * kMomentFloat4Count;
    const uint period      = max( schedule.x, 1u );
    const bool bRefresh    = ( probe % period ) == ( frameIndex % period );

    // 기록(원시 계수 27 개 + 0).
    float arrCoefficient[28];
    SW_UNROLL for ( uint slot = 0u; slot < kProbeFloat4Count; ++slot )
    {
        const float4 stored            = g_ProbeHistoryRW[historyAt + slot];
        arrCoefficient[slot * 4u]      = stored.x;
        arrCoefficient[slot * 4u + 1u] = stored.y;
        arrCoefficient[slot * 4u + 2u] = stored.z;
        arrCoefficient[slot * 4u + 3u] = stored.w;
    }

    if ( bRefresh )
    {
        VoxelGrid grid;
        grid._origin     = voxelOrigin.xyz;
        grid._cellSize   = voxelOrigin.w;
        grid._dimension  = voxelDim.xyz;
        grid._wordOffset = voxelDim.w;

        const uint   probeX            = probe % counts.x;
        const uint   probeY            = ( probe / counts.x ) % counts.y;
        const uint   probeZ            = probe / ( counts.x * counts.y );
        const float3 position          = originAlbedo.xyz + spacingBlend.xyz * float3( (float)probeX, (float)probeY, (float)probeZ );
        const float  albedo            = originAlbedo.w;
        const uint   rayCount          = max( history.w, 1u );
        const float  weight            = 4.0f * kPi / (float)rayCount;
        const uint   emissionOffset    = schedule.z;
        const float  emissiveIntensity = asfloat( schedule.w );
        float        escapedRays       = 0.0f;
        // 기록이 막 생겼으면(쌓인 프레임 수 0) 새 값으로 바로 바꾼다. 쌓일수록 설정한 비율로 섞는다 - 1 / (쌓인 프레임 + 1) 이 더 크면 그 비율(처음 몇 번을 빨리 채운다).
        const float blend = max( spacingBlend.w, 1.0f / ( (float)schedule.y + 1.0f ) );
        // 모먼트 거리의 상한 — 셀 대각선. 셀 안의 표면과 꼭짓점 프로브 사이는 이보다 멀지 않다(닿지 않은 광선도 이 값).
        const float momentMaxDistance = length( spacingBlend.xyz );

        // 방향 수열: 피보나치 구를 프로브 · 갱신 횟수마다 회전한다(Cranley-Patterson). 갱신마다 방향이 달라 기록과 섞이며 평균된다.
        const uint  seed       = hashUint( thread * 747796405u + ( frameIndex / period ) * 2891336453u );
        const float heightOff  = hashToUnit( seed );
        const float azimuthOff = hashToUnit( hashUint( seed + 1u ) ) * 2.0f * kPi;

        float arrFresh[28];
        SW_UNROLL for ( uint clearIndex = 0u; clearIndex < 28u; ++clearIndex )
        {
            arrFresh[clearIndex] = 0.0f;
        }
        SW_LOOP for ( uint ray = 0u; ray < rayCount; ++ray )
        {
            const float  height    = 1.0f - 2.0f * frac( ( (float)ray + 0.5f ) / (float)rayCount + heightOff );
            const float  azimuth   = (float)ray * kGoldenAngle + azimuthOff;
            const float  ring      = sqrt( max( 1.0f - height * height, 0.0f ) );
            const float3 direction = float3( ring * cos( azimuth ), ring * sin( azimuth ), height );

            float3     radiance;
            float      hitDistance;
            float3     hitNormal;
            const bool bHit = traceVoxelRay( grid, position, direction, kFarDistance, hitDistance, hitNormal );
            // 닿은 거리는 칸 하나 너머까지 늘리고, 칸 안에서 떠난 광선(거리 0)은 적지 않는다 — ShadingMath::computeProbeMomentDistance.
            const float momentDistance = bHit ? ShadingMath::computeProbeMomentDistance( hitDistance, grid._cellSize, momentMaxDistance ) : momentMaxDistance;
            accumulateMoment( momentAt, direction, momentDistance, blend );
            if ( bHit )
            {
                const float3 surface = position + direction * hitDistance + hitNormal * ( grid._cellSize * kSurfaceOffset );
                radiance             = computeDirectLight( grid, lightCount, surface, hitNormal ) * albedo;
                if ( emissiveIntensity > 0.0f )
                    radiance += findEmission( grid, emissionOffset, visibility.y, position + direction * hitDistance - hitNormal * ( grid._cellSize * 0.5f ) ) * emissiveIntensity;
            }
            else
            {
                radiance = evaluateSkyRadiance( direction );
                escapedRays += 1.0f;
            }

            float arrBasisWeight[9];
            computeBasis( direction, arrBasisWeight );
            SW_UNROLL for ( uint basisIndex = 0u; basisIndex < 9u; ++basisIndex )
            {
                const float factor = arrBasisWeight[basisIndex] * weight;
                arrFresh[basisIndex * 3u] += radiance.x * factor;
                arrFresh[basisIndex * 3u + 1u] += radiance.y * factor;
                arrFresh[basisIndex * 3u + 2u] += radiance.z * factor;
            }
        }

        arrFresh[27] = escapedRays / (float)rayCount; // 하늘 보임
        SW_UNROLL for ( uint mixIndex = 0u; mixIndex < 28u; ++mixIndex )
        {
            arrCoefficient[mixIndex] = lerp( arrCoefficient[mixIndex], arrFresh[mixIndex], blend );
        }
        SW_UNROLL for ( uint writeSlot = 0u; writeSlot < kProbeFloat4Count; ++writeSlot )
        {
            g_ProbeHistoryRW[historyAt + writeSlot] = float4( arrCoefficient[writeSlot * 4u], arrCoefficient[writeSlot * 4u + 1u], arrCoefficient[writeSlot * 4u + 2u], arrCoefficient[writeSlot * 4u + 3u] );
        }
    }

    float4 arrElement[7];
    packProbeElement( arrCoefficient, arrElement );
    SW_UNROLL for ( uint outSlot = 0u; outSlot < kProbeFloat4Count; ++outSlot )
    {
        g_ProbeOutRW[outAt + outSlot] = arrElement[outSlot];
    }
    // 모먼트도 프로브 버퍼는 프레임마다 다시 올라오므로(CPU 가 0 자리를 올린다) 갱신하지 않는 프레임에도 옮긴다.
    SW_LOOP for ( uint momentSlot = 0u; momentSlot < kMomentFloat4Count; ++momentSlot )
    {
        g_ProbeOutRW[outMomentAt + momentSlot] = g_ProbeHistoryRW[momentAt + momentSlot];
    }
}
