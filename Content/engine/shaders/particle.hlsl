// particle.hlsl — 파티클 빌보드 · 띠(VFX). 인스턴스 하나 = 사각형 하나이고, 모서리 여섯을 SV_VertexID 로 만든다(동적 정점 버퍼가 없다 — canvas.hlsl 과 같은 방식).
// 방출기 하나가 그리기 하나다. 입자 원소는 C++ GPUParticle(Engine/VFX/GPUParticle.h)과 같은 배치이고, 좌표는 시뮬레이션 공간이라 루트 상수의 방출기 행렬로 옮긴다.
// 빌보드: 인스턴스 = 입자. 정렬(C++ VFXSpriteAlignment)은 셋이다. 카메라를 보거나(화면 x · y 축의 월드 방향을 g_InvViewProj 로 입자 깊이에서 되돌려 구한다 — 원근 · 직교 모두),
//         화면에 비친 속도 방향으로 늘이거나, 월드 위쪽을 보는 바닥 평면이다.
// 띠: 인스턴스 = 이웃 입자 둘(태어난 순서로 놓여 있다 — VFXCPUSimulation::writeParticles)을 잇는 마디. 폭은 입자 크기이고, 마디 방향과 시선의 외적으로 편다.
// 출력은 프리멀티플라이 알파다(PSO _bPremultipliedAlpha — One/InvSrcAlpha). 더하기 블렌드는 알파를 0 으로 내서 같은 PSO 로 그린다.
// 정렬 모드가 있는 방출기(C++ VFXSortMode)는 순서 목록(g_SwParticleOrder)의 이 뷰 구간으로 입자를 고른다 — 입자 데이터는 옮기지 않는다(언리얼 나이아가라의 정렬 인덱스 버퍼와 같다).
// 방출기마다의 값(입자 구간 · 플립북 · 소프트 파티클 · 속도 늘임)은 그리기 기록(g_SwParticleDraws)에 있고 루트 상수는 그 번호만 싣는다(언리얼 Niagara 스프라이트 정점 팩토리의 유니폼 버퍼 자리).

// 이 셰이더는 루트 상수 블록을 직접 선언한다(binding.hlsli 의 그래픽스 블록 g_SwMaterialCount 대신).
#define SW_OWN_ROOT_CONSTANTS 1
// 머티리얼 텍스처 칸을 빌려 쓰는 비머티리얼 셰이더 — 칸 0 하나(VFXParticleRenderer)(웹 에뮬이 이 칸만 남긴다, binding_texture.hlsli SW_MATERIAL_TEXTURE_SLOT_LIMIT).
#if !defined( MATERIAL_TEXTURE_COUNT )
    #define MATERIAL_TEXTURE_COUNT 1
#elif MATERIAL_TEXTURE_COUNT != 1
    #error "MATERIAL_TEXTURE_COUNT from the compile defines differs from this shader's material texture slots"
#endif
#include "binding.hlsli"
#include "vfx_simulate.hlsli" // 입자 원소 GPUParticle

// 방출기 하나의 그리기 기록 — C++ VFXParticleRendererInternal::DrawData 와 같은 배치(float4 둘)다.
struct ParticleDrawData
{
    uint  _particleBase;     // 이 방출기의 첫 입자 — D3D 는 SV_InstanceID 에 시작 인스턴스를 더하지 않아 시작을 여기로 받는다
    uint  _particleCount;    // 구간의 입자 수 — 범위 밖 입자를 막는다(loadParticle). GPU 방출기는 렌더 입력 버퍼의 원소 수
    uint  _subImageColumns;  // 플립북 열 수(1 = 플립북 없음)
    uint  _subImageRows;     // 플립북 행 수
    float _velocityStretch;  // 속도 늘임(초): 늘어나는 길이 = 속력 × 이 값
    float _softFadeDistance; // 소프트 파티클 거리(m). 0 이면 끈다
    uint  _subImageBlend;    // 1 이면 다음 프레임과 섞는다
    uint  _pad0;
};

SW_DECLARE_STRUCTURED_BUFFER( GPUParticle, g_SwParticles, SW_SLOT_PASS_SRV );
SW_DECLARE_STRUCTURED_BUFFER( uint, g_SwParticleOrder, SW_SLOT_PARTICLE_ORDER_SRV ); // 입자 번호 순서 목록(C++ GPUSceneSnapshot::_listParticleOrder)
// 입자 셰이더는 머티리얼 데이터 버퍼(g_SwMaterials)를 쓰지 않아 그 칸(t5)에 그리기 기록을 건다.
SW_DECLARE_STRUCTURED_BUFFER( ParticleDrawData, g_SwParticleDraws, SW_SLOT_MATERIAL_BUFFER );

