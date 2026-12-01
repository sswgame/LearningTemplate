/**
 * material_functions.hlsli — 머티리얼 함수 묶음(언리얼 Material Function 라이브러리 · 유니티 Shader Graph 서브그래프 자리). 표면 훅(`computeMaterialSurface`)이 부르는 순수 함수다.
 *
 * 쓰는 곳: terrain.hlsl(3 축 · 높이 섞기 · 규칙 · 젖음 · 눈), environment_surface.hlsl(무늬 · 마모 · 녹 · 때 · 변색 · 날씨), gimmick_surface.hlsl(프레넬 · 녹아 사라짐 · 홀로그램 · 흐름),
 * surface_lit.hlsl(몸의 젖음 · 흙 — 같은 값을 따로 두지 않는다, 디테일 맵), pbr_lit.hlsl(시차 오클루전 · 디테일 맵),
 * 뼈대의 날씨 단계(material_shader_main.hlsli `MaterialSurface::applyWeather` — 나머지 lit 셰이더 모두의 젖음 · 눈).
 * 머티리얼 셰이더 뼈대의 `material_shader.hlsli` 뒤에 include 한다(MaterialTexture · View · 픽셀 미분을 쓴다). 상태가 없고 텍스처 슬롯을 새로 두지 않는다 — 텍스처는 머티리얼 번호로만 읽는다.
 *
 * CPU 짝: 3 축 가중치 · 타일 변형 해시는 `MaterialProjection`(C++), 높이 섞기는 `SurfaceLayerWeights::computeHeightBlended`, 규칙 띠는 `TerrainLayerRule::computeBand`.
 * 같은 식이다 — 바꾸면 둘을 함께 바꾸고 단위 테스트(`MaterialProjectionTest` · `TerrainLayerRuleTest`)의 값을 다시 계산한다.
 *
 * 젖음 · 웅덩이 · 눈의 세기는 전역 값 `g_MaterialGlobalWeather`(x 젖음, y 웅덩이, z 눈, w 설선 높이 m — 파라미터 묶음 `engine/materials/weather.matparams.xml` 의 `Weather`)다 —
 * 날씨가 값을 바꾸면 모든 셰이더가 함께 따른다(언리얼 MPC 로 날씨를 돌리는 방식).
 * 지붕 아래는 젖지 않는다 — 표면은 날씨 값에 비 가림 맵의 노출(`computeRainExposure`, 씬에 `RainOcclusionComponent` 가 있을 때)을 곱한다.
 * 비 세기는 `g_MaterialGlobalRain`(x 0..1 — 같은 묶음의 `Rain`)이다 — 웅덩이 위 빗방울 물결(`applyRainRipples`)이 그 세기에 비례하고 머티리얼 시계(`g_SwMaterialTime`)로 돈다.
 *
 * 클리어 코트 · 비등방 하이라이트는 함수 묶음이 아니라 셰이딩 모델(shading_model.hlsli 의 코트 · 비등방 엽, G버퍼 번호 CLEAR_COAT · ANISOTROPIC)이 낸다 —
 * 거칠기를 끌어당기는 근사로는 두 겹 반사(밑 무늬의 흐린 반사 + 코트의 또렷한 반사)도, 결 방향으로 늘어난 하이라이트도 나오지 않는다. 여기에는 헤어라인 결 무늬만 있다.
 */

#ifndef SW_ENGINE_MATERIALFUNCTIONS_HLSLI
#define SW_ENGINE_MATERIALFUNCTIONS_HLSLI

#include "binding.hlsli"

// 타일 해시 곱수 · 소금 — C++ MaterialProjection 과 같은 값(binding_slots.hlsli 12 절)이다.
static const uint kTileHashX    = SW_TILE_HASH_X;
static const uint kTileHashY    = SW_TILE_HASH_Y;
static const uint kTileHashZ    = SW_TILE_HASH_Z;
static const uint kTileHashSalt = SW_TILE_HASH_SALT;
// 해시 상위 24 비트를 [0, 1) 로(하위 비트는 품질이 낮다).
static const float kHashToUnit = 1.0f / 16777216.0f;
// 3 축 축 성분의 아래 한계(pow( 0, s ) 의 log( 0 ) 을 피한다) · 날카로움의 아래 한계 — C++ 와 같다.
static const float kMinTriplanarAxis      = SW_TRIPLANAR_MIN_AXIS;
static const float kMinTriplanarSharpness = SW_TRIPLANAR_MIN_SHARPNESS;
// 규칙 띠 페이드 폭의 아래 한계 — C++ TerrainLayerRule::kMinFade 와 같은 정의다.
static const float kMinRuleFade = SW_TERRAIN_RULE_MIN_FADE;
// 젖음: 다 젖었을 때 알베도 배율(다공성 1 기준)과 거칠기. 배율은 Lagarde "Water drop 3b" 의 선형 값 lerp( 1, 0.2, 다공성 )이다. 몸(surface_lit.hlsl)과 땅 · 벽이 이 한 벌을 쓴다.
static const float kWetAlbedoScale = 0.2f;
static const float kWetRoughness   = 0.15f;
// 웅덩이 물막: 거칠기 · 알베도 배율 — 고인 물은 거의 거울이고 밑바닥이 어둡다.
static const float kPuddleRoughness   = 0.03f;
static const float kPuddleAlbedoScale = 0.35f;
// 비 물결(빗방울 링): 칸 크기(m) · 칸마다 링이 퍼지는 횟수(1/초) · 링의 가장 큰 반지름(칸 비율) · 링 파수(라디안/칸) · 노멀 기울기 세기 · 겹 수(어긋난 격자).
// Lagarde "Water drop 3b" 의 링 텍스처를 절차로 낸 것 — 텍스처 칸을 새로 두지 않는다. 겹마다 격자를 반 칸 어긋내 빈 자리를 메운다.
static const float kRippleCellSize   = 0.25f;
static const float kRippleRate       = 1.6f;
static const float kRippleMaxRadius  = 0.45f;
static const float kRippleWaveNumber = 40.0f;
static const float kRippleStrength   = 0.35f;
static const uint  kRippleLayerCount = 2u;
// 눈: 색(약간 푸른 흰색) · 거칠기 · 반짝이 칸의 거칠기.
static const float3 kSnowColor        = float3( 0.86f, 0.90f, 0.96f );
static const float  kSnowRoughness    = 0.65f;
static const float  kSparkleRoughness = 0.04f;
static const float  kSparkleTiltScale = 0.6f;
// 녹 · 때 · 변색 색(선형). 녹은 거친 비금속, 은 변색은 갈흑색 황화은 막이다.
static const float3 kRustColor     = float3( 0.32f, 0.12f, 0.04f );
static const float3 kRustDarkColor = float3( 0.12f, 0.05f, 0.02f );
static const float  kRustRoughness = 0.85f;
// 흙 · 때 — 벽의 때(computeDirtMask)와 몸의 흙(surface_lit.hlsl)이 같은 색이다.
static const float3 kDirtColor        = float3( 0.16f, 0.12f, 0.08f );
static const float  kDirtRoughness    = 0.95f;
static const float3 kTarnishColor     = float3( 0.18f, 0.13f, 0.09f );
static const float  kTarnishRoughness = 0.55f;
// 미분 · 정규화의 0 나누기 방지.
static const float kDerivativeEpsilon = 1.0e-5f;
// 시차 오클루전 걸음 수 상한. 머티리얼 품질 Low · Medium(모바일 판)은 8, 그 위는 32 — 언리얼 POM 노드의 MaxSteps 를 Quality Switch 로 가르는 자리다.
#if defined( MATERIAL_QUALITY ) && MATERIAL_QUALITY <= 1
static const uint kParallaxStepCap = 8u;
#else
static const uint kParallaxStepCap = 32u;
#endif
// 시차 오클루전의 시선 z 아래 한계 — 스치는 각에서 UV 이동이 끝없이 커지지 않게 한다.
static const float kParallaxMinViewZ = 0.05f;

