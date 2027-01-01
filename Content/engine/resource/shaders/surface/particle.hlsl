// particle.hlsl — 파티클 빌보드 · 띠(VFX). 인스턴스 하나 = 사각형 하나이고, 모서리 여섯을 SV_VertexID 로 만든다(동적 정점 버퍼가 없다 — canvas.hlsl 과 같은 방식).
// 방출기 하나가 그리기 하나다. 입자 원소는 C++ GPUParticle(Engine/Rendering/VFX/GPUParticle.h)과 같은 배치이고, 좌표는 시뮬레이션 공간이라 루트 상수의 방출기 행렬로 옮긴다.
// 빌보드: 인스턴스 = 입자. 정렬(C++ VFXSpriteAlignment)은 셋이다. 카메라를 보거나(화면 x · y 축의 월드 방향을 g_InvViewProj 로 입자 깊이에서 되돌려 구한다 — 원근 · 직교 모두),
//         화면에 비친 속도 방향으로 늘이거나, 월드 위쪽을 보는 바닥 평면이다.
// 띠: 인스턴스 = 이웃 입자 둘(태어난 순서로 놓여 있다 — vfx_simulate.hlsl)을 잇는 마디. 폭은 입자 크기이고, 마디 방향과 시선의 외적으로 편다.
// 출력은 프리멀티플라이 알파다(PSO _bPremultipliedAlpha — One/InvSourceAlpha). 더하기 블렌드는 알파를 0 으로 내서 같은 PSO 로 그린다.
// 패스가 속도 · 반응 마스크를 선언하면(SW_PASS_REACTIVE, TAA 파이프라인) 둘째 · 셋째 타깃을 더 낸다(TranslucentHistory).
// 정렬 모드가 있는 방출기(C++ VFXSortMode)는 순서 목록(g_SwParticleOrder)의 이 뷰 구간으로 입자를 고른다 — 입자 데이터는 옮기지 않는다(언리얼 나이아가라의 정렬 인덱스 버퍼와 같다).
// 방출기마다의 값(입자 수 · 플립북 · 소프트 파티클 · 속도 늘임)은 그리기 기록(g_SwParticleDraws)에 있고 루트 상수는 그 번호만 싣는다(언리얼 Niagara 스프라이트 정점 팩토리의 유니폼 버퍼 자리).

// 이 셰이더는 루트 상수 블록을 직접 선언한다(binding.hlsli 의 그래픽스 블록 g_SwMaterialCount 대신).
#define SW_OWN_ROOT_CONSTANTS 1
// 머티리얼 텍스처 칸을 빌려 쓰는 비머티리얼 셰이더 — 칸 0 하나(VFXParticleRenderer)(에뮬이 이 칸만 남긴다, binding_texture.hlsli SW_MATERIAL_TEXTURE_SLOT_LIMIT).
#if !defined( MATERIAL_TEXTURE_COUNT )
    #define MATERIAL_TEXTURE_COUNT 1
#elif MATERIAL_TEXTURE_COUNT != 1
    #error "MATERIAL_TEXTURE_COUNT from the compile defines differs from this shader's material texture slots"
#endif
#include "binding/binding.hlsli"
#include "shared/effects/vfx_simulate.h" // 입자 원소 GPUParticle · 그리기 기록 ParticleDrawData(C++ 와 함께 컴파일하는 선언)
#include "sky/scene_fog.hlsli"

SW_DECLARE_STRUCTURED_BUFFER( GPUParticle, g_SwParticles, SW_SLOT_PASS_SRV );
SW_DECLARE_STRUCTURED_BUFFER( uint, g_SwParticleOrder, SW_SLOT_PARTICLE_ORDER_SRV ); // 입자 번호 순서 목록(vfx_particle_sort.hlsl 이 뷰마다 쓴다)
// 입자 셰이더는 머티리얼 데이터 버퍼(g_SwMaterials)를 쓰지 않아 그 칸(t5)에 그리기 기록을 건다.
SW_DECLARE_STRUCTURED_BUFFER( ParticleDrawData, g_SwParticleDraws, SW_SLOT_MATERIAL_BUFFER );