// 칸 순서는 C++ VFXParticleRenderer 의 kRoot* 와 같다. 스칼라만 둔다 — float4 를 두면 DX12 루트 상수 · Vulkan 푸시 상수 · UBO 에뮬의 채움 규칙이 갈린다.
SW_ROOT_CONSTANTS_BEGIN
{
    uint  g_SwParticleDraw;      // 이 방출기의 그리기 기록 번호(g_SwParticleDraws)
    uint  g_SwParticleTexture;   // DX12/Vulkan 은 bindless 전역 번호, DX11/GL 은 서수 0(머티리얼 텍스처 슬롯 t16)
    uint  g_SwParticleFlags;     // 비트 0 · 1 은 kParticleFlag*, 비트 2 · 3 은 정렬(kParticleAlignment*), 위 비트는 순서 구간의 첫 칸 + 1(0 = 순서 없음, kParticleOrderShift)
    uint  g_SwParticleDrawCount; // 그리기 기록 수 — 기록 번호를 그 안으로 자른다(SW_MATERIAL 의 클램프와 같은 까닭)
    float g_SwParticleColumn0X;  // 방출기 행렬(행벡터 규약)의 열 0..2 — 월드 = dot( float4( 로컬, 1 ), 열 )
    float g_SwParticleColumn0Y;
    float g_SwParticleColumn0Z;
    float g_SwParticleColumn0W;
    float g_SwParticleColumn1X;
    float g_SwParticleColumn1Y;
    float g_SwParticleColumn1Z;
    float g_SwParticleColumn1W;
    float g_SwParticleColumn2X;
    float g_SwParticleColumn2Y;
    float g_SwParticleColumn2Z;
    float g_SwParticleColumn2W;
};
SW_ROOT_CONSTANTS_END

static const uint kParticleFlagAdditive   = 1u;                          // 더하기 — 알파를 0 으로 낸다
static const uint kParticleFlagRibbon     = 2u;                          // 띠 — 인스턴스가 이웃 입자 둘을 잇는 마디다
static const uint kParticleAlignmentShift = SW_PARTICLE_ALIGNMENT_SHIFT; // 정렬이 시작하는 비트(C++ VFXParticleRenderer::kRootFlagAlignmentShift)
static const uint kParticleAlignmentMask  = SW_PARTICLE_ALIGNMENT_MASK;
static const uint kParticleOrderShift     = SW_PARTICLE_ORDER_SHIFT; // 순서 구간이 시작하는 비트(C++ VFXParticleRenderer::kRootFlagOrderShift) — 루트 상수 16 칸이 다 차서 플래그와 함께 싣는다
// 정렬 값 — C++ VFXSpriteAlignment 순서와 같다.
static const uint kParticleAlignmentFaceCamera      = 0u;
static const uint kParticleAlignmentVelocityStretch = 1u;
static const uint kParticleAlignmentHorizontal      = 2u;

// 이 방출기의 그리기 기록. 번호는 기록 수 안으로 자른다(잘못된 번호가 백엔드마다 다른 범위 밖 결과를 내지 않게).
ParticleDrawData loadDraw()
{
    const uint drawCount = SW_ROOT( g_SwParticleDrawCount );
    return g_SwParticleDraws[drawCount == 0u ? 0u : min( SW_ROOT( g_SwParticleDraw ), drawCount - 1u )];
}

uint getAlignment()
{
    return ( SW_ROOT( g_SwParticleFlags ) >> kParticleAlignmentShift ) & kParticleAlignmentMask;
}

// 인스턴스 번호 → 이 방출기 구간 안의 입자 번호. 순서 구간이 있으면 그 구간의 칸을, 없으면 인스턴스 번호를 그대로 쓴다.
// 순서 구간은 방출기 입자 수만큼이라 인스턴스 번호가 입자 수 안일 때만 읽는다 — 밖이면 그 번호를 그대로 돌려 loadParticle 이 거른다.
uint resolveParticleIndex( ParticleDrawData draw, uint instanceId )
{
    const uint orderStart = SW_ROOT( g_SwParticleFlags ) >> kParticleOrderShift;
    uint       particle   = instanceId;
    if ( orderStart != 0u && instanceId < draw._particleCount )
        particle = g_SwParticleOrder[orderStart - 1u + instanceId];
    return particle;
}

// 이 방출기 구간의 입자 하나(@p local — 구간 기준 번호). 범위 밖이면 크기 0 입자다(넓이 없는 사각형) — 검사와 읽기가 한 곳이다(DX12 루트 SRV 는 경계 검사가 없다).
GPUParticle loadParticle( ParticleDrawData draw, uint local )
{
    const bool bValid = local < draw._particleCount;
    SW_GPU_CHECK( bValid, SW_GPU_ASSERT_ID_PARTICLE_RANGE, local );
    GPUParticle particle;
    particle._positionSize = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    particle._color        = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    particle._rotationLife = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    particle._velocity     = float4( 0.0f, 0.0f, 0.0f, 0.0f );
    if ( bValid )
        particle = g_SwParticles[draw._particleBase + local];
    return particle;
}