/** @brief 타일 하나의 변형 — C++ `MaterialProjection::TileVariation` 과 같은 칸. */
struct MaterialTileVariation
{
    float2 _offset;     ///< UV 오프셋(0..1)
    uint   _rotation;   ///< 90 도 회전 횟수(0..3)
    float  _brightness; ///< 밝기 흔들림(0..1, 0.5 가 중립)
};

/** @brief 무늬 한 점 — 홈(줄눈 · 틈) 마스크와 칸 번호, 칸 가장자리까지의 거리. */
struct MaterialPattern
{
    float  _groove;       ///< 1 = 홈(줄눈 · 틈 · 판자 이음), 0 = 칸 안
    float2 _cell;         ///< 칸 번호(칸마다의 색 흔들림 해시)
    float  _edgeDistance; ///< 칸 가장자리까지의 거리(무늬 단위) — 홈의 둥근 어깨(높이)
};

/** @brief 머티리얼 함수 묶음(전부 static). 선언은 여기, 정의는 아래(FXC 는 이름공간이 없다 — NamingCpp.md HLSL 절). */
struct SurfaceFunction
{
    // 해시 · 노이즈
    static uint mixHash( uint value );
    static uint4 mixHash( uint4 value );
    static float hashToUnit( uint hash );
    static uint hashTile( int2 tile, uint seed );
    static uint hashCell( int3 cell );
    static MaterialTileVariation computeTileVariation( int2 tile, uint seed );
    static float computeValueNoise( float3 position );
    static float computeGradientCorner( int3 cell, float3 offset );
    static float computeGradientNoise( float3 position );
    static float computeFbm( float3 position, uint octaveCount );
    static float2 computeCellDistance( float2 position, uint seed );

    // 투영
    static float3 computeTriplanarWeights( float3 normal, float sharpness );
    static float2 computeTriplanarFaceUV( float3 position, float3 normal, uint axis );
    static float4 computeTriplanarFaceTangent( float3 normal, uint axis );
    static uint findDominantAxis( float3 normal );
    static float4 sampleTriplanar( uint textureIndex, float3 position, float3 normal, float3 weights, float tiling );
    static float2 projectDominantAxis( float3 position, float3 normal );
    static float4 sampleNoTile( uint textureIndex, float2 uv, uint seed );
    static float2 rotateQuarter( float2 uv, uint rotation );

    // 섞기 · 규칙
    static float4 blendByHeight4( float4 weights, float4 heights, float depth );
    static void blendByHeight8( inout float4 inoutLow, inout float4 inoutHigh, float4 heightLow, float4 heightHigh, float depth );
    static float computeBand( float value, float low, float high, float fade );
    static float computeSlopeDegrees( float normalY );
    static float computeSlopeRadians( float normalY );
    static float computeMacroVariation( float3 position, float scale );

    // 무늬
    static MaterialPattern computeBrickPattern( float2 uv, float2 brickSize, float grooveWidth, float rowOffset );
    static MaterialPattern computePlankPattern( float2 uv, float2 plankSize, float grooveWidth, uint seed );
    static MaterialPattern computeCellPattern( float2 uv, float cellSize, float grooveWidth, uint seed );
    static float computeVeins( float3 position, float scale, float sharpness );
    static float computeStripes( float2 uv, float frequency, float skew );
    static float computeHexEdge( float2 uv );
    static float3 perturbNormalByHeight( float3 normal, float3 position, float height, float strength );
    static float computeCurvature( float3 normal, float3 position );

    // 마모 · 때 · 녹 · 변색
    static float computeEdgeWearMask( float3 position, float3 normal, float amount, float scale );
    static float computeRustMask( float3 position, float3 normal, float amount, float scale );
    static float computeDirtMask( float3 position, float3 normal, float amount, float scale );
    static float computeTarnishMask( float3 position, float3 normal, float amount, float scale );

    // 날씨
    static void applyWetness( inout float3 inoutAlbedo, inout float inoutRoughness, float porosity, float wetness );
    static float computeRainExposure( float3 position, float3 normal );
    static float computePuddleMask( float3 position, float3 normal, float amount, float scale );
    static void applyPuddle( inout float3 inoutAlbedo, inout float inoutRoughness, inout float inoutMetallic, inout float3 inoutNormal, float puddle );
    static float2 computeRainRippleSlope( float2 place, float time, float rain );
    static void applyRainRipples( inout float3 inoutNormal, float2 place, float puddle, float time, float rain );
    static float computeSnowMask( float3 position, float3 normal, float amount, float snowLine );
    static void applySnow( inout float3 inoutAlbedo, inout float inoutRoughness, inout float inoutMetallic, inout float3 inoutNormal, float snow );
    static void applySparkle( inout float inoutRoughness, inout float3 inoutNormal, float3 position, float density, float amount );

    // 헤어라인 결(하이라이트는 셰이딩 모델 — 파일 머리)
    static float computeBrushedRoughness( float roughness, float2 uv, float anisotropy, float frequency );

    // 장치
    static float computeFresnel( float3 normal, float3 toView, float power );
    static float computeScanlines( float3 position, float density, float speed, float time );
    static float4 sampleFlow( uint textureIndex, float2 uv, float2 flow, float time );

    // 시차 · 디테일(변위가 없는 GL · 웹 · 모바일의 깊이감)
    static float2 computeParallaxOcclusionUV( uint heightMap, float2 uv, float2 uvDx, float2 uvDy, float3 tangentView, float heightRatio, float referencePlane,
                                              float minSteps, float maxSteps );
    static float3 blendDetailAlbedo( float3 albedo, float3 detail, float strength );
    static float3 blendNormalRNM( float3 baseNormal, float3 detailNormal );
};

// ------------------------------------------------------------------------------
// 해시 · 노이즈
// ------------------------------------------------------------------------------

/** @brief 32 비트 섞기(lowbias32) — C++ `RandomMix::mix32` 와 같은 식. */
static uint SurfaceFunction::mixHash( uint value )
{
    value = ( value ^ ( value >> 16 ) ) * 0x7feb352du;
    value = ( value ^ ( value >> 15 ) ) * 0x846ca68bu;
    return value ^ ( value >> 16 );
}

/** @brief `mixHash` 의 네 값 판. */
static uint4 SurfaceFunction::mixHash( uint4 value )
{
    value = ( value ^ ( value >> 16 ) ) * 0x7feb352du;
    value = ( value ^ ( value >> 15 ) ) * 0x846ca68bu;
    return value ^ ( value >> 16 );
}

/** @brief 해시의 상위 24 비트를 [0, 1) 로. */
static float SurfaceFunction::hashToUnit( uint hash )
{
    return float( hash >> 8 ) * kHashToUnit;
}

/** @brief 타일 해시 — C++ `MaterialProjection::hashTile` 과 같은 식(음수 좌표는 비트 그대로 uint 로). */
static uint SurfaceFunction::hashTile( int2 tile, uint seed )
{
    return SurfaceFunction::mixHash( ( asuint( tile.x ) * kTileHashX ) ^ SurfaceFunction::mixHash( ( asuint( tile.y ) * kTileHashY ) ^ ( seed + kTileHashSalt ) ) );
}

/** @brief 3 차원 격자점 해시(값 노이즈의 모서리). */
static uint SurfaceFunction::hashCell( int3 cell )
{
    return SurfaceFunction::mixHash( ( asuint( cell.x ) * kTileHashX ) ^ SurfaceFunction::mixHash( ( asuint( cell.y ) * kTileHashY ) ^ SurfaceFunction::mixHash( asuint( cell.z ) * kTileHashZ + kTileHashSalt ) ) );
}