// 선언은 C++ VFXParticleRenderer 와 함께 쓴다. 벡터 칸(열 셋)은 16 바이트 경계에서 시작해 DX12 루트 상수 · Vulkan 푸시 상수 · UBO 에뮬의 채움 규칙이 같다.
#include "shared/common/root_constant_blocks.h"
SW_ROOT_CONSTANTS_BEGIN
{
    ParticleRootConstants g_Root;
};
SW_ROOT_CONSTANTS_END

// 방출기 행렬의 열 @p index(0..2). C++ 가 실수 비트로 싣는다.
float4 loadWorldColumn( uint index )
{
    return asfloat( SW_ROOT( g_Root )._worldColumn[index] );
}

static const uint kParticleFlagAdditive = SW_PARTICLE_FLAG_ADDITIVE; // 더하기 — 알파를 0 으로 낸다
static const uint kParticleFlagRibbon   = SW_PARTICLE_FLAG_RIBBON;   // 띠 — 인스턴스가 이웃 입자 둘을 잇는 마디다
// 정렬 값(C++ VFXSpriteAlignment 와 같은 정의).
static const uint kParticleAlignmentFaceCamera      = SW_PARTICLE_ALIGNMENT_FACE_CAMERA;
static const uint kParticleAlignmentVelocityStretch = SW_PARTICLE_ALIGNMENT_VELOCITY_STRETCH;
static const uint kParticleAlignmentHorizontal      = SW_PARTICLE_ALIGNMENT_HORIZONTAL;

// 이 방출기의 그리기 기록. 번호는 기록 수 안으로 자른다(잘못된 번호가 백엔드마다 다른 범위 밖 결과를 내지 않게).
ParticleDrawData loadDraw()
{
    const uint drawCount = SW_ROOT( g_Root )._drawCount;
    return g_SwParticleDraws[drawCount == 0u ? 0u : min( SW_ROOT( g_Root )._draw, drawCount - 1u )];
}

uint getAlignment()
{
    return ParticleFlagPacking::unpackAlignment( SW_ROOT( g_Root )._flags );
}

// 인스턴스 번호 → 이 방출기의 입자 번호. 순서 구간이 있으면 그 구간의 칸을, 없으면 인스턴스 번호를 그대로 쓴다.
// 순서 구간은 방출기 입자 수만큼이라 인스턴스 번호가 입자 수 안일 때만 읽는다 — 밖이면 그 번호를 그대로 돌려 loadParticle 이 거른다.
uint resolveParticleIndex( ParticleDrawData draw, uint instanceID )
{
    const uint orderStart = ParticleFlagPacking::unpackOrderStart( SW_ROOT( g_Root )._flags ); // 첫 칸 + 1, 0 이면 순서 없음
    uint       particle   = instanceID;
    if ( orderStart != 0u && instanceID < draw._particleCount )
        particle = g_SwParticleOrder[orderStart - 1u + instanceID];
    return particle;
}

// 이 방출기의 입자 하나(@p local). 범위 밖이면 크기 0 입자다(넓이 없는 사각형) — 검사와 읽기가 한 곳이다(DX12 루트 SRV 는 경계 검사가 없다).
GPUParticle loadParticle( ParticleDrawData draw, uint local )
{
    const bool  bValid = local < draw._particleCount;
    GPUParticle particle;
    particle._positionSize = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    particle._color        = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    particle._rotationLife = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    particle._velocity     = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    if ( bValid )
        particle = g_SwParticles[draw._particleFirst + local];
    return particle;
}

// 방출기 행렬의 최대 축 배율 — 입자 크기에 곱한다(C++ float4x4::getMaximumAxisLength 과 같은 식). 행벡터 규약이라 축 i 는 세 열의 i 번째 성분이다.
// 루트 상수 16 칸이 다 차서 배율을 칸으로 받지 않고 열에서 다시 구한다.
float computeEmitterSizeScale()
{
    const float4 column0 = loadWorldColumn( 0u );
    const float4 column1 = loadWorldColumn( 1u );
    const float4 column2 = loadWorldColumn( 2u );
    const float3 axisX   = float3( column0.x, column1.x, column2.x );
    const float3 axisY   = float3( column0.y, column1.y, column2.y );
    const float3 axisZ   = float3( column0.z, column1.z, column2.z );
    return sqrt( max( dot( axisX, axisX ), max( dot( axisY, axisY ), dot( axisZ, axisZ ) ) ) );
}