// 방출기 행렬의 최대 축 배율 — 입자 크기에 곱한다(C++ float4x4::getMaximumAxisScale 과 같은 식). 행벡터 규약이라 축 i 는 세 열의 i 번째 성분이다.
// 루트 상수 16 칸이 다 차서 배율을 칸으로 받지 않고 열에서 다시 구한다.
float computeEmitterSizeScale()
{
    const float3 axisX = float3( SW_ROOT( g_SwParticleColumn0X ), SW_ROOT( g_SwParticleColumn1X ), SW_ROOT( g_SwParticleColumn2X ) );
    const float3 axisY = float3( SW_ROOT( g_SwParticleColumn0Y ), SW_ROOT( g_SwParticleColumn1Y ), SW_ROOT( g_SwParticleColumn2Y ) );
    const float3 axisZ = float3( SW_ROOT( g_SwParticleColumn0Z ), SW_ROOT( g_SwParticleColumn1Z ), SW_ROOT( g_SwParticleColumn2Z ) );
    return sqrt( max( dot( axisX, axisX ), max( dot( axisY, axisY ), dot( axisZ, axisZ ) ) ) );
}

struct PSInput
{
    float4                 _position : SV_POSITION;
    float4                 _color : COLOR0;
    float2                 _uv : TEXCOORD0;            // 플립북 이번 프레임 칸의 UV
    nointerpolation float4 _subImage : TEXCOORD1;      // xy = 다음 프레임 칸의 UV 에서 이번 칸의 UV 를 뺀 값, z = 다음 프레임 섞기 비율(0 = 섞지 않음), w = 소프트 파티클 거리(m)
    float3                 _worldPosition : TEXCOORD2; // 소프트 파티클이 장면 깊이와 견주는 자리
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
    return float3( dot( local, float4( SW_ROOT( g_SwParticleColumn0X ), SW_ROOT( g_SwParticleColumn0Y ), SW_ROOT( g_SwParticleColumn0Z ), SW_ROOT( g_SwParticleColumn0W ) ) ),
                   dot( local, float4( SW_ROOT( g_SwParticleColumn1X ), SW_ROOT( g_SwParticleColumn1Y ), SW_ROOT( g_SwParticleColumn1Z ), SW_ROOT( g_SwParticleColumn1W ) ) ),
                   dot( local, float4( SW_ROOT( g_SwParticleColumn2X ), SW_ROOT( g_SwParticleColumn2Y ), SW_ROOT( g_SwParticleColumn2Z ), SW_ROOT( g_SwParticleColumn2W ) ) ) );
}

// 시뮬레이션 공간 방향을 월드로 옮긴다(이동 없이 열 셋의 xyz).
float3 toWorldDirection( float3 localDirection )
{
    return float3( dot( localDirection, float3( SW_ROOT( g_SwParticleColumn0X ), SW_ROOT( g_SwParticleColumn0Y ), SW_ROOT( g_SwParticleColumn0Z ) ) ),
                   dot( localDirection, float3( SW_ROOT( g_SwParticleColumn1X ), SW_ROOT( g_SwParticleColumn1Y ), SW_ROOT( g_SwParticleColumn1Z ) ) ),
                   dot( localDirection, float3( SW_ROOT( g_SwParticleColumn2X ), SW_ROOT( g_SwParticleColumn2Y ), SW_ROOT( g_SwParticleColumn2Z ) ) ) );
}

// 플립북(서브 UV) — 사각형 UV(0..1)를 이번 프레임 칸으로 줄이고, 다음 칸까지의 UV 차와 섞기 비율을 함께 낸다(언리얼 SubUV · 유니티 Texture Sheet Animation).
// 프레임은 수명 비율 × 칸 수이고 마지막 칸에서 멈춘다. 칸은 왼쪽 위부터 행 우선이다. 섞기 비율은 프레임의 소수부다(마지막 칸은 섞을 다음이 없어 0).
float2 computeSubImageUv( ParticleDrawData draw, float2 quadUv, float lifeRatio, out float3 outNext )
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
    return cellStart + quadUv * cellSize;
}