/** @brief 타일 변형 — C++ `MaterialProjection::computeTileVariation` 과 같은 식. */
static MaterialTileVariation SurfaceFunction::computeTileVariation( int2 tile, uint seed )
{
    const uint            hash0 = SurfaceFunction::hashTile( tile, seed );
    const uint            hash1 = SurfaceFunction::mixHash( hash0 ^ kTileHashX );
    const uint            hash2 = SurfaceFunction::mixHash( hash1 ^ kTileHashY );
    MaterialTileVariation result;
    result._offset     = float2( SurfaceFunction::hashToUnit( hash0 ), SurfaceFunction::hashToUnit( hash1 ) );
    result._rotation   = hash2 & 3u;
    result._brightness = SurfaceFunction::hashToUnit( hash2 );
    return result;
}

/** @brief 3 차원 값 노이즈(0..1) — 격자점 해시를 부드러운 삼선형으로 섞는다. UV 가 없어도 이음매 없이 물체를 감싼다. */
static float SurfaceFunction::computeValueNoise( float3 position )
{
    const float3 cellFloor = floor( position );
    const float3 local     = position - cellFloor;
    const float3 fade      = local * local * ( 3.0f - 2.0f * local );
    const int3   cell      = int3( cellFloor );
    // 모서리 여덟을 z 면 둘로 묶어 한 면 넷을 벡터로 센다(x 는 0 1 0 1, y 는 0 0 1 1) — 모서리마다의 값은 hashCell 과 같다. 낱개로 여덟 번 세면 FXC 의 명령 수가 세 배다.
    const uint4  hashX     = asuint( cell.x + int4( 0, 1, 0, 1 ) ) * kTileHashX;
    const uint4  hashY     = asuint( cell.y + int4( 0, 0, 1, 1 ) ) * kTileHashY;
    const uint4  nearHash  = SurfaceFunction::mixHash( hashX ^ SurfaceFunction::mixHash( hashY ^ SurfaceFunction::mixHash( asuint( cell.z ) * kTileHashZ + kTileHashSalt ) ) );
    const uint4  farHash   = SurfaceFunction::mixHash( hashX ^ SurfaceFunction::mixHash( hashY ^ SurfaceFunction::mixHash( asuint( cell.z + 1 ) * kTileHashZ + kTileHashSalt ) ) );
    const float4 nearUnit  = float4( nearHash >> 8 ) * kHashToUnit;
    const float4 farUnit   = float4( farHash >> 8 ) * kHashToUnit;
    const float2 nearRow   = lerp( nearUnit.xz, nearUnit.yw, fade.x );
    const float2 farRow    = lerp( farUnit.xz, farUnit.yw, fade.x );
    const float  nearPlane = lerp( nearRow.x, nearRow.y, fade.y );
    const float  farPlane  = lerp( farRow.x, farRow.y, fade.y );
    return lerp( nearPlane, farPlane, fade.z );
}

/** @brief 격자점 @p cell 의 기울기와 그 점에서 본 자리 @p offset 의 내적 — Perlin 2002 의 모서리 방향 열두 개(해시 하위 4 비트로 고른다). */
static float SurfaceFunction::computeGradientCorner( int3 cell, float3 offset )
{
    const uint  hash = SurfaceFunction::hashCell( cell ) >> 8; // 하위 비트는 품질이 낮다(hashToUnit 과 같은 까닭)
    const uint  pick = hash & 15u;
    const float u    = pick < 8u ? offset.x : offset.y;
    const float v    = pick < 4u ? offset.y : ( ( pick == 12u || pick == 14u ) ? offset.x : offset.z );
    return ( ( pick & 1u ) == 0u ? u : -u ) + ( ( pick & 2u ) == 0u ? v : -v );
}

/**
 * @brief 3 차원 기울기 노이즈(펄린, 0..1 근처). 값 노이즈보다 격자 무늬가 덜 보인다(유니티 Gradient Noise · 언리얼 Noise 의 Gradient).
 * @details 결과는 대략 -1..1 을 0..1 로 옮긴 값이고 자르지 않는다. 페이드는 Perlin 2002 의 5 차식이다.
 */
static float SurfaceFunction::computeGradientNoise( float3 position )
{
    const float3 cellFloor = floor( position );
    const float3 local     = position - cellFloor;
    const float3 fade      = local * local * local * ( local * ( local * 6.0f - 15.0f ) + 10.0f );
    const int3   cell      = int3( cellFloor );
    const float  c000      = SurfaceFunction::computeGradientCorner( cell, local );
    const float  c100      = SurfaceFunction::computeGradientCorner( cell + int3( 1, 0, 0 ), local - float3( 1.0f, 0.0f, 0.0f ) );
    const float  c010      = SurfaceFunction::computeGradientCorner( cell + int3( 0, 1, 0 ), local - float3( 0.0f, 1.0f, 0.0f ) );
    const float  c110      = SurfaceFunction::computeGradientCorner( cell + int3( 1, 1, 0 ), local - float3( 1.0f, 1.0f, 0.0f ) );
    const float  c001      = SurfaceFunction::computeGradientCorner( cell + int3( 0, 0, 1 ), local - float3( 0.0f, 0.0f, 1.0f ) );
    const float  c101      = SurfaceFunction::computeGradientCorner( cell + int3( 1, 0, 1 ), local - float3( 1.0f, 0.0f, 1.0f ) );
    const float  c011      = SurfaceFunction::computeGradientCorner( cell + int3( 0, 1, 1 ), local - float3( 0.0f, 1.0f, 1.0f ) );
    const float  c111      = SurfaceFunction::computeGradientCorner( cell + int3( 1, 1, 1 ), local - float3( 1.0f, 1.0f, 1.0f ) );
    const float  nearPlane = lerp( lerp( c000, c100, fade.x ), lerp( c010, c110, fade.x ), fade.y );
    const float  farPlane  = lerp( lerp( c001, c101, fade.x ), lerp( c011, c111, fade.x ), fade.y );
    return lerp( nearPlane, farPlane, fade.z ) * 0.5f + 0.5f;
}

/** @brief 옥타브 @p octaveCount 개의 프랙털 노이즈(0..1). 옥타브마다 두 배 주파수 · 반 세기, 격자 정렬이 겹치지 않게 조금 어긋낸다. */
static float SurfaceFunction::computeFbm( float3 position, uint octaveCount )
{
    float sum       = 0.0f;
    float amplitude = 0.5f;
    float total     = 0.0f;
    SW_LOOP_ON_FXC for ( uint octave = 0; octave < octaveCount; ++octave )
    {
        sum += amplitude * SurfaceFunction::computeValueNoise( position );
        total += amplitude;
        position  = position * 2.03f + float3( 17.1f, 3.7f, 11.3f );
        amplitude = amplitude * 0.5f;
    }
    return sum / max( total, kDerivativeEpsilon );
}

/** @brief 2 차원 보로노이 — x = 가장 가까운 점까지, y = 둘째 점과의 차(칸 경계까지의 근사 거리). 균열 유약 · 돌담 · 용암 틈이 쓴다. */
static float2 SurfaceFunction::computeCellDistance( float2 position, uint seed )
{
    const float2 cellFloor = floor( position );
    const float2 local     = position - cellFloor;
    float        nearest   = 8.0f;
    float        second    = 8.0f;
    SW_LOOP_ON_FXC for ( int offsetY = -1; offsetY <= 1; ++offsetY )
    {
        SW_LOOP_ON_FXC for ( int offsetX = -1; offsetX <= 1; ++offsetX )
        {
            const int2   neighbor        = int2( offsetX, offsetY );
            const uint   hash            = SurfaceFunction::hashTile( int2( cellFloor ) + neighbor, seed );
            const float2 feature         = float2( SurfaceFunction::hashToUnit( hash ), SurfaceFunction::hashToUnit( SurfaceFunction::mixHash( hash ) ) );
            const float  featureDistance = length( float2( neighbor ) + feature - local );
            second                       = featureDistance < nearest ? nearest : min( second, featureDistance );
            nearest                      = min( nearest, featureDistance );
        }
    }
    return float2( nearest, second - nearest );
}