struct PSInput
{
    float4                 _position      : SV_POSITION;
    float4                 _color         : COLOR0;
    float2                 _uv            : TEXCOORD0; // 플립북 이번 프레임 칸의 UV
    nointerpolation float4 _subImage      : TEXCOORD1; // xy = 다음 프레임 칸의 UV 에서 이번 칸의 UV 를 뺀 값, z = 다음 프레임 섞기 비율(0 = 섞지 않음), w = 소프트 파티클 거리(m)
    float3                 _worldPosition : TEXCOORD2; // 소프트 파티클이 장면 깊이와 견주는 자리
#if defined( SW_PASS_REACTIVE )
    float4 _currentClip  : TEXCOORD3; // 화면 속도의 이번 · 지난 클립 위치(SV_POSITION 은 픽셀 단계에서 화면 좌표다)
    float4 _previousClip : TEXCOORD4;
#endif
};

struct PSOutput
{
    float4 _color : SV_TARGET0;
#if defined( SW_PASS_REACTIVE )
    float4 _velocity : SV_TARGET1; // TranslucentHistory::packVelocity
    float4 _reactive : SV_TARGET2; // TranslucentHistory::packReactive
#endif
};

static const float2 kCornerTable[6] = { float2( -0.5f, 0.5f ), float2( 0.5f, 0.5f ), float2( -0.5f, -0.5f ),
                                        float2( 0.5f, 0.5f ), float2( 0.5f, -0.5f ), float2( -0.5f, -0.5f ) };

// 화면 축 방향을 구할 때 NDC 에서 비켜 보는 거리 — 깊이 정밀도가 받쳐 주는 한 작게.
static const float kAxisProbeNdc = 0.01f;
// 속도 늘임에서 방향을 정하지 못하는 화면 속력(NDC/s) — 그 아래는 카메라를 보는 사각형으로 그린다.
static const float kMinScreenSpeed = 1e-5f;
// 소프트 파티클: 장면 깊이가 입자보다 앞인지 견줄 때의 여유(장치 깊이) — water.hlsl 과 같은 값.
static const float kSoftDepthCompareBias = 1e-6f;

float3 unprojectNdc( float2 ndc, float deviceDepth )
{
    const float4 world = mul( float4( ndc, deviceDepth, 1.0f ), g_InvViewProj );
    return world.xyz / world.w;
}

// 시뮬레이션 공간 점을 월드로 옮긴다(루트 상수의 열 셋).
float3 toWorld( float3 localPosition )
{
    const float4 local = float4( localPosition, 1.0f );
    return float3( dot( local, loadWorldColumn( 0u ) ), dot( local, loadWorldColumn( 1u ) ), dot( local, loadWorldColumn( 2u ) ) );
}

// 시뮬레이션 공간 방향을 월드로 옮긴다(이동 없이 열 셋의 xyz).
float3 toWorldDirection( float3 localDirection )
{
    return float3( dot( localDirection, loadWorldColumn( 0u ).xyz ), dot( localDirection, loadWorldColumn( 1u ).xyz ), dot( localDirection, loadWorldColumn( 2u ).xyz ) );
}

// 플립북(서브 UV) — 사각형 UV(0..1)를 이번 프레임 칸으로 줄이고, 다음 칸까지의 UV 차와 섞기 비율을 함께 낸다(언리얼 SubUV · 유니티 Texture Sheet Animation).
// 프레임은 수명 비율 × 칸 수이고 마지막 칸에서 멈춘다. 칸은 왼쪽 위부터 행 우선이다. 섞기 비율은 프레임의 소수부다(마지막 칸은 섞을 다음이 없어 0).
float2 computeSubImageUV( ParticleDrawData draw, float2 quadUV, float lifeRatio, out float3 outNext )
{
    const uint   columns    = max( draw._subImageColumns, 1u );
    const uint   rows       = max( draw._subImageRows, 1u );
    const uint   frameCount = columns * rows;
    const float  frame      = saturate( lifeRatio ) * (float)frameCount;
    const uint   current    = min( (uint)frame, frameCount - 1u );
    const uint   next       = min( current + 1u, frameCount - 1u );
    const float2 cellSize   = float2( 1.0f / (float)columns, 1.0f / (float)rows );
    const float2 cellStart  = float2( (float)( current % columns ), (float)( current / columns ) ) * cellSize;
    const float2 nextStart  = float2( (float)( next % columns ), (float)( next / columns ) ) * cellSize;
    const float  blend      = ( draw._subImageBlend != 0u && next != current ) ? frac( frame ) : 0.0f;
    outNext                 = float3( nextStart - cellStart, blend );
    return cellStart + quadUV * cellSize;
}