// 띠 마디 하나의 모서리. 모서리 표의 x(-0.5 · 0.5)가 마디의 앞 · 뒤 입자, y 가 폭의 양쪽이다.
PSInput ribbonVertex( ParticleDrawData draw, uint vertexID, uint instanceId )
{
    PSInput           output;
    const float2      corner    = kCornerTable[vertexID % 6u];
    const uint        endIndex  = corner.x < 0.0f ? 0u : 1u;
    const GPUParticle particle  = loadParticle( draw, instanceId + endIndex );
    const GPUParticle neighbour = loadParticle( draw, instanceId + 1u - endIndex );
    const float3      center    = toWorld( particle._positionSize.xyz );
    const float3      other     = toWorld( neighbour._positionSize.xyz );
    const float4      clip      = mul( float4( center, 1.0f ), g_ViewProj );
    output._color               = particle._color;
    output._uv                  = float2( particle._rotationLife.y, 0.5f - corner.y );
    output._subImage            = float4( 0.0f, 0.0f, 0.0f, 0.0f ); // 띠는 플립북 · 소프트 파티클을 쓰지 않는다(VFXEmitterDef::validate)
    output._worldPosition       = center;
    if ( clip.w <= 1e-4f )
    {
        output._position = float4( 2.0f, 2.0f, 2.0f, 1.0f );
        return output;
    }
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

PSInput billboardVertex( ParticleDrawData draw, uint vertexID, uint instanceId )
{
    PSInput           output;
    const GPUParticle particle   = loadParticle( draw, resolveParticleIndex( draw, instanceId ) );
    const float3      center     = toWorld( particle._positionSize.xyz );
    const float4      centerClip = mul( float4( center, 1.0f ), g_ViewProj );
    const float2      corner     = kCornerTable[vertexID % 6u];
    float3            next;
    output._uv            = computeSubImageUv( draw, float2( corner.x + 0.5f, 0.5f - corner.y ), particle._rotationLife.y, next );
    output._subImage      = float4( next, draw._softFadeDistance );
    output._color         = particle._color;
    output._worldPosition = center;
    // 카메라 뒤(또는 눈 위)의 입자는 그리지 않는다 — 넓이 0 인 삼각형을 클립 밖에 둔다.
    if ( centerClip.w <= 1e-4f )
    {
        output._position = float4( 2.0f, 2.0f, 2.0f, 1.0f );
        return output;
    }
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
    return output;
}

PSInput VSMain( uint vertexID : SV_VertexID, uint instanceId : SV_InstanceID )
{
    const ParticleDrawData draw = loadDraw();
    if ( ( SW_ROOT( g_SwParticleFlags ) & kParticleFlagRibbon ) != 0u )
        return ribbonVertex( draw, vertexID, instanceId );
    return billboardVertex( draw, vertexID, instanceId );
}

// 소프트 파티클 — 장면 깊이 사본(g_SceneDepthCopyIndex, water.hlsl 과 같은 길)으로 복원한 장면 자리까지의 거리가 @p fadeDistance 안이면 흐리게 한다(언리얼 DepthFade).
// 사본이 걸리지 않은 파이프라인(2D 등)이나 거리 0 은 페이드 없이 1 이다. 거리와 인덱스는 그리기 · 패스 상수라 분기가 고르다.
float computeSoftFade( float4 pixelPosition, float3 worldPosition, float fadeDistance )
{
    float fade = 1.0f;
    SW_BRANCH if ( fadeDistance > 0.0f && g_SceneDepthCopyIndex != kInvalidIndex )
    {
        const float2 screenUv      = pixelPosition.xy * g_SourceTexel.xy;
        const float  sceneDepth    = Bindless::sampleIndexWith( SW_ENGINE_ROLE( SceneDepthCopy ), SW_SAMPLER_POINT_CLAMP, screenUv ).r;
        const float3 scenePosition = Transform::computeWorldPositionFromDepth( screenUv, sceneDepth );
        const bool   bSceneBehind  = sceneDepth + kSoftDepthCompareBias >= pixelPosition.z;
        fade                       = bSceneBehind ? saturate( length( scenePosition - worldPosition ) / fadeDistance ) : 0.0f;
    }
    return fade;
}

float4 PSMain( PSInput input ) : SV_TARGET
{
    const uint textureIndex = SW_ROOT( g_SwParticleTexture );
    float4     sampled      = MaterialTexture::sampleIndex( textureIndex, input._uv );
    SW_BRANCH if ( input._subImage.z > 0.0f )
        sampled = lerp( sampled, MaterialTexture::sampleIndex( textureIndex, input._uv + input._subImage.xy ), input._subImage.z );
    float4 color = input._color * sampled;
    color.a *= computeSoftFade( input._position, input._worldPosition, input._subImage.w );
    // 더하기 블렌드는 알파를 0 으로 내 색만 더한다 — 페이드는 rgb × a 로 이미 들어 있다.
    const float alpha = ( ( SW_ROOT( g_SwParticleFlags ) & kParticleFlagAdditive ) != 0u ) ? 0.0f : color.a;
    return float4( color.rgb * color.a, alpha );
}