// ------------------------------------------------------------------------------
// 투영
// ------------------------------------------------------------------------------

/** @brief 3 축 가중치 |n|^s / 합 — C++ `MaterialProjection::computeTriplanarWeights` 와 같은 식. */
static float3 SurfaceFunction::computeTriplanarWeights( float3 normal, float sharpness )
{
    const float3 weights = pow( max( abs( normal ), kMinTriplanarAxis ), max( sharpness, kMinTriplanarSharpness ) );
    return weights / ( weights.x + weights.y + weights.z );
}

/**
 * @brief 축 @p axis(0 x 면 · 1 y 면 · 2 z 면)의 면에 월드 위치를 투영한 UV — 여섯 면 모두 바깥에서 볼 때 거울상이 아니다. C++ `MaterialProjection::computeTriplanarFaceUV` 와 같은 식.
 * @details u 는 그 면을 보는 화면의 오른쪽(왼손: 오른쪽 = 위 × 시선, 시선 = -N), v 는 화면 아래다(벽은 -y, 바닥 · 천장은 +z 를 화면 위로 둔다).
 *          면의 부호(@p normal 의 그 축 성분)마다 u 를 뒤집는다 — Ben Golus 3 축 노멀 매핑 · Godot 3 축 UV 와 같은 생각이다.
 */
static float2 SurfaceFunction::computeTriplanarFaceUV( float3 position, float3 normal, uint axis )
{
    const float3 faceSign = float3( normal.x >= 0.0f ? 1.0f : -1.0f, normal.y >= 0.0f ? 1.0f : -1.0f, normal.z >= 0.0f ? 1.0f : -1.0f );
    const float2 onX      = float2( position.z * faceSign.x, -position.y );
    const float2 onY      = float2( position.x * faceSign.y, -position.z );
    const float2 onZ      = float2( -position.x * faceSign.z, -position.y );
    return ( axis == 0u ) ? onX : ( ( axis == 1u ) ? onY : onZ );
}

/** @brief computeTriplanarFaceUV 의 탄젠트(xyz = dP/du, w = 바이노멀 부호 — 메시 탄젠트와 같은 배치)입니다. 투영 UV 로 읽는 노멀 맵 · 비등방이 쓴다. */
static float4 SurfaceFunction::computeTriplanarFaceTangent( float3 normal, uint axis )
{
    const float3 faceSign = float3( normal.x >= 0.0f ? 1.0f : -1.0f, normal.y >= 0.0f ? 1.0f : -1.0f, normal.z >= 0.0f ? 1.0f : -1.0f );
    const float3 tangent  = ( axis == 0u ) ? float3( 0.0f, 0.0f, faceSign.x ) : ( ( axis == 1u ) ? float3( faceSign.y, 0.0f, 0.0f ) : float3( -faceSign.z, 0.0f, 0.0f ) );
    const float3 downV    = ( axis == 1u ) ? float3( 0.0f, 0.0f, -1.0f ) : float3( 0.0f, -1.0f, 0.0f );
    return float4( tangent, dot( cross( normal, tangent ), downV ) > 0.0f ? -1.0f : 1.0f );
}

/** @brief 노멀이 가장 큰 축(0 x · 1 y · 2 z — 같으면 y, 그다음 x 를 먼저)입니다. */
static uint SurfaceFunction::findDominantAxis( float3 normal )
{
    const float3 axis = abs( normal );
    return ( axis.y >= axis.x && axis.y >= axis.z ) ? 1u : ( ( axis.x >= axis.z ) ? 0u : 2u );
}

/** @brief 텍스처를 세 축 면에서 찍어(computeTriplanarFaceUV — 거울상 없음) 가중치로 섞는다(언리얼 WorldAlignedTexture). */
static float4 SurfaceFunction::sampleTriplanar( uint textureIndex, float3 position, float3 normal, float3 weights, float tiling )
{
    const float4 sideX = MaterialTexture::sampleIndex( textureIndex, SurfaceFunction::computeTriplanarFaceUV( position, normal, 0u ) * tiling );
    const float4 sideY = MaterialTexture::sampleIndex( textureIndex, SurfaceFunction::computeTriplanarFaceUV( position, normal, 1u ) * tiling );
    const float4 sideZ = MaterialTexture::sampleIndex( textureIndex, SurfaceFunction::computeTriplanarFaceUV( position, normal, 2u ) * tiling );
    return sideX * weights.x + sideY * weights.y + sideZ * weights.z;
}

/** @brief 노멀이 가장 큰 축의 면으로 월드 위치를 투영한 2 차원 좌표(computeTriplanarFaceUV — 거울상 없음, 벽은 위가 -v). 절차 무늬를 UV 없는 벽 · 바닥에 찍는다. */
static float2 SurfaceFunction::projectDominantAxis( float3 position, float3 normal )
{
    return SurfaceFunction::computeTriplanarFaceUV( position, normal, SurfaceFunction::findDominantAxis( normal ) );
}

/** @brief UV 를 타일 가운데(0.5, 0.5) 기준으로 90 도 × @p rotation 돌린다. */
static float2 SurfaceFunction::rotateQuarter( float2 uv, uint rotation )
{
    const float2 centered = uv - 0.5f;
    const float2 turned1  = float2( -centered.y, centered.x );
    const float2 turned   = ( rotation == 0u ) ? centered : ( ( rotation == 1u ) ? turned1 : ( ( rotation == 2u ) ? -centered : -turned1 ) );
    return turned + 0.5f;
}

/**
 * @brief 타일 반복 깨기 — 반 타일씩 어긋난 격자 넷의 타일 변형(오프셋 · 회전)으로 네 번 찍고, 각 격자 타일 경계에서 0 이 되는 삼각 가중치로 섞는다.
 * @details 네 가중치의 합은 어디서나 1 이고 각 표본은 자기 타일 경계에서 가중치 0 이라, 경계의 UV 점프(밉 선택이 튀는 자리)가 그림에 나오지 않는다
 *          (Inigo Quilez 의 "texture repetition" 방식 — 언리얼 TextureVariation, 유니티 Stochastic 노드와 같은 자리). 표본 넷이라 지형처럼 표본이 많은 곳보다
 *          벽 · 바닥 한 장에 쓴다. 회전은 방향 없는 무늬(돌 · 흙 · 콘크리트)에만 맞는다.
 */
static float4 SurfaceFunction::sampleNoTile( uint textureIndex, float2 uv, uint seed )
{
    float4 result = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    for ( uint grid = 0; grid < 4u; ++grid )
    {
        const float2                gridShift = float2( ( grid & 1u ) != 0u ? 0.5f : 0.0f, ( grid & 2u ) != 0u ? 0.5f : 0.0f );
        const float2                shifted   = uv + gridShift;
        const float2                tile      = floor( shifted );
        const float2                local     = shifted - tile;
        const float2                tent      = 1.0f - abs( local * 2.0f - 1.0f );
        const MaterialTileVariation variation = SurfaceFunction::computeTileVariation( int2( tile ), seed + grid );
        const float2                tileUv    = SurfaceFunction::rotateQuarter( local, variation._rotation ) + variation._offset;
        result += MaterialTexture::sampleIndex( textureIndex, tileUv ) * ( tent.x * tent.y );
    }
    return result;
}

// ------------------------------------------------------------------------------
// 섞기 · 규칙
// ------------------------------------------------------------------------------