// 화면 속도의 두 클립 위치를 채운다(@p output 의 _position · _worldPosition 을 정한 뒤). 지난 자리는 이번 모서리를 이번 프레임에 나아간 만큼(속도 × 시뮬레이션 시간) 되돌린 곳이다.
// shortcut: 방출기 자체의 이동(로컬 공간) · 크기 · 회전 변화는 속도에 없다(반응 마스크가 잔상을 막는다). 로컬 방출기의 잔상이 보이면 지난 방출기 행렬을 그리기 기록에 싣는다.
void writeVelocityClip( inout PSInput output, ParticleDrawData draw, GPUParticle particle )
{
#if defined( SW_PASS_REACTIVE )
    const float3 previousWorld = output._worldPosition - toWorldDirection( particle._velocity.xyz ) * draw._advancedSeconds;
    output._currentClip        = output._position;
    output._previousClip       = mul( float4( previousWorld, 1.0f ), g_PreviousViewProj );
#endif
}

// 띠 마디 하나의 모서리. 모서리 표의 x(-0.5 · 0.5)가 마디의 앞 · 뒤 입자, y 가 폭의 양쪽이다.
PSInput ribbonVertex( ParticleDrawData draw, uint vertexID, uint instanceID )
{
    PSInput           output;
    const float2      corner    = kCornerTable[vertexID % 6u];
    const uint        endIndex  = corner.x < 0.0f ? 0u : 1u;
    const GPUParticle particle  = loadParticle( draw, instanceID + endIndex );
    const GPUParticle neighbour = loadParticle( draw, instanceID + 1u - endIndex );
    const float3      center    = toWorld( particle._positionSize.xyz );
    const float3      other     = toWorld( neighbour._positionSize.xyz );
    const float4      clip      = mul( float4( center, 1.0f ), g_ViewProj );
    output._color               = particle._color;
    output._uv                  = float2( particle._rotationLife.y, 0.5f - corner.y );
    output._subImage            = float4( 0.0f, 0.0f, 0.0f, 0.0f ); // 띠는 플립북 · 소프트 파티클을 쓰지 않는다(VFXEmitterDef::validate)
    output._worldPosition       = center;
    output._position            = float4( 2.0f, 2.0f, 2.0f, 1.0f ); // 카메라 뒤 — 반환은 끝에 한 번(FXC X4000)
    if ( clip.w > 1e-4f )
    {
        // 시선: 같은 화면 점의 다른 깊이로 되돌린 점과의 차(원근 · 직교 모두 같은 식). 마디 방향과의 외적이 폭 방향이다.
        const float2 ndc      = clip.xy / clip.w;
        const float  depth    = clip.z / clip.w;
        const float3 origin   = unprojectNdc( ndc, depth );
        const float3 viewRay  = unprojectNdc( ndc, depth * 0.5f ) - origin;
        const float3 along    = endIndex == 0u ? other - center : center - other;
        float3       side     = cross( along, viewRay );
        const float  sideSize = length( side );
        // 마디가 시선과 나란하면 폭 방향이 없다 — 화면 x 축으로 편다(넓이가 0 이 되지 않게).
        side                  = sideSize > 1e-6f ? side / sideSize : normalize( unprojectNdc( ndc + float2( kAxisProbeNdc, 0.0f ), depth ) - origin );
        const float  size     = particle._positionSize.w * computeEmitterSizeScale();
        const float3 world    = center + side * ( corner.y * size );
        output._worldPosition = world;
        output._position      = mul( float4( world, 1.0f ), g_ViewProj );
    }
    writeVelocityClip( output, draw, particle );
    return output;
}