/**
 * @brief 높이 섞기(레이어 넷) — 키 = 가중치 × (1 + 높이), 가장 큰 키에서 @p depth 아래까지의 몫을 합 1 로. @p depth 0 이하는 가중치를 합으로만 나눈다.
 * @details C++ `SurfaceLayerWeights::computeHeightBlended` 와 같은 식이다(그쪽은 여덟을 한꺼번에 — 여기 넷은 머티리얼 층 넷처럼 따로 쓰는 경우).
 */
static float4 SurfaceFunction::blendByHeight4( float4 weights, float4 heights, float depth )
{
    const float4 keys    = weights * ( 1.0f + heights );
    const float  maxKey  = max( max( keys.x, keys.y ), max( keys.z, keys.w ) );
    const float4 shares  = max( keys - ( maxKey - max( depth, 0.0f ) ), 0.0f );
    const float4 blended = ( depth > 0.0f ) ? shares : weights;
    const float  total   = blended.x + blended.y + blended.z + blended.w;
    return ( total > kDerivativeEpsilon ) ? blended / total : float4( 1.0f, 0.0f, 0.0f, 0.0f );
}

/** @brief 높이 섞기(레이어 여덟, 지형) — 입력은 합 1 로 나눈 가중치다. C++ `SurfaceLayerWeights::computeHeightBlended` 와 같은 식. */
static void SurfaceFunction::blendByHeight8( inout float4 inoutLow, inout float4 inoutHigh, float4 heightLow, float4 heightHigh, float depth )
{
    const float4 keyLow    = inoutLow * ( 1.0f + heightLow );
    const float4 keyHigh   = inoutHigh * ( 1.0f + heightHigh );
    const float4 maxPair   = max( keyLow, keyHigh );
    const float  maxKey    = max( max( maxPair.x, maxPair.y ), max( maxPair.z, maxPair.w ) );
    const float  threshold = maxKey - depth;
    const float4 shareLow  = max( keyLow - threshold, 0.0f );
    const float4 shareHigh = max( keyHigh - threshold, 0.0f );
    const float  total     = dot( shareLow, float4( 1.0f, 1.0f, 1.0f, 1.0f ) ) + dot( shareHigh, float4( 1.0f, 1.0f, 1.0f, 1.0f ) );
    const bool   bBlend    = depth > 0.0f && total > kDerivativeEpsilon;
    inoutLow               = bBlend ? shareLow / total : inoutLow;
    inoutHigh              = bBlend ? shareHigh / total : inoutHigh;
}

/** @brief 띠 [low, high] 의 사다리꼴(안이 1, 바깥으로 페이드 폭만큼 0 까지) — C++ `TerrainLayerRule::computeBand` 와 같은 식. */
static float SurfaceFunction::computeBand( float value, float low, float high, float fade )
{
    const float width = max( fade, kMinRuleFade );
    return saturate( ( value - low ) / width + 1.0f ) * saturate( ( high - value ) / width + 1.0f );
}

/** @brief 노멀 y 로 수평에서 잰 경사(라디안) — C++ `TerrainLayerRule::computeSlopeRadians` 와 같은 식(지형 규칙). */
static float SurfaceFunction::computeSlopeRadians( float normalY )
{
    return acos( clamp( normalY, -1.0f, 1.0f ) );
}

/** @brief 노멀 y 로 수평에서 잰 경사(도) — 머티리얼 그래프 노드(SlopeMask)가 도로 적는 문턱과 견준다. */
static float SurfaceFunction::computeSlopeDegrees( float normalY )
{
    return degrees( acos( clamp( normalY, -1.0f, 1.0f ) ) );
}

/** @brief 큰 무늬(0..1, 0.5 근처) — 길이 @p scale(m)의 노이즈 둘을 겹쳐 타일 반복이 보이는 거리에서 밝기 · 거칠기를 흔든다. */
static float SurfaceFunction::computeMacroVariation( float3 position, float scale )
{
    const float3 scaled = position / max( scale, kDerivativeEpsilon );
    return SurfaceFunction::computeValueNoise( scaled ) * 0.6f + SurfaceFunction::computeValueNoise( scaled * 3.7f + 5.3f ) * 0.4f;
}

// ------------------------------------------------------------------------------
// 무늬
// ------------------------------------------------------------------------------

/**
 * @brief 벽돌 · 타일 — 칸 크기 @p brickSize(UV 단위), 줄눈 폭 @p grooveWidth, 줄마다 x 를 @p rowOffset 칸만큼 민다(벽돌 0.5, 타일 0).
 */
static MaterialPattern SurfaceFunction::computeBrickPattern( float2 uv, float2 brickSize, float grooveWidth, float rowOffset )
{
    float2      scaled = uv / brickSize;
    const float row    = floor( scaled.y );
    scaled.x += row * rowOffset;
    const float2    cell    = floor( scaled );
    const float2    local   = ( scaled - cell ) * brickSize;
    const float2    toEdge  = min( local, brickSize - local );
    const float     edge    = min( toEdge.x, toEdge.y );
    const float     halfGap = grooveWidth * 0.5f;
    MaterialPattern result;
    result._groove       = 1.0f - smoothstep( halfGap, halfGap + grooveWidth * 0.35f, edge );
    result._cell         = cell;
    result._edgeDistance = edge;
    return result;
}

/** @brief 판자 마루 — 줄마다 판자 길이를 해시로 어긋낸 벽돌 무늬(같은 이음이 줄 지어 서지 않는다). */
static MaterialPattern SurfaceFunction::computePlankPattern( float2 uv, float2 plankSize, float grooveWidth, uint seed )
{
    const float row      = floor( uv.y / plankSize.y );
    const float rowShift = SurfaceFunction::hashToUnit( SurfaceFunction::hashTile( int2( 0, int( row ) ), seed ) ) * plankSize.x;
    return SurfaceFunction::computeBrickPattern( float2( uv.x + rowShift, uv.y ), plankSize, grooveWidth, 0.0f );
}

/** @brief 보로노이 칸(돌담 · 자갈 · 균열 유약) — 칸 크기 @p cellSize, 경계 폭 @p grooveWidth(칸 단위). 폭이 좁으면 균열, 넓으면 줄눈 있는 돌담이다. */
static MaterialPattern SurfaceFunction::computeCellPattern( float2 uv, float cellSize, float grooveWidth, uint seed )
{
    const float2    scaled       = uv / max( cellSize, kDerivativeEpsilon );
    const float2    cellDistance = SurfaceFunction::computeCellDistance( scaled, seed );
    MaterialPattern result;
    result._groove       = 1.0f - smoothstep( grooveWidth * 0.5f, grooveWidth + 0.02f, cellDistance.y );
    result._cell         = floor( scaled );
    result._edgeDistance = cellDistance.y;
    return result;
}

/** @brief 대리석 결(0..1, 1 = 결 한가운데) — 노이즈로 휜 사인 띠. @p sharpness 가 클수록 결이 가늘다. */
static float SurfaceFunction::computeVeins( float3 position, float scale, float sharpness )
{
    const float3 scaled     = position / max( scale, kDerivativeEpsilon );
    const float  turbulence = SurfaceFunction::computeFbm( scaled, 4u ) * 6.0f;
    const float  wave       = abs( sin( ( scaled.x + scaled.y * 0.5f + turbulence ) * 3.14159f ) );
    return pow( saturate( 1.0f - wave ), max( sharpness, 1.0f ) );
}

/** @brief 줄무늬(0..1) — 주파수 @p frequency(UV 단위당 줄 수), @p skew 는 v 에 따라 줄을 기울인다(밧줄 꼬임 · 골판지 · 고무 홈 · 헤어라인). */
static float SurfaceFunction::computeStripes( float2 uv, float frequency, float skew )
{
    return 0.5f + 0.5f * sin( ( uv.x + uv.y * skew ) * frequency * 6.28318f );
}