// 빌보드 사각형의 두 축(월드)과 각 축의 길이 배율. 정렬마다 축을 고른다 — 늘이는 정렬만 길이 배율이 1 이 아니다.
void computeBillboardAxes( ParticleDrawData draw, GPUParticle particle, float3 center, float2 centerNdc, float centerDepth, float size, out float3 outRight, out float3 outUp,
                           out float2 outScale, out bool outRotates )
{
    const float3 origin  = unprojectNdc( centerNdc, centerDepth );
    outRight             = normalize( unprojectNdc( centerNdc + float2( kAxisProbeNdc, 0.0f ), centerDepth ) - origin );
    outUp                = normalize( unprojectNdc( centerNdc + float2( 0.0f, kAxisProbeNdc ), centerDepth ) - origin );
    outScale             = float2( 1.0f, 1.0f );
    outRotates           = true;
    const uint alignment = getAlignment();
    if ( alignment == kParticleAlignmentHorizontal )
    {
        // 월드 위쪽(+y)을 보는 평면 — 오른쪽은 월드 x, 위는 월드 -z(위에서 내려다볼 때 텍스처가 서 있게).
        outRight = float3( 1.0f, 0.0f, 0.0f );
        outUp    = float3( 0.0f, 0.0f, -1.0f );
    }
    else if ( alignment == kParticleAlignmentVelocityStretch )
    {
        // 화면에 비친 속도 방향이 사각형의 위(v)이고, 그 방향으로 속력 × 늘임만큼 길다(유니티 Stretched Billboard 의 Speed Scale). 회전은 쓰지 않는다(방향이 정한다).
        const float3 velocity   = toWorldDirection( particle._velocity.xyz );
        const float4 aheadClip  = mul( float4( center + velocity, 1.0f ), g_ViewProj );
        const float2 screenStep = aheadClip.w > 1e-4f ? aheadClip.xy / aheadClip.w - centerNdc : float2( 0.0f, 0.0f );
        const float  screenSize = length( screenStep );
        if ( screenSize > kMinScreenSpeed )
        {
            const float2 dir = screenStep / screenSize;
            const float3 up  = normalize( unprojectNdc( centerNdc + dir * kAxisProbeNdc, centerDepth ) - origin );
            outRight         = normalize( unprojectNdc( centerNdc + float2( dir.y, -dir.x ) * kAxisProbeNdc, centerDepth ) - origin );
            outUp            = up;
            outScale.y       = 1.0f + length( velocity ) * draw._velocityStretch / max( size, 1e-6f );
            outRotates       = false;
        }
    }
}

PSInput billboardVertex( ParticleDrawData draw, uint vertexID, uint instanceID )
{
    PSInput           output;
    const GPUParticle particle   = loadParticle( draw, resolveParticleIndex( draw, instanceID ) );
    const float3      center     = toWorld( particle._positionSize.xyz );
    const float4      centerClip = mul( float4( center, 1.0f ), g_ViewProj );
    const float2      corner     = kCornerTable[vertexID % 6u];
    float3            next;
    output._uv            = computeSubImageUV( draw, float2( corner.x + 0.5f, 0.5f - corner.y ), particle._rotationLife.y, next );
    output._subImage      = float4( next, draw._softFadeDistance );
    output._color         = particle._color;
    output._worldPosition = center;
    // 카메라 뒤(또는 눈 위)의 입자는 그리지 않는다 — 넓이 0 인 삼각형을 클립 밖에 둔다. 반환은 끝에 한 번(FXC X4000 — vfx_particle_sort 와 같은 까닭).
    output._position = float4( 2.0f, 2.0f, 2.0f, 1.0f );
    if ( centerClip.w > 1e-4f )
    {
        const float2 centerNdc   = centerClip.xy / centerClip.w;
        const float  centerDepth = centerClip.z / centerClip.w;
        const float  size        = particle._positionSize.w * computeEmitterSizeScale();
        float3       right;
        float3       up;
        float2       scale;
        bool         bRotates;
        computeBillboardAxes( draw, particle, center, centerNdc, centerDepth, size, right, up, scale, bRotates );
        const float  angle    = bRotates ? particle._rotationLife.x : 0.0f;
        const float2 rotated  = float2( corner.x * cos( angle ) - corner.y * sin( angle ), corner.x * sin( angle ) + corner.y * cos( angle ) ) * scale;
        const float3 world    = center + ( right * rotated.x + up * rotated.y ) * size;
        output._worldPosition = world;
        output._position      = mul( float4( world, 1.0f ), g_ViewProj );
    }
    writeVelocityClip( output, draw, particle );
    return output;
}

PSInput VSMain( uint vertexID : SV_VertexID, uint instanceID : SV_InstanceID )
{
    const ParticleDrawData draw = loadDraw();
    if ( ( SW_ROOT( g_Root )._flags & kParticleFlagRibbon ) != 0u )
        return ribbonVertex( draw, vertexID, instanceID );
    return billboardVertex( draw, vertexID, instanceID );
}

// 소프트 파티클 — 장면 깊이 사본(g_SceneDepthCopyIndex, water.hlsl 과 같은 길)으로 복원한 장면 자리까지의 거리가 @p fadeDistance 안이면 흐리게 한다(언리얼 DepthFade).
// 사본이 걸리지 않은 파이프라인(2D 등)이나 거리 0 은 페이드 없이 1 이다. 거리와 인덱스는 그리기 · 패스 상수라 분기가 고르다.
float computeSoftFade( float4 pixelPosition, float3 worldPosition, float fadeDistance )
{
    float fade = 1.0f;
    SW_BRANCH if ( fadeDistance > 0.0f && g_SceneDepthCopyIndex != kInvalidIndex )
    {
        const float2 screenUV      = pixelPosition.xy * g_SourceTexel.xy;
        const float  sceneDepth    = Bindless::sampleIndexWith( SW_ENGINE_ROLE( SceneDepthCopy ), SW_SAMPLER_POINT_CLAMP, screenUV ).r;
        const float3 scenePosition = Transform::computeWorldPositionFromDepth( screenUV, sceneDepth );
        const bool   bSceneBehind  = sceneDepth + kSoftDepthCompareBias >= pixelPosition.z;
        fade                       = bSceneBehind ? saturate( length( scenePosition - worldPosition ) / fadeDistance ) : 0.0f;
    }
    return fade;
}

// 픽셀의 색(프리멀티플라이)과 덮는 정도 @p outCoverage(속도 · 반응 마스크가 읽는다). 알파 블렌드는 알파, 더하기는 더하는 밝기다 — 검은 바탕 더하기 텍스처는 알파가 1 이어도 보이지 않는다.
float4 shadeParticle( PSInput input, out float outCoverage )
{
    const uint textureIndex = SW_ROOT( g_Root )._texture;
    float4     sampled      = MaterialTexture::sampleIndex( textureIndex, input._uv );
    SW_BRANCH if ( input._subImage.z > 0.0f )
        sampled = lerp( sampled, MaterialTexture::sampleIndex( textureIndex, input._uv + input._subImage.xy ), input._subImage.z );
    float4 color = input._color * sampled;
    color.a *= computeSoftFade( input._position, input._worldPosition, input._subImage.w );
    outCoverage = ( ( SW_ROOT( g_Root )._flags & kParticleFlagAdditive ) != 0u ) ? saturate( SurfaceShading::findBrightest( color.rgb * color.a ) ) : saturate( color.a );
    // 더하기 블렌드는 알파를 0 으로 내 색만 더한다 — 페이드는 rgb × a 로 이미 들어 있다.
    const float alpha = ( ( SW_ROOT( g_Root )._flags & kParticleFlagAdditive ) != 0u ) ? 0.0f : color.a;
    // 안개는 입자 자기 거리로 입는다. 산란은 출력 알파만큼만 — 더하기(알파 0)는 줄기만 한다.
    return float4( SceneFog::apply( color.rgb * color.a, SceneFog::computeSurface( input._worldPosition ), alpha ), alpha );
}

PSOutput PSMain( PSInput input )
{
    PSOutput output;
    float    coverage;
    output._color = shadeParticle( input, coverage );
#if defined( SW_PASS_REACTIVE )
    output._velocity = TranslucentHistory::packVelocity( ScreenVelocity::computeFromClip( input._currentClip, input._previousClip ), coverage );
    output._reactive = TranslucentHistory::packReactive( coverage );
#endif
    return output;
}