/** @brief 육각 격자 경계까지의 거리(0 = 경계, 0.5 = 칸 가운데) — 역장 무늬. */
static float SurfaceFunction::computeHexEdge( float2 uv )
{
    const float2 ratio     = float2( 1.0f, 1.7320508f );
    const float2 halfRatio = ratio * 0.5f;
    const float2 a         = fmod( abs( uv ), ratio ) - halfRatio;
    const float2 b         = fmod( abs( uv ) + halfRatio, ratio ) - halfRatio;
    const float2 nearer    = dot( a, a ) < dot( b, b ) ? a : b;
    const float2 folded    = abs( nearer );
    return 0.5f - max( dot( folded, normalize( ratio ) ), folded.x );
}

/**
 * @brief 절차 높이 @p height 로 노멀을 기울인다(픽셀 미분 범프 — Mikkelsen 2010 "Bump Mapping Unparametrized Surfaces"). 탄젠트 없이 줄눈 · 균열 · 칩을 돋운다.
 * @details 픽셀 단계에서만 쓴다(ddx · ddy). @p strength 는 높이 1 이 몇 m 인지다.
 */
static float3 SurfaceFunction::perturbNormalByHeight( float3 normal, float3 position, float height, float strength )
{
    const float3 positionDx  = ddx( position );
    const float3 positionDy  = ddy( position );
    const float  heightDx    = ddx( height ) * strength;
    const float  heightDy    = ddy( height ) * strength;
    const float3 crossY      = cross( positionDy, normal );
    const float3 crossX      = cross( normal, positionDx );
    const float  determinant = dot( positionDx, crossY );
    const float3 gradient    = sign( determinant ) * ( heightDx * crossY + heightDy * crossX );
    const float3 bumped      = max( abs( determinant ), kDerivativeEpsilon * kDerivativeEpsilon ) * normal - gradient;
    return normalize( bumped + normal * kDerivativeEpsilon );
}

/** @brief 화면 미분으로 잰 곡률(1/m 근사) — 노멀이 위치에 비해 빨리 바뀌는 곳(둥근 모서리)이 크다. 단단한 모서리(정점이 갈린 노멀)는 잡지 못한다. */
static float SurfaceFunction::computeCurvature( float3 normal, float3 position )
{
    return length( fwidth( normal ) ) / max( length( fwidth( position ) ), kDerivativeEpsilon );
}

// ------------------------------------------------------------------------------
// 마모 · 때 · 녹 · 변색
// ------------------------------------------------------------------------------

/** @brief 모서리 마모 · 칠 벗겨짐(0..1) — 곡률이 큰 곳과 노이즈 문턱이 만나는 자리. @p amount 0 이면 없고 1 이면 넓다. 칩은 가장자리가 날카롭다. */
static float SurfaceFunction::computeEdgeWearMask( float3 position, float3 normal, float amount, float scale )
{
    const float curvature = saturate( SurfaceFunction::computeCurvature( normal, position ) * 0.15f );
    const float chips     = SurfaceFunction::computeFbm( position / max( scale, kDerivativeEpsilon ), 4u );
    const float wear      = chips + curvature * 0.6f + amount - 1.0f;
    return amount > 0.0f ? smoothstep( 0.0f, 0.06f, wear ) : 0.0f;
}

/** @brief 녹(0..1) — 노이즈 반점과 아래로 흘러내린 줄(y 로 늘인 노이즈). 위를 보는 면에 물이 고여 더 슨다. */
static float SurfaceFunction::computeRustMask( float3 position, float3 normal, float amount, float scale )
{
    const float3 scaled  = position / max( scale, kDerivativeEpsilon );
    const float  patches = SurfaceFunction::computeFbm( scaled, 5u );
    const float  streaks = SurfaceFunction::computeValueNoise( scaled * float3( 4.0f, 0.35f, 4.0f ) );
    const float  pooling = saturate( normal.y ) * 0.15f;
    const float  rust    = patches * 0.7f + streaks * 0.3f + pooling + amount - 1.0f;
    return amount > 0.0f ? smoothstep( 0.0f, 0.15f, rust ) : 0.0f;
}

/** @brief 때 · 먼지(0..1) — 위를 보는 면에 쌓이고 아래를 보는 면엔 튄 흙이 붙는다. */
static float SurfaceFunction::computeDirtMask( float3 position, float3 normal, float amount, float scale )
{
    const float noiseValue = SurfaceFunction::computeFbm( position / max( scale, kDerivativeEpsilon ), 4u );
    const float facing     = saturate( normal.y ) * 0.3f + saturate( -normal.y ) * 0.2f;
    const float dirt       = noiseValue * 0.8f + facing + amount - 1.0f;
    return amount > 0.0f ? smoothstep( 0.0f, 0.3f, dirt ) : 0.0f;
}

/** @brief 은 변색(0..1) — 손이 닿아 닦이는 볼록한 곳(곡률 큼)은 밝게 남고 오목 · 평평한 곳에 황화막이 낀다. */
static float SurfaceFunction::computeTarnishMask( float3 position, float3 normal, float amount, float scale )
{
    const float rubbed     = saturate( SurfaceFunction::computeCurvature( normal, position ) * 0.1f );
    const float noiseValue = SurfaceFunction::computeFbm( position / max( scale, kDerivativeEpsilon ), 3u );
    const float tarnish    = noiseValue * 0.6f - rubbed * 0.5f + amount - 0.5f;
    return amount > 0.0f ? smoothstep( 0.0f, 0.35f, tarnish ) : 0.0f;
}

// ------------------------------------------------------------------------------
// 날씨
// ------------------------------------------------------------------------------

/** @brief 젖음 — 다공성 @p porosity(흙 · 벽돌 1, 금속 · 유약 0)만큼 어두워지고, 젖음 @p wetness 만큼 번들거린다(Lagarde "Water drop" 의 2 단계). */
static void SurfaceFunction::applyWetness( inout float3 inoutAlbedo, inout float inoutRoughness, float porosity, float wetness )
{
    const float wet = saturate( wetness );
    inoutAlbedo *= lerp( 1.0f, kWetAlbedoScale, wet * saturate( porosity ) );
    inoutRoughness = lerp( inoutRoughness, min( inoutRoughness, kWetRoughness ), wet );
}

/**
 * @brief 이 자리가 비를 맞는 정도(1 = 트인 하늘, 0 = 지붕 아래)입니다 — 비 가림 맵(위에서 내려다본 깊이)과 견준다. 맵이 없거나 맵 밖이면 1 입니다.
 * @details 노멀 쪽으로 조금 띄운 점을 읽어 벽이 제 윗면에 가려지지 않는다. 텍셀 둘레 넷을 견줘 처마 선을 흐린다.
 *          웹은 단계 텍스처 한도가 16 이라 읽지 않는다(품질도 맵을 끈다 — Config/Platform/Web).
 */
static float SurfaceFunction::computeRainExposure( float3 position, float3 normal )
{
    float exposure = 1.0f;
#if !defined( SW_STAGE_TEXTURE_LIMIT_16 )
    SW_BRANCH if ( g_RainOcclusionParams.w > 0.0f && g_RainOcclusionIndex != kInvalidIndex )
    {
        const float3 ndc     = mul( float4( position + normal * g_RainOcclusionParams.y, 1.0f ), g_RainOcclusionViewProj ).xyz; // 정사영이라 w 가 1 이다
        const float2 uv      = ndc.xy * float2( 0.5f, -0.5f ) + 0.5f;
        const float  depth   = ndc.z - g_RainOcclusionParams.x;
        const bool   bInside = all( uv >= 0.0f ) && all( uv <= 1.0f ) && ndc.z >= 0.0f && ndc.z <= 1.0f;
        float        open    = 0.0f;
        SW_UNROLL for ( int tap = 0; tap < 4; ++tap )
        {
            const float2 offset = float2( ( tap % 2 ) - 0.5f, ( tap / 2 ) - 0.5f ) * ( 1.5f * g_RainOcclusionParams.z );
            open += ( depth <= Bindless::sampleIndexLevelZero( SW_ENGINE_ROLE( RainOcclusion ), uv + offset ).r ) ? 0.25f : 0.0f;
        }
        exposure = bInside ? open : 1.0f;
    }
#endif
    return exposure;
}

/** @brief 웅덩이 마스크(0..1) — 평평하고 위를 보는 면의 낮은 노이즈 자리부터 찬다. @p amount 가 클수록 넓다. */
static float SurfaceFunction::computePuddleMask( float3 position, float3 normal, float amount, float scale )
{
    const float level  = smoothstep( 0.92f, 0.99f, normal.y );
    const float hollow = 1.0f - SurfaceFunction::computeFbm( position / max( scale, kDerivativeEpsilon ), 3u );
    const float fill   = hollow + amount - 1.0f;
    return amount > 0.0f ? level * smoothstep( 0.0f, 0.08f, fill ) : 0.0f;
}

/** @brief 웅덩이 물막 — 거의 거울(거칠기 0.03), 바닥은 어둡고, 노멀은 평평하게(물 표면) 펴진다. 금속도 물에 덮인 만큼 유전체다. */
static void SurfaceFunction::applyPuddle( inout float3 inoutAlbedo, inout float inoutRoughness, inout float inoutMetallic, inout float3 inoutNormal, float puddle )
{
    const float water = saturate( puddle );
    inoutAlbedo *= lerp( 1.0f, kPuddleAlbedoScale, water );
    inoutRoughness = lerp( inoutRoughness, kPuddleRoughness, water );
    inoutMetallic  = lerp( inoutMetallic, 0.0f, water );
    inoutNormal    = normalize( lerp( inoutNormal, float3( 0.0f, 1.0f, 0.0f ), water ) );
}

/**
 * @brief 빗방울 링의 수면 기울기(dh/dx, dh/dz) — 칸(kRippleCellSize m)마다 빗방울 하나가 제 위상으로 떨어져 링이 퍼지고 사라진다.
 * @details 칸에 빗방울이 있을 확률이 비 세기 @p rain 이라 0 이면 기울기가 0 이다(물결이 꺼진다). 링은 한 주기 사인이고 퍼질수록 약해진다.
 *          @p place 는 월드 xz(m), @p time 은 초다. 반복 횟수가 상수라 모든 백엔드에서 펼쳐진다(동적 반복 없음).
 */
static float2 SurfaceFunction::computeRainRippleSlope( float2 place, float time, float rain )
{
    float2 slope = float2( 0.0f, 0.0f );
    [unroll] for ( uint layer = 0u; layer < kRippleLayerCount; ++layer )
    {
        const float2 cellPosition = place / kRippleCellSize + float( layer ) * 0.5f;
        const int2   cell         = int2( floor( cellPosition ) );
        const uint   hash         = SurfaceFunction::hashCell( int3( cell, int( layer ) ) );
        const uint   hashCenter   = SurfaceFunction::mixHash( hash );
        const float2 center       = 0.3f + 0.4f * float2( SurfaceFunction::hashToUnit( hash ), SurfaceFunction::hashToUnit( hashCenter ) );
        const float  phase        = frac( time * kRippleRate + SurfaceFunction::hashToUnit( SurfaceFunction::mixHash( hashCenter ) ) );
        const float  drop         = SurfaceFunction::hashToUnit( SurfaceFunction::mixHash( hash ^ kTileHashSalt ) ) < rain ? 1.0f : 0.0f;
        const float2 toDrop       = frac( cellPosition ) - center;
        const float  distance     = length( toDrop );
        const float  ring         = ( distance - phase * kRippleMaxRadius ) * kRippleWaveNumber;
        const float  band         = saturate( 1.0f - abs( ring ) / kPi ); // 한 주기 밖은 0
        const float  fade         = ( 1.0f - phase ) * ( 1.0f - phase );
        slope += toDrop / max( distance, kDerivativeEpsilon ) * ( sin( clamp( ring, -kPi, kPi ) ) * band * fade * drop );
    }
    return slope * kRippleStrength;
}

/** @brief 웅덩이(@p puddle)에 빗방울 링을 얹는다 — 물이 고인 만큼 노멀이 링의 기울기로 기운다. 비가 없거나 웅덩이가 없으면 그대로다. */
static void SurfaceFunction::applyRainRipples( inout float3 inoutNormal, float2 place, float puddle, float time, float rain )
{
    if ( rain > 0.0f && puddle > 0.0f ) // 맑은 날 · 마른 땅은 노멀을 다시 정규화하지 않는다(비 없는 그림이 비트까지 그대로다)
    {
        const float2 slope = SurfaceFunction::computeRainRippleSlope( place, time, rain ) * saturate( puddle );
        inoutNormal        = normalize( inoutNormal + float3( -slope.x, 0.0f, -slope.y ) );
    }
}

/** @brief 눈 덮임(0..1) — 위를 보는 정도와 양 @p amount, 설선 @p snowLine(m) 위에서 쌓인다. 가장자리는 노이즈로 깨진다. */
static float SurfaceFunction::computeSnowMask( float3 position, float3 normal, float amount, float snowLine )
{
    const float facing   = saturate( normal.y );
    const float altitude = saturate( ( position.y - snowLine ) / 2.0f + 0.5f );
    const float breakup  = SurfaceFunction::computeValueNoise( position * 1.7f ) * 0.25f;
    const float cover    = facing - ( 1.0f - amount ) * 0.9f + breakup - 0.1f;
    return amount > 0.0f ? smoothstep( 0.0f, 0.12f, cover ) * altitude : 0.0f;
}

/** @brief 눈을 얹는다 — 흰 비금속, 거칠기 0.65, 노멀은 위로 조금 부드러워진다(눈이 굴곡을 메운다). */
static void SurfaceFunction::applySnow( inout float3 inoutAlbedo, inout float inoutRoughness, inout float inoutMetallic, inout float3 inoutNormal, float snow )
{
    const float cover = saturate( snow );
    inoutAlbedo       = lerp( inoutAlbedo, kSnowColor, cover );
    inoutRoughness    = lerp( inoutRoughness, kSnowRoughness, cover );
    inoutMetallic     = lerp( inoutMetallic, 0.0f, cover );
    inoutNormal       = normalize( lerp( inoutNormal, float3( 0.0f, 1.0f, 0.0f ), cover * 0.5f ) );
}

/**
 * @brief 반짝이(눈 결정 · 서리 · 운모) — 격자 칸 가운데 일부(밀도 @p density 칸/m, 양 @p amount)를 매끈한 작은 거울로 만들고 노멀을 해시 방향으로 기울인다.
 * @details 빛 · 시선을 따로 보지 않는다 — 기본 PBR 의 정반사가 기운 거울 칸에서 해 방향과 맞을 때 반짝인다(카메라가 움직이면 다른 칸이 빛난다).
 */
static void SurfaceFunction::applySparkle( inout float inoutRoughness, inout float3 inoutNormal, float3 position, float density, float amount )
{
    const int3   cell = int3( floor( position * density ) );
    const uint   hash = SurfaceFunction::hashCell( cell );
    const bool   bLit = SurfaceFunction::hashToUnit( hash ) < saturate( amount );
    const float3 tilt = float3( SurfaceFunction::hashToUnit( SurfaceFunction::mixHash( hash ) ), SurfaceFunction::hashToUnit( SurfaceFunction::mixHash( hash + 1u ) ),
                                SurfaceFunction::hashToUnit( SurfaceFunction::mixHash( hash + 2u ) ) ) *
                            2.0f -
                        1.0f;
    inoutNormal    = bLit ? normalize( inoutNormal + tilt * kSparkleTiltScale ) : inoutNormal;
    inoutRoughness = bLit ? kSparkleRoughness : inoutRoughness;
}

// ------------------------------------------------------------------------------
// 헤어라인 결 — 하이라이트는 셰이딩 모델(파일 머리)
// ------------------------------------------------------------------------------

/**
 * @brief 헤어라인(브러시드 금속) 거칠기 — 한 방향으로 늘인 고주파 줄을 거칠기에 새긴다(결 무늬).
 * @details 결 방향으로 늘어난 반사는 Anisotropic 셰이딩 모델의 비등방 GGX 엽이 낸다 — 이 함수는 결 무늬만이다.
 */
static float SurfaceFunction::computeBrushedRoughness( float roughness, float2 uv, float anisotropy, float frequency )
{
    const float streak = SurfaceFunction::computeValueNoise( float3( uv.x * frequency, uv.y * 2.0f, 0.0f ) );
    return saturate( roughness + ( streak - 0.5f ) * 0.25f * saturate( anisotropy ) );
}

// ------------------------------------------------------------------------------
// 장치
// ------------------------------------------------------------------------------

/** @brief 프레넬 테두리(0..1) — 시선과 노멀이 비스듬할수록 1. @p power 가 클수록 가장자리만. */
static float SurfaceFunction::computeFresnel( float3 normal, float3 toView, float power )
{
    return pow( saturate( 1.0f - abs( dot( normal, toView ) ) ), max( power, kDerivativeEpsilon ) );
}

/** @brief 주사선(0..1) — 월드 y 를 따라 흐르는 가는 밝은 줄(홀로그램). */
static float SurfaceFunction::computeScanlines( float3 position, float density, float speed, float time )
{
    const float wave = frac( position.y * density - time * speed );
    return smoothstep( 0.0f, 0.15f, wave ) * ( 1.0f - smoothstep( 0.35f, 0.5f, wave ) );
}

/**
 * @brief 흐름 — 같은 텍스처를 반 주기 어긋난 두 위상으로 흐름 @p flow(UV/s) 방향으로 밀고 위상이 되감기는 순간을 서로 가린다(Valve 2010 흐름 맵).
 */
static float4 SurfaceFunction::sampleFlow( uint textureIndex, float2 uv, float2 flow, float time )
{
    const float  phaseA  = frac( time );
    const float  phaseB  = frac( time + 0.5f );
    const float4 sampleA = MaterialTexture::sampleIndex( textureIndex, uv - flow * phaseA );
    const float4 sampleB = MaterialTexture::sampleIndex( textureIndex, uv - flow * phaseB + 0.5f );
    const float  blend   = abs( phaseA * 2.0f - 1.0f );
    return lerp( sampleA, sampleB, blend );
}

// ------------------------------------------------------------------------------
// 시차 · 디테일
// ------------------------------------------------------------------------------

/**
 * @brief 시차 오클루전 매핑(POM) — 높이 맵 @p heightMap(R, 1 = 위)을 시선 따라 걸어 처음 파고드는 자리의 UV 를 낸다(언리얼 ParallaxOcclusionMapping 노드 · 유니티 HDRP Pixel Displacement).
 * @details @p tangentView 는 탄젠트 공간의 표면 → 카메라 단위 벡터다(normal_map.hlsli 의 computeTangentView). @p heightRatio 는 높이 1 의 깊이(UV 단위, 언리얼 Height Ratio)이고,
 *          @p referencePlane 은 메시 면에 놓이는 높이다(변위의 _displacementMidLevel 과 같은 뜻 — 위는 솟고 아래는 패인다). 걸음 수는 정면 @p minSteps, 스치는 각 @p maxSteps 사이이고
 *          kParallaxStepCap(품질 Low · Medium 8)을 넘지 않는다. 마지막 두 표본을 직선으로 이어 계단을 없앤다. 자기 그림자는 없다(값싼 판 — 그림자 패스도 POM 을 하지 않는다).
 *          반복 안에서 밉을 고르지 못하니 @p uvDx · @p uvDy(원래 UV 의 화면 미분)로 읽는다 — 미분은 머티리얼 값 분기 밖에서 구한다(WGSL 은 비균일 흐름의 미분을 거절한다).
 */
static float2 SurfaceFunction::computeParallaxOcclusionUV( uint heightMap, float2 uv, float2 uvDx, float2 uvDy, float3 tangentView, float heightRatio, float referencePlane,
                                                           float minSteps, float maxSteps )
{
    // 이미지 v 는 바이탄젠트의 반대 방향이다(cross( N, T ) × w = -dP/dv — 노멀 맵 +Y 와 같은 축).
    const float2 shift     = float2( tangentView.x, -tangentView.y ) / max( tangentView.z, kParallaxMinViewZ ) * heightRatio;
    const float  stepCount = clamp( round( lerp( maxSteps, minSteps, saturate( tangentView.z ) ) ), 1.0f, float( kParallaxStepCap ) );
    const float  layer     = 1.0f / stepCount;
    const float2 uvStep    = shift * layer;
    // 맨 위(높이 1)에서 들어오는 자리는 메시 UV 에서 시선 쪽으로 (1 - 기준면) 만큼 앞이다.
    float2 currentUV            = uv + shift * saturate( 1.0f - referencePlane );
    float  rayDepth             = 0.0f;
    float  surfaceDepth         = 1.0f - MaterialTexture::sampleGrad( heightMap, currentUV, uvDx, uvDy ).r;
    float  previousRayDepth     = rayDepth;
    float  previousSurfaceDepth = surfaceDepth;
    SW_LOOP_ON_FXC for ( uint step = 0u; step < kParallaxStepCap; ++step )
    {
        if ( rayDepth >= surfaceDepth || float( step ) >= stepCount )
            break;
        previousRayDepth     = rayDepth;
        previousSurfaceDepth = surfaceDepth;
        currentUV -= uvStep;
        rayDepth += layer;
        surfaceDepth = 1.0f - MaterialTexture::sampleGrad( heightMap, currentUV, uvDx, uvDy ).r;
    }
    const float after  = surfaceDepth - rayDepth; // 파고든 뒤(0 이하)
    const float before = previousSurfaceDepth - previousRayDepth;
    const float denom  = after - before;
    const float back   = abs( denom ) > kDerivativeEpsilon ? saturate( after / denom ) : 0.0f;
    return currentUV + uvStep * back;
}

/** @brief 디테일 알베도 — 디테일 맵(선형, 0.5 가 중립)을 두 배로 곱해 @p strength 만큼 섞는다(언리얼 DetailTexturing · 유니티 HDRP Detail Map 의 알베도 칸). */
static float3 SurfaceFunction::blendDetailAlbedo( float3 albedo, float3 detail, float strength )
{
    return albedo * lerp( float3( 1.0f, 1.0f, 1.0f ), detail * 2.0f, saturate( strength ) );
}

/**
 * @brief 탄젠트 공간 노멀 둘의 RNM 섞기(Barré-Brisebois · Hill 2012 "Blending in Detail") — 바탕 노멀 위에 디테일 노멀을 얹은 탄젠트 공간 단위 노멀.
 * @details 두 입력 모두 탄젠트 공간 단위 벡터다. 선형 섞기 · UDN 과 달리 디테일이 바탕의 기울기를 따라 돈다(유니티 HDRP Detail Map 과 같은 식).
 */
static float3 SurfaceFunction::blendNormalRNM( float3 baseNormal, float3 detailNormal )
{
    const float3 lifted  = baseNormal + float3( 0.0f, 0.0f, 1.0f );
    const float3 flipped = detailNormal * float3( -1.0f, -1.0f, 1.0f );
    return normalize( lifted * dot( lifted, flipped ) / max( lifted.z, kDerivativeEpsilon ) - flipped );
}

#endif // SW_ENGINE_MATERIALFUNCTIONS_HLSLI
