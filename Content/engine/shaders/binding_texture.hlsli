/**
 * binding_texture.hlsli — binding.hlsli 의 10 · 11 절: 샘플러 세트와 텍스처 읽기(네 백엔드의 분기가 여기서 끝난다).
 * binding.hlsli 앞 절(PassCB · 슬롯)에 기댄다. 단독으로 include 해도 되게 binding.hlsli 를 먼저 넣는다(binding.hlsli 를 거쳐 들어오면 가드로 건너뛴다).
 */
#ifndef SW_ENGINE_BINDING_TEXTURE_HLSLI
#define SW_ENGINE_BINDING_TEXTURE_HLSLI

#include "binding.hlsli"

// ------------------------------------------------------------------------------
// 뷰 사각형 UV 변환(PassTexture) — 백엔드와 무관해 분기 앞에 둔다. 값은 PassCB g_ViewRectScale · g_ViewRectSize(binding.hlsli 1 절).
// 셰이더의 UV 는 사각형 기준(0..1)이고, 풀 텍스처에서는 사각형 배율을 곱한 자리다. 사각형 밖 텍셀이 번지지 않게 가장자리 반 텍셀 안쪽에서 자른다.
// 사각형이 풀을 다 덮으면(배율 1) 상한이 1 이라 클램프 샘플러가 하던 것과 같은 값이다 — 그림이 바뀌지 않는다.
// ------------------------------------------------------------------------------
static float2 PassTexture::scaleToViewRect( float2 uv, float2 scale, float2 texel )
{
    const float2 uvMax = scale - 0.5f * texel * ( 1.0f - step( 1.0f, scale ) );
    return min( uv * scale, uvMax );
}
static float2 PassTexture::toViewRectUV( float2 uv )
{
    return PassTexture::scaleToViewRect( uv, g_ViewRectScale.xy, g_ViewRectSize.zw );
}
static float2 PassTexture::toSourceViewRectUV( float2 uv )
{
    // 원본 역할은 반해상도 첨부(블룸 사슬)일 수 있다 — 반 텍셀은 그 첨부의 실제 텍셀(g_SourceTexel.xy)로 잰다.
    return PassTexture::scaleToViewRect( uv, g_ViewRectScale.xy, g_SourceTexel.xy );
}
static float2 PassTexture::toPreviousViewRectUV( float2 uv )
{
    return PassTexture::scaleToViewRect( uv, g_ViewRectScale.zw, g_ViewRectSize.zw );
}
static uint2 PassTexture::getViewRectSize()
{
    return uint2( g_ViewRectSize.xy );
}
/**
 * @brief 이 패스가 그리는 해상도 공간의 크기(xy 사각형 픽셀, zw 1 / 풀 픽셀)입니다 — 렌더 공간이면 g_ViewRectSize, 출력 공간(시간 업스케일 뒤)이면 g_OutputRectSize.
 * @details 공간은 패스 플래그(SW_PASS_FLAG_OUTPUT_SPACE)가 정하고 C++ 가 타깃 첨부의 선언으로 패스마다 켠다 — 셰이더가 공간을 고르지 않아 렌더 · 출력 픽셀을 섞을 수 없다.
 *          UV → 픽셀 거리(모션 블러 속도 · TAA 속도)는 이 값으로 잰다. 장면 텍스처를 텍셀 번호로 읽는 쪽(깊이 · 속도)은 getViewRectSize(렌더 공간)를 쓴다.
 */
static float4 PassTexture::getPassRectSize()
{
    return ( ( g_Flags & SW_PASS_FLAG_OUTPUT_SPACE ) != 0u ) ? g_OutputRectSize : g_ViewRectSize;
}

// ------------------------------------------------------------------------------
// 10) 샘플러 세트 — 네이티브 bindless 백엔드(DX12 · Vulkan)만 여기서 선언한다. 에뮬 백엔드(DX11 · OpenGL)는 칸 결합 샘플러(GL g_SwEngineTex#Sampler) · DX11 정적 세트라
//     여기서 s0 를 또 선언하면 같은 레지스터를 두 샘플러가 나눠 갖는다(FXC 는 안 쓰면 조용히 버려 드러나지 않았다). DX11 의 정적 세트는 11-2 절.
//     DX12 는 루트 시그니처 정적 샘플러 s0..s7, Vulkan 은 set SW_VK_TEXTURE_SET 의 immutable sampler 배열(binding 1) + 비교 샘플러(binding 2).
//     번호는 binding_slots.hlsli 4 절의 SW_SAMPLER_* 다 — 언리얼의 정적 샘플러 세트에 해당한다.
// ------------------------------------------------------------------------------
#if defined( SW_NATIVE_BINDLESS )
    #if defined( __spirv__ )
// Vulkan: set 1 binding 1 의 immutable sampler 배열 — 배열 그대로 인덱싱한다.
[[vk::binding( SW_VK_SAMPLER_BINDING, SW_VK_TEXTURE_SET )]] SamplerState                  g_SwSamplers[SW_STATIC_SAMPLER_ARRAY_COUNT] : register( s0 );
[[vk::binding( SW_VK_SHADOW_SAMPLER_BINDING, SW_VK_TEXTURE_SET )]] SamplerComparisonState g_SwSamplerShadowCmp : register( SW_CAT( s, SW_SAMPLER_SHADOW_CMP ) );
        // 매크로로 남긴 이유: 백엔드마다 선언 모양이 다르다(Vulkan 은 배열 인덱싱, DX12 는 개별 변수 + 리터럴 분기). 함수로 감싸 `SamplerState` 를 돌려주는 길은
        // 컴파일 · GL 결합 샘플러 경로를 확인할 수 없어 보류했고, 호출처는 `Bindless::sampleSlotWith` 와 fsr1 몇 곳뿐이다.
        #define SW_SAMPLER_STATE( samplerID ) g_SwSamplers[samplerID]
    #else
// DX12: 정적 샘플러는 배열 선언(s0..s6 범위)을 못 채운다 — 루트 시그니처가 범위를 디스크립터 테이블로 요구해 PSO 생성이
// "sampler descriptor range not fully bound" 로 실패한다. 하나씩 선언하고 리터럴 분기로 고른다(언리얼도 정적 샘플러를 개별 선언).
SamplerState           g_SwSampler0 : register( s0 );
SamplerState           g_SwSampler1 : register( s1 );
SamplerState           g_SwSampler2 : register( s2 );
SamplerState           g_SwSampler3 : register( s3 );
SamplerState           g_SwSampler4 : register( s4 );
SamplerState           g_SwSampler5 : register( s5 );
SamplerState           g_SwSampler6 : register( s6 );
SamplerComparisonState g_SwSamplerShadowCmp : register( SW_CAT( s, SW_SAMPLER_SHADOW_CMP ) );
    #endif
#endif

// ------------------------------------------------------------------------------
// 11) 텍스처 읽기 — 백엔드 분기는 이 절 안에서 끝난다. 셰이더는 0 절의 진입 함수만 부른다.
//     11-1 네이티브 bindless(DX12 · Vulkan): 무제한 배열 + 인덱스 마스크.
//     11-2 슬롯 에뮬(DX11 · OpenGL): 고정 슬롯 + PassCB 인덱스 값 비교.
//     11-3 공통 진입 함수: 머티리얼 텍스처와 이름 붙은 엔진 텍스처(PassTexture::sampleShadow 등) — 두 경로 위에 하나로 선다.
//     컴퓨트 RW 텍스처(Bindless::storeRwTexture2D / Bindless::loadRwTexture2D)는 컴퓨트 스테이지에서만 선언된다.
// ------------------------------------------------------------------------------
#if defined( SW_NATIVE_BINDLESS )

    // ---- 11-1) 네이티브 bindless (DX12 · Vulkan) ----------------------------------

    // 무제한 텍스처 배열 — DX12 t0 space1 (루트 시그니처 테이블), Vulkan set 1 binding 0. SM5.1 무제한 배열이지 6.6 힙 인덱싱이 아니다.
    #if defined( __spirv__ )
[[vk::binding( SW_VK_TEXTURE_BINDING, SW_VK_TEXTURE_SET )]] Texture2D g_SwBindlessTex2D[] : register( t0, SW_CAT( space, SW_SPACE_BINDLESS_TEX ) );
    #else
Texture2D g_SwBindlessTex2D[] : register( t0, SW_CAT( space, SW_SPACE_BINDLESS_TEX ) );
    #endif
/**
 * @brief bindless 배열 첨자 — 인덱스를 배열 칸 수로 마스크해 무효 인덱스(kInvalidIndex)도 배열 안을 가리키게 합니다. 유효한 인덱스는 그대로입니다.
 * @details 주의: `if ( index == kInvalidIndex )` 분기만으로는 모자라다. 드라이버 컴파일러가 서술자 읽기를 분기 앞으로 끌어올리면(서술자 로드는
 *          부작용이 없다고 본다) 0xFFFFFFFF × 서술자 크기를 32 비트로 계산한 힙 시작 + 0xFFFFFFE0 을 읽어 페이지 폴트(DEVICE_HUNG)가 난다.
 *          값을 고르는 분기는 그대로 두고 첨자만 마스크한다 — DXC 는 분기 안에서 index != kInvalidIndex 를 알아도 마스크를 지우지 못한다.
 */
static uint Bindless::textureSlot( uint index )
{
    #if defined( __spirv__ )
    return index & ( SW_VK_BINDLESS_TEXTURE_COUNT - 1u );
    #else
    return index & ( SW_DX12_DESCRIPTOR_HEAP_SIZE - 1u );
    #endif
}
/** @brief 인덱스의 텍스처를 샘플러 세트의 samplerID(SW_SAMPLER_*, 비교 샘플러 제외)로 샘플링합니다. 칸(emulatedSlot)은 에뮬 백엔드만 쓴다. */
static float4 Bindless::sampleIndexWith( uint index, [[maybe_unused]] uint emulatedSlot, uint samplerID, float2 uv )
{
    return Bindless::sampleArrayWith( index, samplerID, uv );
}
/** @brief bindless 배열의 원소 @p index 를 samplerID 로 샘플링합니다 — 엔진 텍스처(칸이 있다)와 머티리얼 텍스처(칸이 없다)가 함께 쓰는 네이티브 몸통이다. */
static float4 Bindless::sampleArrayWith( uint index, uint samplerID, float2 uv )
{
    if ( index == kInvalidIndex )
        return float4( 0, 0, 0, 1 );
    const uint slot = Bindless::textureSlot( index );
    #if defined( __spirv__ )
    return g_SwBindlessTex2D[NonUniformResourceIndex( slot )].Sample( SW_SAMPLER_STATE( samplerID ), uv );
    #else
    switch ( samplerID )
    {
        case 1:
            return g_SwBindlessTex2D[NonUniformResourceIndex( slot )].Sample( g_SwSampler1, uv );
        case 2:
            return g_SwBindlessTex2D[NonUniformResourceIndex( slot )].Sample( g_SwSampler2, uv );
        case 3:
            return g_SwBindlessTex2D[NonUniformResourceIndex( slot )].Sample( g_SwSampler3, uv );
        case 4:
            return g_SwBindlessTex2D[NonUniformResourceIndex( slot )].Sample( g_SwSampler4, uv );
        case 5:
            return g_SwBindlessTex2D[NonUniformResourceIndex( slot )].Sample( g_SwSampler5, uv );
        case 6:
            return g_SwBindlessTex2D[NonUniformResourceIndex( slot )].Sample( g_SwSampler6, uv );
        default:
            return g_SwBindlessTex2D[NonUniformResourceIndex( slot )].Sample( g_SwSampler0, uv );
    }
    #endif
}
/** @brief 엔진 텍스처(풀스크린 입력 · G버퍼 · 깊이 · 그림자 맵)를 엔진 텍스처 샘플러(선형 · 클램프)로 읽습니다 — 에뮬 백엔드가 t0..t3 에 거는 것과 같다. */
static float4 Bindless::sampleIndex( uint index, uint emulatedSlot, float2 uv )
{
    return Bindless::sampleIndexWith( index, emulatedSlot, SW_ENGINE_TEXTURE_SAMPLER, uv );
}
/** @brief `sampleIndex` 의 밉 0 판 — 화면 미분을 쓰지 않아 반복 수가 정해지지 않은 루프(빛 루프) · 정점 단계에서도 읽힌다(FXC 는 루프 안 미분 샘플을 펼치려다 멈췄다). */
static float4 Bindless::sampleIndexLevelZero( uint index, [[maybe_unused]] uint emulatedSlot, float2 uv )
{
    if ( index == kInvalidIndex )
        return float4( 0, 0, 0, 1 );
    const uint slot = Bindless::textureSlot( index );
    #if defined( __spirv__ )
    return g_SwBindlessTex2D[NonUniformResourceIndex( slot )].SampleLevel( SW_SAMPLER_STATE( SW_ENGINE_TEXTURE_SAMPLER ), uv, 0.0f );
    #else
    return g_SwBindlessTex2D[NonUniformResourceIndex( slot )].SampleLevel( g_SwSampler1, uv, 0.0f ); // 엔진 텍스처 샘플러(선형 · 클램프 — SW_ENGINE_TEXTURE_SAMPLER)
    #endif
}
/**
 * @brief 씬 깊이의 2x2 이웃을 **텍스처 연산 한 번**으로 읽습니다 (`GatherRed`).
 * @details 게더는 필터를 하지 않고 텍셀 넷을 그대로 돌려준다 — 값은 바이리니어 샘플 하나와 비슷한데
 *          텍셀은 넷이다. 그래서 십자 다섯 칸이 샘플 다섯 번이 아니라 게더 두 번이면 된다.
 * @note 샘플러 3 번은 `SW_SAMPLER_POINT_CLAMP` 다 (binding_slots.hlsli 4 의 표).
 *       게더는 필터 모드를 안 보지만 **주소 모드는 본다** — 화면 가장자리에서 WRAP 이면 반대편을 읽는다.
 */
static float4 PassTexture::gatherDepthRed( float2 uv )
{
    if ( g_SceneDepthIndex == kInvalidIndex )
        return float4( 1, 1, 1, 1 );
    const uint slot = Bindless::textureSlot( g_SceneDepthIndex );
    #if defined( __spirv__ )
    return g_SwBindlessTex2D[NonUniformResourceIndex( slot )].GatherRed( SW_SAMPLER_STATE( SW_SAMPLER_POINT_CLAMP ), PassTexture::toViewRectUV( uv ) );
    #else
    return g_SwBindlessTex2D[NonUniformResourceIndex( slot )].GatherRed( g_SwSampler3, PassTexture::toViewRectUV( uv ) );
    #endif
}
/** @brief 깊이 텍스처를 비교 샘플러(LESS_EQUAL)로 읽습니다 — 1 이면 depth 가 저장값 이하(빛 받음). */
static float Bindless::sampleShadowComparison( uint index, [[maybe_unused]] uint emulatedSlot, float2 uv, float depth )
{
    if ( index == kInvalidIndex )
        return 1.0f;
    return g_SwBindlessTex2D[NonUniformResourceIndex( Bindless::textureSlot( index ) )].SampleCmpLevelZero( g_SwSamplerShadowCmp, uv, depth );
}

    #if defined( SW_STAGE_COMPUTE )
        // 컴퓨트 RW 텍스처 배열 — DX12 u0 space1 (텍스처 테이블의 두 번째 범위), Vulkan set 1 binding 3 (STORAGE_IMAGE[]).
        // 인덱스는 registerBindlessTextureUAV 가 준다. 컴퓨트에서만 선언한다 — 그래픽스 스테이지에 UAV 배열을 두면
        // DX12 가 PS UAV 슬롯을, Vulkan 이 vertexPipelineStores 기능을 요구한다.
        #if defined( __spirv__ )
[[vk::binding( SW_VK_RWTEXTURE_BINDING, SW_VK_TEXTURE_SET )]] RWTexture2D<float4> g_SwBindlessRWTex2D[] : register( u0, SW_CAT( space, SW_SPACE_BINDLESS_TEX ) );
        #else
RWTexture2D<float4> g_SwBindlessRWTex2D[] : register( u0, SW_CAT( space, SW_SPACE_BINDLESS_TEX ) );
        #endif
/** @brief RW 텍스처 배열 첨자 — `Bindless::textureSlot` 과 같은 이유로 배열 칸 수로 마스크합니다. */
static uint Bindless::rwTextureSlot( uint index )
{
        #if defined( __spirv__ )
    return index & ( SW_VK_BINDLESS_STORAGE_IMAGE_COUNT - 1u );
        #else
    return index & ( SW_DX12_DESCRIPTOR_HEAP_SIZE - 1u );
        #endif
}
static void Bindless::storeRwTexture2D( uint index, uint2 texelPosition, float4 value )
{
    if ( index == kInvalidIndex )
        return;
    g_SwBindlessRWTex2D[NonUniformResourceIndex( Bindless::rwTextureSlot( index ) )][texelPosition] = value;
}
static float4 Bindless::loadRwTexture2D( uint index, uint2 texelPosition )
{
    if ( index == kInvalidIndex )
        return float4( 0, 0, 0, 0 );
    return g_SwBindlessRWTex2D[NonUniformResourceIndex( Bindless::rwTextureSlot( index ) )][texelPosition];
}
    #endif // SW_STAGE_COMPUTE

static float4 Bindless::loadEngineTexel( uint index, [[maybe_unused]] uint emulatedSlot, int2 texel )
{
    return g_SwBindlessTex2D[NonUniformResourceIndex( Bindless::textureSlot( index ) )].Load( int3( texel, 0 ) );
}
static uint2 Bindless::getEngineTextureSize( uint index, [[maybe_unused]] uint emulatedSlot )
{
    uint2 size;
    g_SwBindlessTex2D[NonUniformResourceIndex( Bindless::textureSlot( index ) )].GetDimensions( size.x, size.y );
    return size;
}
/** @brief @p uv 는 텍스처 전체 기준이다(부르는 쪽 FSR 이 뷰 사각형을 루트 상수로 직접 잰다 — 뷰 사각형 변환을 하지 않는다, 세 채널 같게). 게더는 필터를 보지 않고 주소 모드만 본다 — 점 · 클램프 샘플러(3 번, PassTexture::gatherDepthRed 와 같다)로 가장자리 밖을 반대편에서 읽지 않는다. */
static float4 Bindless::gatherEngineChannel( uint index, [[maybe_unused]] uint emulatedSlot, uint channel, float2 uv )
{
    const uint slot = Bindless::textureSlot( index );
    #if defined( __spirv__ )
    if ( channel == 0u )
        return g_SwBindlessTex2D[NonUniformResourceIndex( slot )].GatherRed( SW_SAMPLER_STATE( SW_SAMPLER_POINT_CLAMP ), uv );
    if ( channel == 1u )
        return g_SwBindlessTex2D[NonUniformResourceIndex( slot )].GatherGreen( SW_SAMPLER_STATE( SW_SAMPLER_POINT_CLAMP ), uv );
    return g_SwBindlessTex2D[NonUniformResourceIndex( slot )].GatherBlue( SW_SAMPLER_STATE( SW_SAMPLER_POINT_CLAMP ), uv );
    #else
    if ( channel == 0u )
        return g_SwBindlessTex2D[NonUniformResourceIndex( slot )].GatherRed( g_SwSampler3, uv );
    if ( channel == 1u )
        return g_SwBindlessTex2D[NonUniformResourceIndex( slot )].GatherGreen( g_SwSampler3, uv );
    return g_SwBindlessTex2D[NonUniformResourceIndex( slot )].GatherBlue( g_SwSampler3, uv );
    #endif
}

#else // !SW_NATIVE_BINDLESS

// ---- 11-2) 슬롯 에뮬 (DX11 · OpenGL) ------------------------------------------
// 엔진 텍스처 칸은 모든 단계가 선언한다(컴퓨트는 `bindComputeTextureParameter` 가 건다). GL 의 결합 샘플러 binding(32..63)은 컴퓨트의 이미지 유닛(0..2) ·
// SSBO(0..3 · 16..20)와 번호가 겹치지 않는다 — 같은 번호면 DXC 가 RW 텍스처를 결합 샘플러와 합친다. 머티리얼 칸(16..31)은 u 시프트 SSBO(16..20)와 번호가 같아도
// SPIR-V 에서 따로 된 변수로 남고, GL 은 텍스처 유닛과 SSBO 의 이름공간이 다르다(DXC 로 확인). 그래서 컴퓨트도 선언한다(이름 바인딩 컴퓨트의 입력 칸).
// 엔진 텍스처는 역할 하나가 한 장이다(칸 번호 = C++ 표 shaderslot::emulated::kEngineTextureNames 의 순서, 컴파일러가 SW_EMU_SLOT_<이름> 으로 넣는다).
// 칸을 나눠 쓰지 않으므로 한 패스가 어떤 역할을 함께 읽어도 겹치지 않는다(언리얼 D3D11 RHI 가 셰이더 매개변수마다 레지스터를 따로 두는 것과 같다).
// 레지스터는 DX11 t32.., GL 텍스처 유닛도 같은 번호(binding_slots.hlsli 2). DX11 은 샘플러 슬롯이 16 개뿐이라 짝이 없고 정적 세트의 엔진 텍스처 샘플러로 읽는다.
SW_DECLARE_ENGINE_TEXTURE( 0 );
SW_DECLARE_ENGINE_TEXTURE( 1 );
SW_DECLARE_ENGINE_TEXTURE( 2 );
SW_DECLARE_ENGINE_TEXTURE( 3 );
SW_DECLARE_ENGINE_TEXTURE( 4 );
SW_DECLARE_ENGINE_TEXTURE( 5 );
SW_DECLARE_ENGINE_TEXTURE( 6 );
SW_DECLARE_ENGINE_TEXTURE( 7 );
SW_DECLARE_ENGINE_TEXTURE( 8 );
SW_DECLARE_ENGINE_TEXTURE( 9 );
SW_DECLARE_ENGINE_TEXTURE( 10 );
SW_DECLARE_ENGINE_TEXTURE( 11 );
SW_DECLARE_ENGINE_TEXTURE( 12 );
SW_DECLARE_ENGINE_TEXTURE( 13 );
SW_DECLARE_ENGINE_TEXTURE( 14 );
SW_DECLARE_ENGINE_TEXTURE( 15 );
SW_DECLARE_ENGINE_TEXTURE( 16 );
SW_DECLARE_ENGINE_TEXTURE( 17 );
SW_DECLARE_ENGINE_TEXTURE( 18 );
SW_DECLARE_ENGINE_TEXTURE( 19 );
SW_DECLARE_ENGINE_TEXTURE( 20 );
SW_DECLARE_ENGINE_TEXTURE( 21 );
SW_DECLARE_ENGINE_TEXTURE( 22 );
SW_DECLARE_ENGINE_TEXTURE( 23 );
SW_DECLARE_ENGINE_TEXTURE( 24 );
SW_DECLARE_ENGINE_TEXTURE( 25 );
SW_DECLARE_ENGINE_TEXTURE( 26 );
SW_DECLARE_ENGINE_TEXTURE( 27 );
SW_DECLARE_ENGINE_TEXTURE( 28 );
SW_DECLARE_ENGINE_TEXTURE( 29 );
SW_DECLARE_ENGINE_TEXTURE( 30 );
SW_DECLARE_ENGINE_TEXTURE( 31 );
    #if SW_ENGINE_TEXTURE_COUNT != 32
        #error "SW_ENGINE_TEXTURE_COUNT changed - match the declarations above and SW_ENGINE_TEXTURE_SWITCH"
    #endif

    // 머티리얼 텍스처 칸 상한(에뮬) — 아래 실행 중 분기가 이 수보다 앞의 칸만 읽어, 셰이더에는 그 칸만 남는다(리터럴 칸 접기와 같은 까닭).
    // 웹(WEBGPU)은 단계 텍스처 한도가 16 이라 머티리얼 변형이 실제로 가진 칸만 남긴다(언리얼 머티리얼 셰이더가 머티리얼마다 쓰는 텍스처만 고정 바인딩하는 자리).
    //   MATERIAL_TEXTURE_COUNT — 머티리얼 변형이면 머티리얼 정의가 낸다(Material::computeShaderDefines, 텍스처 프로퍼티 수 = 고정 서수 0..N-1),
    //                            머티리얼 칸을 빌려 쓰는 비머티리얼 셰이더(캔버스 · 입자 · 데칼 · 층 굽기 · ImGui · 이름 바인딩 패스)는 파일 머리에 적는다.
    //   씬 메시 패스 PSO(머티리얼 없는 배치)는 패스 define 이 0 을 적는다(RenderPassKindInfo::selectShader) — 머티리얼 변형은 같은 이름을 칸 수로 바꾼다.
    //   웹에서 칸 수가 없으면 칸 분기 함수를 정의하지 않는다(아래 SW_MATERIAL_TEXTURE_SLOTS_DECLARED) — 기본 칸 수로 대신 그리지 않는다.
    // 데스크톱 에뮬(DX11 128 · GL 32 단위)은 16 칸 그대로 넉넉하다. 이 갈래는 단계 텍스처 한도가 16 이하인 형식에만 둔다.
    #if defined( SW_STAGE_TEXTURE_LIMIT_16 )
        #if defined( MATERIAL_TEXTURE_COUNT )
            #define SW_MATERIAL_TEXTURE_SLOT_LIMIT MATERIAL_TEXTURE_COUNT
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT + SW_MATERIAL_STAGE_ENGINE_TEXTURE_RESERVE > SW_STAGE_TEXTURE_UNIT_LIMIT
                #error "MATERIAL_TEXTURE_COUNT + SW_MATERIAL_STAGE_ENGINE_TEXTURE_RESERVE exceeds SW_STAGE_TEXTURE_UNIT_LIMIT - the stage texture limit also holds the engine textures of the pass; use fewer material textures"
            #endif
        #endif
    #else
        #define SW_MATERIAL_TEXTURE_SLOT_LIMIT SW_MATERIAL_TEXTURE_SLOT_COUNT
    #endif

    // 머티리얼 텍스처 고정 슬롯 t16..t31(16 칸) — 번호는 binding_slots.hlsli 가 정한다 (C++ shaderslot::kMaterialTexture0 와 같은 파일).
    // DX11 은 샘플러 슬롯이 16 개뿐이라 머티리얼 슬롯에 짝 샘플러를 두지 않는다 — 정적 세트의 머티리얼 샘플러(SW_MATERIAL_TEXTURE_SAMPLER)로 읽는다.
    // GL 은 결합 샘플러뿐이라 슬롯마다 짝을 두고, 엔진이 그 유닛에 머티리얼 샘플러를 건다(OpenGLRHIDevice 초기화).
    // 이름 바인딩 패스(풀스크린 · 컴퓨트)의 입력 · 기록도 이 띠를 차례로 빌린다(FrameRecorder::executeFullscreenPass · executeNamedComputePass).
    #if defined( SW_SEPARATE_SAMPLER_EMULATION )
SW_DECLARE_TEXTURE2D( g_SwMaterialTex0, SW_SLOT_MATERIAL_TEX0 );
SW_DECLARE_TEXTURE2D( g_SwMaterialTex1, SW_SLOT_MATERIAL_TEX1 );
SW_DECLARE_TEXTURE2D( g_SwMaterialTex2, SW_SLOT_MATERIAL_TEX2 );
SW_DECLARE_TEXTURE2D( g_SwMaterialTex3, SW_SLOT_MATERIAL_TEX3 );
SW_DECLARE_TEXTURE2D( g_SwMaterialTex4, SW_SLOT_MATERIAL_TEX4 );
SW_DECLARE_TEXTURE2D( g_SwMaterialTex5, SW_SLOT_MATERIAL_TEX5 );
SW_DECLARE_TEXTURE2D( g_SwMaterialTex6, SW_SLOT_MATERIAL_TEX6 );
SW_DECLARE_TEXTURE2D( g_SwMaterialTex7, SW_SLOT_MATERIAL_TEX7 );
SW_DECLARE_TEXTURE2D( g_SwMaterialTex8, SW_SLOT_MATERIAL_TEX8 );
SW_DECLARE_TEXTURE2D( g_SwMaterialTex9, SW_SLOT_MATERIAL_TEX9 );
SW_DECLARE_TEXTURE2D( g_SwMaterialTex10, SW_SLOT_MATERIAL_TEX10 );
SW_DECLARE_TEXTURE2D( g_SwMaterialTex11, SW_SLOT_MATERIAL_TEX11 );
SW_DECLARE_TEXTURE2D( g_SwMaterialTex12, SW_SLOT_MATERIAL_TEX12 );
SW_DECLARE_TEXTURE2D( g_SwMaterialTex13, SW_SLOT_MATERIAL_TEX13 );
SW_DECLARE_TEXTURE2D( g_SwMaterialTex14, SW_SLOT_MATERIAL_TEX14 );
SW_DECLARE_TEXTURE2D( g_SwMaterialTex15, SW_SLOT_MATERIAL_TEX15 );
    #else
SW_DECLARE_TEXTURE2D_SAMPLER( g_SwMaterialTex0, g_SwMaterialTex0Sampler, SW_SLOT_MATERIAL_TEX0 );
SW_DECLARE_TEXTURE2D_SAMPLER( g_SwMaterialTex1, g_SwMaterialTex1Sampler, SW_SLOT_MATERIAL_TEX1 );
SW_DECLARE_TEXTURE2D_SAMPLER( g_SwMaterialTex2, g_SwMaterialTex2Sampler, SW_SLOT_MATERIAL_TEX2 );
SW_DECLARE_TEXTURE2D_SAMPLER( g_SwMaterialTex3, g_SwMaterialTex3Sampler, SW_SLOT_MATERIAL_TEX3 );
SW_DECLARE_TEXTURE2D_SAMPLER( g_SwMaterialTex4, g_SwMaterialTex4Sampler, SW_SLOT_MATERIAL_TEX4 );
SW_DECLARE_TEXTURE2D_SAMPLER( g_SwMaterialTex5, g_SwMaterialTex5Sampler, SW_SLOT_MATERIAL_TEX5 );
SW_DECLARE_TEXTURE2D_SAMPLER( g_SwMaterialTex6, g_SwMaterialTex6Sampler, SW_SLOT_MATERIAL_TEX6 );
SW_DECLARE_TEXTURE2D_SAMPLER( g_SwMaterialTex7, g_SwMaterialTex7Sampler, SW_SLOT_MATERIAL_TEX7 );
SW_DECLARE_TEXTURE2D_SAMPLER( g_SwMaterialTex8, g_SwMaterialTex8Sampler, SW_SLOT_MATERIAL_TEX8 );
SW_DECLARE_TEXTURE2D_SAMPLER( g_SwMaterialTex9, g_SwMaterialTex9Sampler, SW_SLOT_MATERIAL_TEX9 );
SW_DECLARE_TEXTURE2D_SAMPLER( g_SwMaterialTex10, g_SwMaterialTex10Sampler, SW_SLOT_MATERIAL_TEX10 );
SW_DECLARE_TEXTURE2D_SAMPLER( g_SwMaterialTex11, g_SwMaterialTex11Sampler, SW_SLOT_MATERIAL_TEX11 );
SW_DECLARE_TEXTURE2D_SAMPLER( g_SwMaterialTex12, g_SwMaterialTex12Sampler, SW_SLOT_MATERIAL_TEX12 );
SW_DECLARE_TEXTURE2D_SAMPLER( g_SwMaterialTex13, g_SwMaterialTex13Sampler, SW_SLOT_MATERIAL_TEX13 );
SW_DECLARE_TEXTURE2D_SAMPLER( g_SwMaterialTex14, g_SwMaterialTex14Sampler, SW_SLOT_MATERIAL_TEX14 );
SW_DECLARE_TEXTURE2D_SAMPLER( g_SwMaterialTex15, g_SwMaterialTex15Sampler, SW_SLOT_MATERIAL_TEX15 );
    #endif

    #if defined( SW_SEPARATE_SAMPLER_EMULATION )
// DX11 정적 샘플러 세트 s9..s15 (binding_slots.hlsli 4) — 엔진이 디바이스 초기화 때 건다(D3D11RHIDevice::bindStaticSamplers).
// DX12 와 같은 표(SW_SAMPLER_*)라 셰이더가 고른 samplerID 가 DX11 에서도 존중된다.
SamplerState g_SwSampler0 : register( SW_CAT( s, SW_DX11_STATIC_SAMPLER0 ) );
SamplerState g_SwSampler1 : register( SW_CAT( s, SW_DX11_STATIC_SAMPLER1 ) );
SamplerState g_SwSampler2 : register( SW_CAT( s, SW_DX11_STATIC_SAMPLER2 ) );
SamplerState g_SwSampler3 : register( SW_CAT( s, SW_DX11_STATIC_SAMPLER3 ) );
SamplerState g_SwSampler4 : register( SW_CAT( s, SW_DX11_STATIC_SAMPLER4 ) );
SamplerState g_SwSampler5 : register( SW_CAT( s, SW_DX11_STATIC_SAMPLER5 ) );
SamplerState g_SwSampler6 : register( SW_CAT( s, SW_DX11_STATIC_SAMPLER6 ) );
/** @brief 슬롯 텍스처를 정적 샘플러 세트의 samplerID 로 샘플링합니다 — SM5.0 은 샘플러 배열 동적 인덱싱이 없어 리터럴 분기. */
static float4 Bindless::sampleSlotWith( Texture2D slotTexture, uint samplerID, float2 uv )
{
    switch ( samplerID )
    {
        case 1:
            return slotTexture.Sample( g_SwSampler1, uv );
        case 2:
            return slotTexture.Sample( g_SwSampler2, uv );
        case 3:
            return slotTexture.Sample( g_SwSampler3, uv );
        case 4:
            return slotTexture.Sample( g_SwSampler4, uv );
        case 5:
            return slotTexture.Sample( g_SwSampler5, uv );
        case 6:
            return slotTexture.Sample( g_SwSampler6, uv );
        default:
            return slotTexture.Sample( g_SwSampler0, uv );
    }
}
    #endif

    // 엔진 텍스처 칸 ordinal 의 텍스처 · 샘플러로 OP( 텍스처, 샘플러 ) 문장을 펼친다 — SM5.0 은 리소스 배열 동적 인덱싱이 없어 리터럴 분기다. 칸 밖이면 아무것도 하지 않는다.
    #define SW_ENGINE_TEXTURE_SWITCH( ordinal, OP )                    \
        switch ( ordinal )                                             \
        {                                                              \
            case 0u:                                                   \
                OP( SW_ENGINE_TEXTURE( 0 ), SW_ENGINE_SAMPLER( 0 ) )   \
                break;                                                 \
            case 1u:                                                   \
                OP( SW_ENGINE_TEXTURE( 1 ), SW_ENGINE_SAMPLER( 1 ) )   \
                break;                                                 \
            case 2u:                                                   \
                OP( SW_ENGINE_TEXTURE( 2 ), SW_ENGINE_SAMPLER( 2 ) )   \
                break;                                                 \
            case 3u:                                                   \
                OP( SW_ENGINE_TEXTURE( 3 ), SW_ENGINE_SAMPLER( 3 ) )   \
                break;                                                 \
            case 4u:                                                   \
                OP( SW_ENGINE_TEXTURE( 4 ), SW_ENGINE_SAMPLER( 4 ) )   \
                break;                                                 \
            case 5u:                                                   \
                OP( SW_ENGINE_TEXTURE( 5 ), SW_ENGINE_SAMPLER( 5 ) )   \
                break;                                                 \
            case 6u:                                                   \
                OP( SW_ENGINE_TEXTURE( 6 ), SW_ENGINE_SAMPLER( 6 ) )   \
                break;                                                 \
            case 7u:                                                   \
                OP( SW_ENGINE_TEXTURE( 7 ), SW_ENGINE_SAMPLER( 7 ) )   \
                break;                                                 \
            case 8u:                                                   \
                OP( SW_ENGINE_TEXTURE( 8 ), SW_ENGINE_SAMPLER( 8 ) )   \
                break;                                                 \
            case 9u:                                                   \
                OP( SW_ENGINE_TEXTURE( 9 ), SW_ENGINE_SAMPLER( 9 ) )   \
                break;                                                 \
            case 10u:                                                  \
                OP( SW_ENGINE_TEXTURE( 10 ), SW_ENGINE_SAMPLER( 10 ) ) \
                break;                                                 \
            case 11u:                                                  \
                OP( SW_ENGINE_TEXTURE( 11 ), SW_ENGINE_SAMPLER( 11 ) ) \
                break;                                                 \
            case 12u:                                                  \
                OP( SW_ENGINE_TEXTURE( 12 ), SW_ENGINE_SAMPLER( 12 ) ) \
                break;                                                 \
            case 13u:                                                  \
                OP( SW_ENGINE_TEXTURE( 13 ), SW_ENGINE_SAMPLER( 13 ) ) \
                break;                                                 \
            case 14u:                                                  \
                OP( SW_ENGINE_TEXTURE( 14 ), SW_ENGINE_SAMPLER( 14 ) ) \
                break;                                                 \
            case 15u:                                                  \
                OP( SW_ENGINE_TEXTURE( 15 ), SW_ENGINE_SAMPLER( 15 ) ) \
                break;                                                 \
            case 16u:                                                  \
                OP( SW_ENGINE_TEXTURE( 16 ), SW_ENGINE_SAMPLER( 16 ) ) \
                break;                                                 \
            case 17u:                                                  \
                OP( SW_ENGINE_TEXTURE( 17 ), SW_ENGINE_SAMPLER( 17 ) ) \
                break;                                                 \
            case 18u:                                                  \
                OP( SW_ENGINE_TEXTURE( 18 ), SW_ENGINE_SAMPLER( 18 ) ) \
                break;                                                 \
            case 19u:                                                  \
                OP( SW_ENGINE_TEXTURE( 19 ), SW_ENGINE_SAMPLER( 19 ) ) \
                break;                                                 \
            case 20u:                                                  \
                OP( SW_ENGINE_TEXTURE( 20 ), SW_ENGINE_SAMPLER( 20 ) ) \
                break;                                                 \
            case 21u:                                                  \
                OP( SW_ENGINE_TEXTURE( 21 ), SW_ENGINE_SAMPLER( 21 ) ) \
                break;                                                 \
            case 22u:                                                  \
                OP( SW_ENGINE_TEXTURE( 22 ), SW_ENGINE_SAMPLER( 22 ) ) \
                break;                                                 \
            case 23u:                                                  \
                OP( SW_ENGINE_TEXTURE( 23 ), SW_ENGINE_SAMPLER( 23 ) ) \
                break;                                                 \
            case 24u:                                                  \
                OP( SW_ENGINE_TEXTURE( 24 ), SW_ENGINE_SAMPLER( 24 ) ) \
                break;                                                 \
            case 25u:                                                  \
                OP( SW_ENGINE_TEXTURE( 25 ), SW_ENGINE_SAMPLER( 25 ) ) \
                break;                                                 \
            case 26u:                                                  \
                OP( SW_ENGINE_TEXTURE( 26 ), SW_ENGINE_SAMPLER( 26 ) ) \
                break;                                                 \
            case 27u:                                                  \
                OP( SW_ENGINE_TEXTURE( 27 ), SW_ENGINE_SAMPLER( 27 ) ) \
                break;                                                 \
            case 28u:                                                  \
                OP( SW_ENGINE_TEXTURE( 28 ), SW_ENGINE_SAMPLER( 28 ) ) \
                break;                                                 \
            case 29u:                                                  \
                OP( SW_ENGINE_TEXTURE( 29 ), SW_ENGINE_SAMPLER( 29 ) ) \
                break;                                                 \
            case 30u:                                                  \
                OP( SW_ENGINE_TEXTURE( 30 ), SW_ENGINE_SAMPLER( 30 ) ) \
                break;                                                 \
            case 31u:                                                  \
                OP( SW_ENGINE_TEXTURE( 31 ), SW_ENGINE_SAMPLER( 31 ) ) \
                break;                                                 \
            default:                                                   \
                break;                                                 \
        }

/**
 * @brief 에뮬 백엔드(DX11 · GL)가 칸 밖 번호(`emulatedSlot`)를 받았을 때 내는 오류 색(자홍)입니다.
 * @details 칸 밖 번호를 슬롯 0 으로 읽지 않는다 — 그러면 그림자 · 원본 색이 엉뚱한 자리에 조용히 나온다. 칸은 PassCB 역할이면 `SW_ENGINE_ROLE( 역할 )` 이,
 *          루트 상수로 받은 인덱스면 패스가 그 텍스처를 건 `SW_EMU_SLOT_<역할>` 이 정한다 — 둘 다 C++ 표(`shaderslot::emulated::kEngineTextureNames`)의 칸이다.
 * @note 칸을 인덱스 값으로 되짚지 않는다. 런타임 값으로 고르는 분기는 엔진 칸을 모두 셰이더에 남겨, 머티리얼 16 칸과 함께 GL 프래그먼트 텍스처 유닛 한도(32)를 넘었다
 *       (Mesa llvmpipe 의 forward_lit 링크 실패 — "Too many fragment shader texture samplers"). 리터럴 칸은 분기가 접혀 그 칸 하나만 남는다.
 */
static const float4 kUnmappedEngineTextureColor = float4( 1, 0, 1, 1 );

static float4 Bindless::sampleIndex( uint index, uint emulatedSlot, float2 uv )
{
    if ( index == kInvalidIndex )
        return float4( 0, 0, 0, 1 );
        // FrameRenderer 가 같은 C++ 표(commitBindlessTextureBindings)로 역할마다 제 칸에 바인딩한다.
    #define SW_OP( tex, smp ) return tex.Sample( smp, uv );
    SW_ENGINE_TEXTURE_SWITCH( emulatedSlot, SW_OP )
    #undef SW_OP
    return kUnmappedEngineTextureColor;
}
/** @brief `sampleIndex` 의 밉 0 판(에뮬) — 화면 미분을 쓰지 않는다. */
static float4 Bindless::sampleIndexLevelZero( uint index, uint emulatedSlot, float2 uv )
{
    if ( index == kInvalidIndex )
        return float4( 0, 0, 0, 1 );
    #define SW_OP( tex, smp ) return tex.SampleLevel( smp, uv, 0.0f );
    SW_ENGINE_TEXTURE_SWITCH( emulatedSlot, SW_OP )
    #undef SW_OP
    return kUnmappedEngineTextureColor;
}
/**
 * @brief 씬 깊이의 2x2 이웃을 **텍스처 연산 한 번**으로 읽습니다 (`GatherRed`).
 * @details 에뮬 백엔드는 깊이가 늘 SceneDepth 칸이다 — 인덱스로 되짚을 필요가 없다. 게더는 필터 모드를 보지 않는다.
 */
static float4 PassTexture::gatherDepthRed( float2 uv )
{
    if ( g_SceneDepthIndex == kInvalidIndex )
        return float4( 1, 1, 1, 1 );
    return SW_ENGINE_TEXTURE( SW_EMU_SLOT_SceneDepth ).GatherRed( SW_ENGINE_SAMPLER( SW_EMU_SLOT_SceneDepth ), PassTexture::toViewRectUV( uv ) );
}
    #if defined( SW_SEPARATE_SAMPLER_EMULATION )
/** @brief DX11: 텍스처는 역할의 칸(Bindless::sampleIndex 와 같은 표), 샘플러는 정적 세트에서 samplerID 로 고른다. */
static float4 Bindless::sampleIndexWith( uint index, uint emulatedSlot, uint samplerID, float2 uv )
{
    if ( index == kInvalidIndex )
        return float4( 0, 0, 0, 1 );
        #define SW_OP( tex, smp ) return Bindless::sampleSlotWith( tex, samplerID, uv );
    SW_ENGINE_TEXTURE_SWITCH( emulatedSlot, SW_OP )
        #undef SW_OP
    return kUnmappedEngineTextureColor;
}
    #else
/** @brief 슬롯 텍스처를 샘플러 없이 가장 가까운 텍셀 하나로 읽습니다(점 샘플 · 클램프) — 결합 샘플러가 선형으로 묶인 OpenGL 에서 점 샘플을 얻는 길이다. */
static float4 Bindless::sampleSlotPoint( Texture2D slotTexture, float2 uv )
{
    float2 size;
    slotTexture.GetDimensions( size.x, size.y );
    const int2 texel = clamp( int2( floor( uv * size ) ), int2( 0, 0 ), int2( size ) - int2( 1, 1 ) );
    return slotTexture.Load( int3( texel, 0 ) );
}
/**
 * @brief OpenGL 은 결합 샘플러뿐(ARB_gl_spirv 는 분리 샘플러를 못 쓴다)이라 칸의 샘플러 상태는 엔진이 정한다(엔진 텍스처 칸은 선형 · 클램프).
 * @details 점 샘플(`SW_SAMPLER_POINT_CLAMP`)을 달라는 호출은 샘플러를 거치지 않고 텍셀을 직접 읽는다 — 안 그러면 정수 업스케일 뷰(`SW_PASS_FLAG_POINT_UPSCALE`)의
 *          Present 가 GL 에서만 선형으로 섞는다. 나머지 samplerID 는 슬롯의 샘플러를 그대로 쓴다.
 */
static float4 Bindless::sampleIndexWith( uint index, uint emulatedSlot, uint samplerID, float2 uv )
{
    if ( samplerID != SW_SAMPLER_POINT_CLAMP )
        return Bindless::sampleIndex( index, emulatedSlot, uv );
    if ( index == kInvalidIndex )
        return float4( 0, 0, 0, 1 );
        #define SW_OP( tex, smp ) return Bindless::sampleSlotPoint( tex, uv );
    SW_ENGINE_TEXTURE_SWITCH( emulatedSlot, SW_OP )
        #undef SW_OP
    return kUnmappedEngineTextureColor;
}
    #endif
    /**
     * @brief 에뮬 백엔드: 비교 샘플러가 없어 2x2 이웃을 게더로 읽어 각각 비교하고 쌍선형으로 섞는다 — DX12 · Vulkan 의 비교 샘플러(LINEAR)와 같은 값이다.
     * @details 한 점만 비교하면 가장자리가 텍셀 계단이고, 하드웨어 비교 백엔드와 그림이 갈린다. 그림자 맵은 두 칸이다 — 방향광 ShadowMap, 점광 · 스폿 LocalShadowMap
     *          (`SW_ENGINE_ROLE( ShadowMap )` · `SW_ENGINE_ROLE( LocalShadowMap )`). 칸은 리터럴이라 고른 칸 하나만 셰이더에 남는다. 다른 칸은 늘 그늘(0)이다 — 조용히 0 번 칸을 읽지 않는다.
     *          게더는 네 텍셀이 만나는 모서리를 가리킨다. 순서는 w (0,0) · z (1,0) · x (0,1) · y (1,1). depth <= 저장값이면 1 (LESS_EQUAL).
     * @note 출구가 하나이고 미분 샘플이 없다. 픽셀 하나가 이 함수를 123 번 펼치는데(탭 41 × 캐스케이드 둘 · 점광), 이른 반환 셋과 미분 샘플 25 갈래(`sampleIndex`)가 있을 때는
     *       FXC 가 탭마다 반환 깃발을 남은 코드 전체에 걸고 라이트 루프를 펼칠 수 있는지까지 따져 forward_lit PSMain 하나가 29 s 였다(한 출구 10 s).
     */
    #define SW_SHADOW_GATHER( slot )                                                                                                                 \
        {                                                                                                                                            \
            float2 size;                                                                                                                             \
            SW_ENGINE_TEXTURE( slot ).GetDimensions( size.x, size.y );                                                                               \
            const float2 texelPosition = uv * size - 0.5f;                                                                                           \
            weight                     = frac( texelPosition );                                                                                      \
            stored                     = SW_ENGINE_TEXTURE( slot ).GatherRed( SW_ENGINE_SAMPLER( slot ), ( floor( texelPosition ) + 1.0f ) / size ); \
        }
static float Bindless::sampleShadowComparison( uint index, uint emulatedSlot, float2 uv, float depth )
{
    float2 weight = float2( 0, 0 );
    float4 stored = float4( 0, 0, 0, 0 );
    if ( emulatedSlot == SW_EMU_SLOT_ShadowMap )
        SW_SHADOW_GATHER( SW_EMU_SLOT_ShadowMap )
    if ( emulatedSlot == SW_EMU_SLOT_LocalShadowMap )
        SW_SHADOW_GATHER( SW_EMU_SLOT_LocalShadowMap )
    const float4 lit = step( depth.xxxx, stored );
    return index != kInvalidIndex ? lerp( lerp( lit.w, lit.z, weight.x ), lerp( lit.x, lit.y, weight.x ), weight.y ) : 1.0f;
}
    #undef SW_SHADOW_GATHER

/** @brief 패스가 칸 @p emulatedSlot(`SW_EMU_SLOT_<역할>`)에 건 엔진 텍스처의 밉 0 텍셀을 읽습니다. 칸 밖이면 오류 색(자홍)을 냅니다 — 조용히 0 번으로 읽지 않는다. */
// 에뮬 백엔드(DX11 · GL)의 셰이더 컴파일은 매개변수 속성 `[[maybe_unused]]` 를 읽지 못한다(X3000) — 쓰지 않는 index 는 이름만 두고 속성을 달지 않는다.
static float4 Bindless::loadEngineTexel( uint index, uint emulatedSlot, int2 texel )
{
    #define SW_OP( tex, smp ) return tex.Load( int3( texel, 0 ) );
    SW_ENGINE_TEXTURE_SWITCH( emulatedSlot, SW_OP )
    #undef SW_OP
    return kUnmappedEngineTextureColor;
}
static uint2 Bindless::getEngineTextureSize( uint index, uint emulatedSlot )
{
    uint2 size = uint2( 0, 0 );
    #define SW_OP( tex, smp ) tex.GetDimensions( size.x, size.y );
    SW_ENGINE_TEXTURE_SWITCH( emulatedSlot, SW_OP )
    #undef SW_OP
    return size;
}
/** @brief 칸 @p emulatedSlot 의 2x2 게더입니다(channel 0 R · 1 G · 2 B). 게더는 필터를 보지 않고 주소 모드(클램프)만 본다. */
static float4 Bindless::gatherEngineChannel( uint index, uint emulatedSlot, uint channel, float2 uv )
{
    #define SW_OP( tex, smp ) return channel == 0u ? tex.GatherRed( smp, uv ) : ( channel == 1u ? tex.GatherGreen( smp, uv ) : tex.GatherBlue( smp, uv ) );
    SW_ENGINE_TEXTURE_SWITCH( emulatedSlot, SW_OP )
    #undef SW_OP
    return kUnmappedEngineTextureColor;
}

    #if defined( SW_STAGE_COMPUTE )
        // 컴퓨트 RW 텍스처 고정 슬롯 u5..u7 — 엔진이 bindComputeUAV( index, SW_SLOT_COMPUTE_TEXUAV0 + 서수 ) 로 건다. index = 서수.
        // GL 은 슬롯마다 묶는 텍스처의 포맷을 셰이더가 정한다(common.hlsli 의 SW_DECLARE_RW_TEXTURE2D). 포함하기 전에 SW_RW_SLOT<n>_GL_FORMAT 을 정의하지 않으면 rgba32f 다.
        #if !defined( SW_RW_SLOT0_GL_FORMAT )
            #define SW_RW_SLOT0_GL_FORMAT "rgba32f"
        #endif
        #if !defined( SW_RW_SLOT1_GL_FORMAT )
            #define SW_RW_SLOT1_GL_FORMAT "rgba32f"
        #endif
        #if !defined( SW_RW_SLOT2_GL_FORMAT )
            #define SW_RW_SLOT2_GL_FORMAT "rgba32f"
        #endif
SW_DECLARE_RW_TEXTURE2D( g_SwRWSlot0, SW_SLOT_COMPUTE_TEXUAV0, SW_GL_IMAGE_UNIT0, SW_RW_SLOT0_GL_FORMAT );
SW_DECLARE_RW_TEXTURE2D( g_SwRWSlot1, SW_SLOT_COMPUTE_TEXUAV1, SW_GL_IMAGE_UNIT1, SW_RW_SLOT1_GL_FORMAT );
SW_DECLARE_RW_TEXTURE2D( g_SwRWSlot2, SW_SLOT_COMPUTE_TEXUAV2, SW_GL_IMAGE_UNIT2, SW_RW_SLOT2_GL_FORMAT );
static void Bindless::storeRwTexture2D( uint index, uint2 texelPosition, float4 value )
{
    if ( index == 0 )
        g_SwRWSlot0[texelPosition] = value;
    else if ( index == 1 )
        g_SwRWSlot1[texelPosition] = value;
    else if ( index == 2 )
        g_SwRWSlot2[texelPosition] = value;
}
static float4 Bindless::loadRwTexture2D( uint index, uint2 texelPosition )
{
    if ( index == 0 )
        return g_SwRWSlot0[texelPosition];
    if ( index == 1 )
        return g_SwRWSlot1[texelPosition];
    if ( index == 2 )
        return g_SwRWSlot2[texelPosition];
    return float4( 0, 0, 0, 0 );
}
    #endif // SW_STAGE_COMPUTE

#endif // SW_NATIVE_BINDLESS

// ---- 11-3) 공통 진입 함수 (네 백엔드, 모든 단계) ------------------------------
// 머티리얼 칸 분기(MaterialTexture 의 칸 읽기)를 정의하는지 — 웹은 칸 수(MATERIAL_TEXTURE_COUNT)가 없으면 정의하지 않는다. 그런 셰이더가 머티리얼 칸을 읽으면
// 정의 없는 함수로 쿠킹이 멈춘다(기본 칸 수로 대신 그리지 않는다). binding.hlsli 는 모든 셰이더가 읽어 전처리기는 "칸을 읽는가" 를 모른다 — 그래서 #error 대신 정의를 뺀다.
// 머티리얼 셰이더는 material_shader.hlsli 가 #error 로 먼저 멈춘다.
#if defined( SW_STAGE_TEXTURE_LIMIT_16 ) && !defined( MATERIAL_TEXTURE_COUNT )
    #define SW_MATERIAL_TEXTURE_SLOTS_DECLARED 0
#else
    #define SW_MATERIAL_TEXTURE_SLOTS_DECLARED 1
#endif
static uint MaterialTexture::toTextureIndex( uint index )
{
    return index == kInvalidIndex ? index : ( index & ~SW_MATERIAL_TEXTURE_DISPLAY_SIGNAL_BIT );
}
/**
 * @brief 표시 신호(sRGB 로 부호화한 UNORM 렌더 타깃)를 샘플한 텍셀을 선형으로 풉니다. 표지는 C++ 가 `Texture2D::isSampledLinear` 로 정한다.
 * @details 언리얼 UWidgetComponent 는 렌더 타깃을 sRGB 로 두어 샘플러가 푼다. 이 엔진은 sRGB 형식을 렌더 타깃으로 만들지 않아 셰이더가 같은 식으로 푼다.
 */
static float4 MaterialTexture::decodeDisplaySignal( uint index, float4 texel )
{
    const bool bDisplaySignal = index != kInvalidIndex && ( index & SW_MATERIAL_TEXTURE_DISPLAY_SIGNAL_BIT ) != 0u;
    return bDisplaySignal ? float4( CommonMath::decodeSRGB( texel.rgb ), texel.a ) : texel;
}
/**
 * @brief 빛 쿠키 아틀라스(패스 역할 `LightCookieAtlas`, 2D · 3D 빛 공용)를 밉 0 으로 읽습니다. 빛 반복 안에서 부르므로 암시 미분을 쓰지 않는다.
 * @details 미분이 든 샘플을 길이가 정해지지 않은 반복에 두면 FXC(DX11)가 반복을 펼치려다 실패한다(X3511). 아틀라스는 밉이 없는 렌더 타깃이라
 *          밉 0 이 곧 그 값이다. 에뮬 백엔드는 아틀라스를 제 칸에 건다(`Bindless::sampleIndex` 의 표). 아틀라스가 없으면 `Bindless::sampleIndex` 와 같이 검정이다.
 */
#if SW_ENGINE_TEXTURE_SAMPLER != 1
    #error PassTexture::sampleLightCookieAtlas 는 엔진 텍스처 샘플러가 정적 샘플러 1 번(g_SwSampler1)이라고 가정한다
#endif
static float4 PassTexture::sampleLightCookieAtlas( float2 uv )
{
    if ( g_LightCookieAtlasIndex == kInvalidIndex )
        return float4( 0, 0, 0, 1 );
#if defined( SW_NATIVE_BINDLESS )
    const uint slot = Bindless::textureSlot( g_LightCookieAtlasIndex );
    #if defined( __spirv__ )
    return g_SwBindlessTex2D[NonUniformResourceIndex( slot )].SampleLevel( SW_SAMPLER_STATE( SW_ENGINE_TEXTURE_SAMPLER ), uv, 0.0f );
    #else
    return g_SwBindlessTex2D[NonUniformResourceIndex( slot )].SampleLevel( g_SwSampler1, uv, 0.0f );
    #endif
#else
    return SW_ENGINE_TEXTURE( SW_EMU_SLOT_LightCookieAtlas ).SampleLevel( SW_ENGINE_SAMPLER( SW_EMU_SLOT_LightCookieAtlas ), uv, 0.0f );
#endif
}
/**
 * @brief 머티리얼이 준 텍스처 인덱스를 샘플링합니다 (머티리얼 데이터의 uint 슬롯).
 * @details Bindless::sampleIndex 와 나누는 이유: 그쪽은 **엔진이 아는 인덱스**(그림자·G버퍼 등) 전용이다.
 *          DX11/OpenGL 은 bindless 가 없어 t0..t3 에 걸린 엔진 텍스처를 인덱스 값 비교로 되짚는
 *          에뮬 경로라, 머티리얼이 준 임의 인덱스는 풀 수 없다 — 그래서 엔진이 머티리얼 텍스처를
 *          t16..t31 에 서수 순서로 걸고 머티리얼 데이터에는 서수를 넣는다. DX12/Vulkan 은 전역 인덱스 그대로다.
 */
#if defined( SW_VIEWMODE_MIPMAPS )
    // 밉 단계 조회 — WGSL 에는 LOD 조회(SPIR-V OpImageQueryLod)가 없어 웹은 텍스처 크기와 화면 미분으로 같은 식을 쓴다(이방성은 빠진다). 나머지는 하드웨어 조회.
    #if defined( SW_NO_TEXTURE_LOD_QUERY )
        #define SW_QUERY_TEXTURE_LOD( textureObject, samplerState, textureUV ) ViewMode::computeTextureLod( textureObject, textureUV )
/** @brief 텍스처 @p textureObject 를 @p uv 에서 읽는 밉 단계입니다(하드웨어 LOD 식 — 텍셀 단위 화면 미분의 더 긴 쪽, log2). */
static float ViewMode::computeTextureLod( Texture2D textureObject, float2 uv )
{
    uint width  = 0u;
    uint height = 0u;
    textureObject.GetDimensions( width, height );
    const float2 texel = uv * float2( width, height );
    const float2 dx    = ddx( texel );
    const float2 dy    = ddy( texel );
    return 0.5f * log2( max( dot( dx, dx ), dot( dy, dy ) ) );
}
    #else
        #define SW_QUERY_TEXTURE_LOD( textureObject, samplerState, textureUV ) textureObject.CalculateLevelOfDetail( samplerState, textureUV )
    #endif
/**
 * @brief 보기 모드 Mipmaps — 머티리얼 텍스처를 읽는 밉 단계를 색으로 바꾼다(유니티 Scene 뷰 Mipmaps 와 같은 목적).
 * @details 확대(밉 0 보다 작다 — 텍스처 해상도가 모자란다)는 파랑, 밉 0 은 초록, 1 노랑, 2 주황, 3 이상 빨강(해상도가 남는다)이다. 텍스처가 없으면 흰색.
 *          픽셀 셰이더에서만 부른다(CalculateLevelOfDetail 은 미분이 필요하다).
 */
static float4 ViewMode::computeMipColor( float lod )
{
    if ( lod < -0.5f )
        return float4( 0.2f, 0.4f, 1.0f, 1.0f );
    const float4 arrColor[4] = { float4( 0.2f, 0.9f, 0.2f, 1.0f ), float4( 1.0f, 0.95f, 0.2f, 1.0f ), float4( 1.0f, 0.55f, 0.1f, 1.0f ), float4( 1.0f, 0.15f, 0.1f, 1.0f ) };
    return arrColor[min( uint( lod + 0.5f ), 3u )];
}
    #if SW_MATERIAL_TEXTURE_SLOTS_DECLARED
static float4 MaterialTexture::sampleMipColor( uint taggedIndex, float2 uv )
{
    const uint index = MaterialTexture::toTextureIndex( taggedIndex );
        #if defined( SW_NATIVE_BINDLESS )
    if ( index == kInvalidIndex )
        return float4( 1, 1, 1, 1 );
    const uint slot = Bindless::textureSlot( index );
            #if defined( __spirv__ )
    return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwBindlessTex2D[NonUniformResourceIndex( slot )], SW_SAMPLER_STATE( SW_MATERIAL_TEXTURE_SAMPLER ), uv ) );
            #else
    return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwBindlessTex2D[NonUniformResourceIndex( slot )], g_SwSampler0, uv ) );
            #endif
        #else
    switch ( index )
    {
            #if defined( SW_SEPARATE_SAMPLER_EMULATION )
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 0
        case 0u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex0, g_SwSampler0, uv ) );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 1
        case 1u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex1, g_SwSampler0, uv ) );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 2
        case 2u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex2, g_SwSampler0, uv ) );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 3
        case 3u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex3, g_SwSampler0, uv ) );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 4
        case 4u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex4, g_SwSampler0, uv ) );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 5
        case 5u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex5, g_SwSampler0, uv ) );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 6
        case 6u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex6, g_SwSampler0, uv ) );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 7
        case 7u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex7, g_SwSampler0, uv ) );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 8
        case 8u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex8, g_SwSampler0, uv ) );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 9
        case 9u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex9, g_SwSampler0, uv ) );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 10
        case 10u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex10, g_SwSampler0, uv ) );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 11
        case 11u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex11, g_SwSampler0, uv ) );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 12
        case 12u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex12, g_SwSampler0, uv ) );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 13
        case 13u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex13, g_SwSampler0, uv ) );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 14
        case 14u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex14, g_SwSampler0, uv ) );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 15
        case 15u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex15, g_SwSampler0, uv ) );
                #endif
            #else
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 0
        case 0u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex0, g_SwMaterialTex0Sampler, uv ) );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 1
        case 1u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex1, g_SwMaterialTex1Sampler, uv ) );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 2
        case 2u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex2, g_SwMaterialTex2Sampler, uv ) );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 3
        case 3u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex3, g_SwMaterialTex3Sampler, uv ) );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 4
        case 4u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex4, g_SwMaterialTex4Sampler, uv ) );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 5
        case 5u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex5, g_SwMaterialTex5Sampler, uv ) );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 6
        case 6u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex6, g_SwMaterialTex6Sampler, uv ) );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 7
        case 7u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex7, g_SwMaterialTex7Sampler, uv ) );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 8
        case 8u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex8, g_SwMaterialTex8Sampler, uv ) );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 9
        case 9u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex9, g_SwMaterialTex9Sampler, uv ) );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 10
        case 10u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex10, g_SwMaterialTex10Sampler, uv ) );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 11
        case 11u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex11, g_SwMaterialTex11Sampler, uv ) );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 12
        case 12u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex12, g_SwMaterialTex12Sampler, uv ) );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 13
        case 13u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex13, g_SwMaterialTex13Sampler, uv ) );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 14
        case 14u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex14, g_SwMaterialTex14Sampler, uv ) );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 15
        case 15u:
            return ViewMode::computeMipColor( SW_QUERY_TEXTURE_LOD( g_SwMaterialTex15, g_SwMaterialTex15Sampler, uv ) );
                #endif
            #endif
        default:
            return float4( 1, 1, 1, 1 );
    }
        #endif
}
    #endif
#endif

// 머티리얼 텍스처 샘플의 단계 갈래는 여기 한 곳이다(R-15) — 픽셀 단계는 뷰의 밉 바이어스(PassCB g_TextureMipBias.x = log2(렌더 높이 / 출력 높이), 배율 1 이면 0)를
// 더해 업스케일한 화면에서 텍스처가 흐려지지 않게 하고(언리얼 r.ViewTextureMipBias · FSR 권장), 미분이 없는 단계(정점 · 컴퓨트 등)는 밉 0 이다. 단계 매크로는
// 셰이더 컴파일러가 컴파일마다 넣는다(SW_SHADER_STAGE_*, ShaderStageInfo). GL · WGSL 은 SPIR-V 에서 옮겨지며 각각 texture(…, bias) · textureSampleBias 가 된다.
#if defined( SW_SHADER_STAGE_PIXEL )
    #if defined( SW_NATIVE_BINDLESS )
static float4 MaterialTexture::sampleIndexTexture( uint index, float2 uv )
{
    // 네이티브 bindless: index 는 배열 전역 인덱스다(표시 신호 표지는 textureSlot 의 마스크가 지운다). 샘플러는 머티리얼 텍스처 샘플러(선형 · 랩)다.
    if ( index == kInvalidIndex )
        return float4( 1, 1, 1, 1 );
    const uint slot = Bindless::textureSlot( index );
        #if defined( __spirv__ )
    return g_SwBindlessTex2D[NonUniformResourceIndex( slot )].SampleBias( SW_SAMPLER_STATE( SW_MATERIAL_TEXTURE_SAMPLER ), uv, g_TextureMipBias.x );
        #else
    return g_SwBindlessTex2D[NonUniformResourceIndex( slot )].SampleBias( g_SwSampler0, uv, g_TextureMipBias.x ); // 머티리얼 샘플러는 정적 0 번(아래 #error 가 지킨다)
        #endif
}
    #else
        #if SW_MATERIAL_TEXTURE_SLOTS_DECLARED
static float4 MaterialTexture::sampleIndexTexture( uint taggedIndex, float2 uv )
{
    const uint index = MaterialTexture::toTextureIndex( taggedIndex );
    // 에뮬 백엔드: index 는 전역 인덱스가 아니라 **머티리얼 텍스처 서수**(0..15)다.
    // 엔진이 그 서수 순서대로 t16..t31 에 바인딩해 둔다. SM5.0 은 리소스 배열 동적 인덱싱이 안 되므로
    // (그건 SM5.1 = D3D12) 리터럴 분기로 고른다 — 칸 수가 16 이라 분기도 16 개다.
    // DX11 은 정적 세트의 머티리얼 샘플러로, GL 은 슬롯의 결합 샘플러(엔진이 머티리얼 샘플러를 건다)로 읽는다.
    switch ( index )
    {
            #if defined( SW_SEPARATE_SAMPLER_EMULATION )
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 0
        case 0u:
            return g_SwMaterialTex0.SampleBias( g_SwSampler0, uv, g_TextureMipBias.x );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 1
        case 1u:
            return g_SwMaterialTex1.SampleBias( g_SwSampler0, uv, g_TextureMipBias.x );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 2
        case 2u:
            return g_SwMaterialTex2.SampleBias( g_SwSampler0, uv, g_TextureMipBias.x );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 3
        case 3u:
            return g_SwMaterialTex3.SampleBias( g_SwSampler0, uv, g_TextureMipBias.x );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 4
        case 4u:
            return g_SwMaterialTex4.SampleBias( g_SwSampler0, uv, g_TextureMipBias.x );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 5
        case 5u:
            return g_SwMaterialTex5.SampleBias( g_SwSampler0, uv, g_TextureMipBias.x );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 6
        case 6u:
            return g_SwMaterialTex6.SampleBias( g_SwSampler0, uv, g_TextureMipBias.x );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 7
        case 7u:
            return g_SwMaterialTex7.SampleBias( g_SwSampler0, uv, g_TextureMipBias.x );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 8
        case 8u:
            return g_SwMaterialTex8.SampleBias( g_SwSampler0, uv, g_TextureMipBias.x );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 9
        case 9u:
            return g_SwMaterialTex9.SampleBias( g_SwSampler0, uv, g_TextureMipBias.x );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 10
        case 10u:
            return g_SwMaterialTex10.SampleBias( g_SwSampler0, uv, g_TextureMipBias.x );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 11
        case 11u:
            return g_SwMaterialTex11.SampleBias( g_SwSampler0, uv, g_TextureMipBias.x );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 12
        case 12u:
            return g_SwMaterialTex12.SampleBias( g_SwSampler0, uv, g_TextureMipBias.x );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 13
        case 13u:
            return g_SwMaterialTex13.SampleBias( g_SwSampler0, uv, g_TextureMipBias.x );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 14
        case 14u:
            return g_SwMaterialTex14.SampleBias( g_SwSampler0, uv, g_TextureMipBias.x );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 15
        case 15u:
            return g_SwMaterialTex15.SampleBias( g_SwSampler0, uv, g_TextureMipBias.x );
                #endif
            #else
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 0
        case 0u:
            return g_SwMaterialTex0.SampleBias( g_SwMaterialTex0Sampler, uv, g_TextureMipBias.x );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 1
        case 1u:
            return g_SwMaterialTex1.SampleBias( g_SwMaterialTex1Sampler, uv, g_TextureMipBias.x );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 2
        case 2u:
            return g_SwMaterialTex2.SampleBias( g_SwMaterialTex2Sampler, uv, g_TextureMipBias.x );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 3
        case 3u:
            return g_SwMaterialTex3.SampleBias( g_SwMaterialTex3Sampler, uv, g_TextureMipBias.x );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 4
        case 4u:
            return g_SwMaterialTex4.SampleBias( g_SwMaterialTex4Sampler, uv, g_TextureMipBias.x );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 5
        case 5u:
            return g_SwMaterialTex5.SampleBias( g_SwMaterialTex5Sampler, uv, g_TextureMipBias.x );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 6
        case 6u:
            return g_SwMaterialTex6.SampleBias( g_SwMaterialTex6Sampler, uv, g_TextureMipBias.x );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 7
        case 7u:
            return g_SwMaterialTex7.SampleBias( g_SwMaterialTex7Sampler, uv, g_TextureMipBias.x );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 8
        case 8u:
            return g_SwMaterialTex8.SampleBias( g_SwMaterialTex8Sampler, uv, g_TextureMipBias.x );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 9
        case 9u:
            return g_SwMaterialTex9.SampleBias( g_SwMaterialTex9Sampler, uv, g_TextureMipBias.x );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 10
        case 10u:
            return g_SwMaterialTex10.SampleBias( g_SwMaterialTex10Sampler, uv, g_TextureMipBias.x );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 11
        case 11u:
            return g_SwMaterialTex11.SampleBias( g_SwMaterialTex11Sampler, uv, g_TextureMipBias.x );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 12
        case 12u:
            return g_SwMaterialTex12.SampleBias( g_SwMaterialTex12Sampler, uv, g_TextureMipBias.x );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 13
        case 13u:
            return g_SwMaterialTex13.SampleBias( g_SwMaterialTex13Sampler, uv, g_TextureMipBias.x );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 14
        case 14u:
            return g_SwMaterialTex14.SampleBias( g_SwMaterialTex14Sampler, uv, g_TextureMipBias.x );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 15
        case 15u:
            return g_SwMaterialTex15.SampleBias( g_SwMaterialTex15Sampler, uv, g_TextureMipBias.x );
                #endif
            #endif
        default:
            return float4( 1, 1, 1, 1 );
    }
}
        #endif
    #endif
#else
static float4 MaterialTexture::sampleIndexTexture( uint index, float2 uv )
{
    return MaterialTexture::sampleLevelTexture( index, uv, 0.0f ); // 암시 미분이 없는 단계 — 밉 0
}
#endif

// 보기 모드 Mipmaps 는 텍스처 색 대신 밉 단계 색을 낸다 — 케이스마다 정의 하나다(백엔드 정의는 sampleIndexTexture).
#if defined( SW_VIEWMODE_MIPMAPS )
static float4 MaterialTexture::sampleIndex( uint index, float2 uv )
{
    return MaterialTexture::sampleMipColor( index, uv );
}
#else
static float4 MaterialTexture::sampleIndex( uint index, float2 uv )
{
    return MaterialTexture::decodeDisplaySignal( index, MaterialTexture::sampleIndexTexture( index, uv ) );
}
#endif

/**
 * @brief 머티리얼 텍스처를 준 밉 단계로 읽습니다 — 정점 · 도메인 셰이더용이다(암시 미분이 없다). 인덱스의 뜻은 `MaterialTexture::sampleIndex` 와 같고 텍스처가 없으면 흰색입니다.
 * @details 툰 외곽선 두께 텍스처(MToon outlineWidthMultiplyTexture)가 밉 0 으로 정점을 밀고, 변위 도메인이 정점 간격에 맞춘 밉으로 높이를 읽는다.
 *          DX11 은 엔진이 머티리얼 슬롯과 정적 샘플러를 정점 셰이더에도 건다.
 */
#if SW_MATERIAL_TEXTURE_SAMPLER != 0
    #error MaterialTexture::sampleLevel 는 머티리얼 샘플러가 정적 샘플러 0 번(g_SwSampler0)이라고 가정한다
#endif
#if SW_MATERIAL_TEXTURE_SLOTS_DECLARED
static float4 MaterialTexture::sampleLevel( uint index, float2 uv, float level )
{
    return MaterialTexture::decodeDisplaySignal( index, MaterialTexture::sampleLevelTexture( index, uv, level ) );
}
static float4 MaterialTexture::sampleLevelTexture( uint taggedIndex, float2 uv, float level )
{
    const uint index = MaterialTexture::toTextureIndex( taggedIndex );
    #if defined( SW_NATIVE_BINDLESS )
    if ( index == kInvalidIndex )
        return float4( 1, 1, 1, 1 );
    const uint slot = Bindless::textureSlot( index );
        #if defined( __spirv__ )
    return g_SwBindlessTex2D[NonUniformResourceIndex( slot )].SampleLevel( SW_SAMPLER_STATE( SW_MATERIAL_TEXTURE_SAMPLER ), uv, level );
        #else
    return g_SwBindlessTex2D[NonUniformResourceIndex( slot )].SampleLevel( g_SwSampler0, uv, level );
        #endif
    #else
    switch ( index )
    {
        #if defined( SW_SEPARATE_SAMPLER_EMULATION )
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 0
        case 0u:
            return g_SwMaterialTex0.SampleLevel( g_SwSampler0, uv, level );
            #endif
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 1
        case 1u:
            return g_SwMaterialTex1.SampleLevel( g_SwSampler0, uv, level );
            #endif
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 2
        case 2u:
            return g_SwMaterialTex2.SampleLevel( g_SwSampler0, uv, level );
            #endif
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 3
        case 3u:
            return g_SwMaterialTex3.SampleLevel( g_SwSampler0, uv, level );
            #endif
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 4
        case 4u:
            return g_SwMaterialTex4.SampleLevel( g_SwSampler0, uv, level );
            #endif
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 5
        case 5u:
            return g_SwMaterialTex5.SampleLevel( g_SwSampler0, uv, level );
            #endif
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 6
        case 6u:
            return g_SwMaterialTex6.SampleLevel( g_SwSampler0, uv, level );
            #endif
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 7
        case 7u:
            return g_SwMaterialTex7.SampleLevel( g_SwSampler0, uv, level );
            #endif
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 8
        case 8u:
            return g_SwMaterialTex8.SampleLevel( g_SwSampler0, uv, level );
            #endif
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 9
        case 9u:
            return g_SwMaterialTex9.SampleLevel( g_SwSampler0, uv, level );
            #endif
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 10
        case 10u:
            return g_SwMaterialTex10.SampleLevel( g_SwSampler0, uv, level );
            #endif
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 11
        case 11u:
            return g_SwMaterialTex11.SampleLevel( g_SwSampler0, uv, level );
            #endif
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 12
        case 12u:
            return g_SwMaterialTex12.SampleLevel( g_SwSampler0, uv, level );
            #endif
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 13
        case 13u:
            return g_SwMaterialTex13.SampleLevel( g_SwSampler0, uv, level );
            #endif
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 14
        case 14u:
            return g_SwMaterialTex14.SampleLevel( g_SwSampler0, uv, level );
            #endif
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 15
        case 15u:
            return g_SwMaterialTex15.SampleLevel( g_SwSampler0, uv, level );
            #endif
        #else
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 0
        case 0u:
            return g_SwMaterialTex0.SampleLevel( g_SwMaterialTex0Sampler, uv, level );
            #endif
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 1
        case 1u:
            return g_SwMaterialTex1.SampleLevel( g_SwMaterialTex1Sampler, uv, level );
            #endif
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 2
        case 2u:
            return g_SwMaterialTex2.SampleLevel( g_SwMaterialTex2Sampler, uv, level );
            #endif
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 3
        case 3u:
            return g_SwMaterialTex3.SampleLevel( g_SwMaterialTex3Sampler, uv, level );
            #endif
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 4
        case 4u:
            return g_SwMaterialTex4.SampleLevel( g_SwMaterialTex4Sampler, uv, level );
            #endif
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 5
        case 5u:
            return g_SwMaterialTex5.SampleLevel( g_SwMaterialTex5Sampler, uv, level );
            #endif
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 6
        case 6u:
            return g_SwMaterialTex6.SampleLevel( g_SwMaterialTex6Sampler, uv, level );
            #endif
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 7
        case 7u:
            return g_SwMaterialTex7.SampleLevel( g_SwMaterialTex7Sampler, uv, level );
            #endif
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 8
        case 8u:
            return g_SwMaterialTex8.SampleLevel( g_SwMaterialTex8Sampler, uv, level );
            #endif
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 9
        case 9u:
            return g_SwMaterialTex9.SampleLevel( g_SwMaterialTex9Sampler, uv, level );
            #endif
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 10
        case 10u:
            return g_SwMaterialTex10.SampleLevel( g_SwMaterialTex10Sampler, uv, level );
            #endif
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 11
        case 11u:
            return g_SwMaterialTex11.SampleLevel( g_SwMaterialTex11Sampler, uv, level );
            #endif
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 12
        case 12u:
            return g_SwMaterialTex12.SampleLevel( g_SwMaterialTex12Sampler, uv, level );
            #endif
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 13
        case 13u:
            return g_SwMaterialTex13.SampleLevel( g_SwMaterialTex13Sampler, uv, level );
            #endif
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 14
        case 14u:
            return g_SwMaterialTex14.SampleLevel( g_SwMaterialTex14Sampler, uv, level );
            #endif
            #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 15
        case 15u:
            return g_SwMaterialTex15.SampleLevel( g_SwMaterialTex15Sampler, uv, level );
            #endif
        #endif
        default:
            return float4( 1, 1, 1, 1 );
    }
    #endif
}
#endif

/**
 * @brief 머티리얼 텍스처를 준 UV 미분으로 읽습니다(밉 단계를 미분이 고른다). 인덱스의 뜻은 `MaterialTexture::sampleIndex` 와 같고 텍스처가 없으면 흰색입니다.
 * @details 아틀라스 타일을 `frac` 로 되풀이하는 셰이더(복셀 블록 — voxel_blocks.hlsl)가 쓴다. 되풀이 경계에서 암시 미분이 튀어 가장 작은 밉으로 읽는 줄무늬를
 *          연속인 UV 의 미분으로 막는다(언리얼 `Texture2DSampleGrad` · 유니티 `SAMPLE_TEXTURE2D_GRAD` 자리). 뷰의 밉 바이어스는 미분을 2^바이어스 배로 늘여 같게 맞춘다.
 *          보기 모드 Mipmaps 는 `sampleIndex` 처럼 밉 단계 색을 낸다.
 */
#if SW_MATERIAL_TEXTURE_SLOTS_DECLARED
static float4 MaterialTexture::sampleGrad( uint index, float2 uv, float2 gradX, float2 gradY )
{
    #if defined( SW_VIEWMODE_MIPMAPS )
    return MaterialTexture::sampleMipColorGrad( index, gradX, gradY );
    #else
    return MaterialTexture::decodeDisplaySignal( index, MaterialTexture::sampleGradTexture( index, uv, gradX, gradY ) );
    #endif
}
    #if defined( SW_VIEWMODE_MIPMAPS )
static float4 MaterialTexture::sampleMipColorGrad( uint taggedIndex, float2 gradX, float2 gradY )
{
    if ( MaterialTexture::toTextureIndex( taggedIndex ) == kInvalidIndex )
        return float4( 1, 1, 1, 1 );
    // 하드웨어 LOD 와 같은 식: 텍셀 단위 미분 길이의 큰 쪽의 log2(CalculateLevelOfDetail 의 등방 근사).
    const float2 size   = MaterialTexture::computeSize( taggedIndex );
    const float2 texelX = gradX * size;
    const float2 texelY = gradY * size;
    return ViewMode::computeMipColor( 0.5f * log2( max( max( dot( texelX, texelX ), dot( texelY, texelY ) ), 1e-12f ) ) );
}
    #endif
static float4 MaterialTexture::sampleGradTexture( uint taggedIndex, float2 uv, float2 gradX, float2 gradY )
{
    const uint index = MaterialTexture::toTextureIndex( taggedIndex );
    #if defined( SW_VIEWMODE_MIPMAPS )
    return MaterialTexture::sampleMipColorGrad( index, gradX, gradY );
    #else
    const float biasScale = exp2( g_TextureMipBias.x );
    gradX *= biasScale;
    gradY *= biasScale;
        #if defined( SW_NATIVE_BINDLESS )
    if ( index == kInvalidIndex )
        return float4( 1, 1, 1, 1 );
    const uint slot = Bindless::textureSlot( index );
            #if defined( __spirv__ )
    return g_SwBindlessTex2D[NonUniformResourceIndex( slot )].SampleGrad( SW_SAMPLER_STATE( SW_MATERIAL_TEXTURE_SAMPLER ), uv, gradX, gradY );
            #else
    return g_SwBindlessTex2D[NonUniformResourceIndex( slot )].SampleGrad( g_SwSampler0, uv, gradX, gradY );
            #endif
        #else
    switch ( index )
    {
            #if defined( SW_SEPARATE_SAMPLER_EMULATION )
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 0
        case 0u:
            return g_SwMaterialTex0.SampleGrad( g_SwSampler0, uv, gradX, gradY );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 1
        case 1u:
            return g_SwMaterialTex1.SampleGrad( g_SwSampler0, uv, gradX, gradY );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 2
        case 2u:
            return g_SwMaterialTex2.SampleGrad( g_SwSampler0, uv, gradX, gradY );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 3
        case 3u:
            return g_SwMaterialTex3.SampleGrad( g_SwSampler0, uv, gradX, gradY );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 4
        case 4u:
            return g_SwMaterialTex4.SampleGrad( g_SwSampler0, uv, gradX, gradY );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 5
        case 5u:
            return g_SwMaterialTex5.SampleGrad( g_SwSampler0, uv, gradX, gradY );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 6
        case 6u:
            return g_SwMaterialTex6.SampleGrad( g_SwSampler0, uv, gradX, gradY );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 7
        case 7u:
            return g_SwMaterialTex7.SampleGrad( g_SwSampler0, uv, gradX, gradY );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 8
        case 8u:
            return g_SwMaterialTex8.SampleGrad( g_SwSampler0, uv, gradX, gradY );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 9
        case 9u:
            return g_SwMaterialTex9.SampleGrad( g_SwSampler0, uv, gradX, gradY );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 10
        case 10u:
            return g_SwMaterialTex10.SampleGrad( g_SwSampler0, uv, gradX, gradY );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 11
        case 11u:
            return g_SwMaterialTex11.SampleGrad( g_SwSampler0, uv, gradX, gradY );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 12
        case 12u:
            return g_SwMaterialTex12.SampleGrad( g_SwSampler0, uv, gradX, gradY );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 13
        case 13u:
            return g_SwMaterialTex13.SampleGrad( g_SwSampler0, uv, gradX, gradY );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 14
        case 14u:
            return g_SwMaterialTex14.SampleGrad( g_SwSampler0, uv, gradX, gradY );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 15
        case 15u:
            return g_SwMaterialTex15.SampleGrad( g_SwSampler0, uv, gradX, gradY );
                #endif
            #else
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 0
        case 0u:
            return g_SwMaterialTex0.SampleGrad( g_SwMaterialTex0Sampler, uv, gradX, gradY );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 1
        case 1u:
            return g_SwMaterialTex1.SampleGrad( g_SwMaterialTex1Sampler, uv, gradX, gradY );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 2
        case 2u:
            return g_SwMaterialTex2.SampleGrad( g_SwMaterialTex2Sampler, uv, gradX, gradY );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 3
        case 3u:
            return g_SwMaterialTex3.SampleGrad( g_SwMaterialTex3Sampler, uv, gradX, gradY );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 4
        case 4u:
            return g_SwMaterialTex4.SampleGrad( g_SwMaterialTex4Sampler, uv, gradX, gradY );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 5
        case 5u:
            return g_SwMaterialTex5.SampleGrad( g_SwMaterialTex5Sampler, uv, gradX, gradY );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 6
        case 6u:
            return g_SwMaterialTex6.SampleGrad( g_SwMaterialTex6Sampler, uv, gradX, gradY );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 7
        case 7u:
            return g_SwMaterialTex7.SampleGrad( g_SwMaterialTex7Sampler, uv, gradX, gradY );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 8
        case 8u:
            return g_SwMaterialTex8.SampleGrad( g_SwMaterialTex8Sampler, uv, gradX, gradY );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 9
        case 9u:
            return g_SwMaterialTex9.SampleGrad( g_SwMaterialTex9Sampler, uv, gradX, gradY );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 10
        case 10u:
            return g_SwMaterialTex10.SampleGrad( g_SwMaterialTex10Sampler, uv, gradX, gradY );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 11
        case 11u:
            return g_SwMaterialTex11.SampleGrad( g_SwMaterialTex11Sampler, uv, gradX, gradY );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 12
        case 12u:
            return g_SwMaterialTex12.SampleGrad( g_SwMaterialTex12Sampler, uv, gradX, gradY );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 13
        case 13u:
            return g_SwMaterialTex13.SampleGrad( g_SwMaterialTex13Sampler, uv, gradX, gradY );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 14
        case 14u:
            return g_SwMaterialTex14.SampleGrad( g_SwMaterialTex14Sampler, uv, gradX, gradY );
                #endif
                #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 15
        case 15u:
            return g_SwMaterialTex15.SampleGrad( g_SwMaterialTex15Sampler, uv, gradX, gradY );
                #endif
            #endif
        default:
            return float4( 1, 1, 1, 1 );
    }
        #endif
    #endif
}
#endif

/** @brief 머티리얼 텍스처의 크기(텍셀)입니다. 텍스처가 없으면 (1, 1) 입니다. 인덱스의 뜻은 `MaterialTexture::sampleIndex` 와 같습니다. */
#if SW_MATERIAL_TEXTURE_SLOTS_DECLARED
static float2 MaterialTexture::computeSize( uint taggedIndex )
{
    const uint index  = MaterialTexture::toTextureIndex( taggedIndex );
    uint       width  = 1u;
    uint       height = 1u;
    #if defined( SW_NATIVE_BINDLESS )
    if ( index != kInvalidIndex )
        g_SwBindlessTex2D[NonUniformResourceIndex( Bindless::textureSlot( index ) )].GetDimensions( width, height );
    #else
        #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 0
    if ( index == 0u )
        g_SwMaterialTex0.GetDimensions( width, height );
        #endif
        #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 1
    if ( index == 1u )
        g_SwMaterialTex1.GetDimensions( width, height );
        #endif
        #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 2
    if ( index == 2u )
        g_SwMaterialTex2.GetDimensions( width, height );
        #endif
        #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 3
    if ( index == 3u )
        g_SwMaterialTex3.GetDimensions( width, height );
        #endif
        #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 4
    if ( index == 4u )
        g_SwMaterialTex4.GetDimensions( width, height );
        #endif
        #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 5
    if ( index == 5u )
        g_SwMaterialTex5.GetDimensions( width, height );
        #endif
        #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 6
    if ( index == 6u )
        g_SwMaterialTex6.GetDimensions( width, height );
        #endif
        #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 7
    if ( index == 7u )
        g_SwMaterialTex7.GetDimensions( width, height );
        #endif
        #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 8
    if ( index == 8u )
        g_SwMaterialTex8.GetDimensions( width, height );
        #endif
        #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 9
    if ( index == 9u )
        g_SwMaterialTex9.GetDimensions( width, height );
        #endif
        #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 10
    if ( index == 10u )
        g_SwMaterialTex10.GetDimensions( width, height );
        #endif
        #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 11
    if ( index == 11u )
        g_SwMaterialTex11.GetDimensions( width, height );
        #endif
        #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 12
    if ( index == 12u )
        g_SwMaterialTex12.GetDimensions( width, height );
        #endif
        #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 13
    if ( index == 13u )
        g_SwMaterialTex13.GetDimensions( width, height );
        #endif
        #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 14
    if ( index == 14u )
        g_SwMaterialTex14.GetDimensions( width, height );
        #endif
        #if SW_MATERIAL_TEXTURE_SLOT_LIMIT > 15
    if ( index == 15u )
        g_SwMaterialTex15.GetDimensions( width, height );
        #endif
    #endif
    return float2( max( width, 1u ), max( height, 1u ) );
}
#endif

/**
 * @brief 머티리얼 텍스처를 **점 필터**로 읽습니다(픽셀 아트). UV 를 텍셀 중심에 붙여 선형 샘플러로도 텍셀 하나만 읽게 합니다.
 * @details 샘플러를 바꾸지 않는 이유: GL 은 결합 샘플러라 슬롯의 샘플러를 셰이더가 고를 수 없다 — 네 백엔드가 같은 식으로 같은 그림을 내게
 *          UV 를 붙인다. 확대(텍셀 하나가 화면 픽셀 하나 이상)에서는 붙인 UV 의 미분이 텍셀 하나를 넘지 않아 밉 0 을 읽는다.
 */
static float4 MaterialTexture::samplePoint( uint index, float2 uv )
{
    const float2 size = MaterialTexture::computeSize( index );
    return MaterialTexture::sampleIndex( index, ( floor( uv * size ) + 0.5f ) / size );
}

static float4 PassTexture::sampleShadow( float2 uv )
{
    return Bindless::sampleIndex( SW_ENGINE_ROLE( ShadowMap ), uv );
}
/**
 * @brief 지난 프레임 첨부(TAA 히스토리)를 알베도 역할로 읽는다 — 지난 프레임의 사각형 배율이라 배율 단계가 바뀐 프레임에도 히스토리를 버리지 않는다.
 * @details 히스토리는 TAA 출력의 사본이라 출력 해상도 공간이다 — 가장자리 반 텍셀 상한은 출력 풀 텍셀(g_OutputRectSize.zw)로 잰다. 업스케일하지 않으면 렌더 풀 텍셀과 같다.
 */
static float4 PassTexture::sampleAlbedoPrevious( float2 uv )
{
    return Bindless::sampleIndex( SW_ENGINE_ROLE( GBufferAlbedo ), PassTexture::scaleToViewRect( uv, g_ViewRectScale.zw, g_OutputRectSize.zw ) );
}
/**
 * @brief 이름 바인딩 패스(풀스크린 · `_inputBinding="Name"` 컴퓨트)가 건 입력 · 출력 기록을 읽습니다. 번호가 kInvalidIndex 면(빠진 입력 · 버린 기록) (0, 0, 0, 1) 입니다.
 * @details 네이티브 bindless 는 번호가 전역 SRV 번호이고, 에뮬은 머티리얼 칸 서수다. 엔진이 입력 차례대로 t16+k 에 건다(언리얼 D3D11 RHI 가 매개변수마다 레지스터를 두는 자리).
 *          에뮬 칸의 샘플러는 머티리얼 샘플러(선형 · 랩)라 UV 를 반 텍셀 안쪽으로 자른다. 밉 없는 첨부에서는 클램프 샘플러와 같은 값이다.
 *          웹은 셰이더 머리에 MATERIAL_TEXTURE_COUNT(입력 + 기록 수)를 적어야 정의된다(머티리얼 칸을 빌리는 다른 셰이더와 같다).
 */
#if SW_MATERIAL_TEXTURE_SLOTS_DECLARED
static float4 PassTexture::sampleNamedAt( uint index, float2 fullUV )
{
    if ( index == kInvalidIndex )
        return float4( 0, 0, 0, 1 );
    #if defined( SW_NATIVE_BINDLESS )
    return Bindless::sampleArrayWith( index, SW_ENGINE_TEXTURE_SAMPLER, fullUV );
    #else
    const float2 halfTexel = 0.5f / MaterialTexture::computeSize( index );
    return MaterialTexture::sampleLevelTexture( index, clamp( fullUV, halfTexel, 1.0f - halfTexel ), 0.0f );
    #endif
}
static float4 PassTexture::sampleNamed( uint index, float2 uv )
{
    return PassTexture::sampleNamedAt( index, PassTexture::toViewRectUV( uv ) );
}
static float4 PassTexture::sampleNamedPrevious( uint index, float2 uv )
{
    return PassTexture::sampleNamedAt( index, PassTexture::toPreviousViewRectUV( uv ) );
}
/** @brief 이름으로 건 텍스처의 크기(텍셀)입니다. 없으면 (1, 1). 컴퓨트는 PassCB 의 뷰 사각형이 없어 이 크기와 텍셀로 읽는다. */
static uint2 PassTexture::getNamedSize( uint index )
{
    if ( index == kInvalidIndex )
        return uint2( 1, 1 );
    #if defined( SW_NATIVE_BINDLESS )
    uint2 size;
    g_SwBindlessTex2D[NonUniformResourceIndex( Bindless::textureSlot( index ) )].GetDimensions( size.x, size.y );
    return max( size, uint2( 1, 1 ) );
    #else
    return uint2( MaterialTexture::computeSize( index ) );
    #endif
}
/** @brief 이름으로 건 텍스처의 밉 0 텍셀 하나입니다. 텍셀은 가장자리로 클램프한다. 에뮬은 칸 샘플러로 텍셀 가운데를 읽는다(쌍선형 가중치가 1 이라 Load 와 같은 값). */
static float4 PassTexture::loadNamed( uint index, int2 texel )
{
    if ( index == kInvalidIndex )
        return float4( 0, 0, 0, 1 );
    const uint2 size    = PassTexture::getNamedSize( index );
    const int2  clamped = clamp( texel, int2( 0, 0 ), int2( size ) - int2( 1, 1 ) );
    #if defined( SW_NATIVE_BINDLESS )
    return g_SwBindlessTex2D[NonUniformResourceIndex( Bindless::textureSlot( index ) )].Load( int3( clamped, 0 ) );
    #else
    return MaterialTexture::sampleLevelTexture( index, ( float2( clamped ) + 0.5f ) / float2( size ), 0.0f );
    #endif
}
#endif
static float4 PassTexture::sampleAlbedo( float2 uv )
{
    return Bindless::sampleIndex( SW_ENGINE_ROLE( GBufferAlbedo ), PassTexture::toViewRectUV( uv ) );
}
/** @brief G버퍼 노멀 칸(R16G16_SNORM 의 옥타헤드럴 좌표 `.xy`)을 단위 노멀로 푼다 — 쓰는 쪽은 12 절 SurfaceOutput::pack 하나다. */
static float3 PassTexture::sampleNormal( float2 uv )
{
    return Octahedral::decode( Bindless::sampleIndex( SW_ENGINE_ROLE( GBufferNormal ), PassTexture::toViewRectUV( uv ) ).xy );
}
static float4 PassTexture::sampleGbufferMaterial( float2 uv )
{
    return Bindless::sampleIndex( SW_ENGINE_ROLE( GBufferMaterial ), PassTexture::toViewRectUV( uv ) );
}
/** @brief G버퍼 머티리얼 칸을 읽어 푼다 — 쓰는 쪽은 12 절 SurfaceOutput::encodeGbufferMaterial 하나다(r 금속도, g 거칠기, b 반사율, a 머티리얼 가림). */
static void PassTexture::loadGbufferMaterial( float2 uv, out float outRoughness, out float outMetallic, out float outSpecular, out float outOcclusion )
{
    const float4 encoded = PassTexture::sampleGbufferMaterial( uv );
    outMetallic          = encoded.r;
    outRoughness         = encoded.g;
    outSpecular          = encoded.b;
    outOcclusion         = encoded.a;
}
static float4 PassTexture::sampleGbufferCustomData( float2 uv )
{
    return Bindless::sampleIndex( SW_ENGINE_ROLE( GBufferCustomData ), PassTexture::toViewRectUV( uv ) );
}
static float4 PassTexture::sampleDepth( float2 uv )
{
    return Bindless::sampleIndex( SW_ENGINE_ROLE( SceneDepth ), PassTexture::toViewRectUV( uv ) );
}
static float4 PassTexture::sampleSource( float2 uv )
{
    return Bindless::sampleIndex( SW_ENGINE_ROLE( SourceColor ), PassTexture::toSourceViewRectUV( uv ) );
}
/**
 * @brief 화면과 1:1 인 전체화면 패스 전용 — 텍셀 중심에 정확히 떨어지므로 선형 필터가 **할 일이 없다**.
 * @details 그런데도 값은 공짜가 아니다: 선형 샘플은 텍셀 넷을 읽어 섞고, 깊이 같은 포맷은 그 경로가
 *          더 비싸다. 배율이 1 이 아닌 패스(블룸의 바이리니어 2탭 같은 것)에는 쓰면 안 된다 —
 *          거기서는 섞는 것이 목적이다.
 * @note CLAMP 인 것도 의미가 있다. 화면 가장자리에서 한 텍셀 비낀 샘플이 WRAP 이면 반대편을 읽는다.
 */
static float4 PassTexture::sampleDepthPoint( float2 uv )
{
    return Bindless::sampleIndexWith( SW_ENGINE_ROLE( SceneDepth ), SW_SAMPLER_POINT_CLAMP, PassTexture::toViewRectUV( uv ) );
}
static float4 PassTexture::sampleSourcePoint( float2 uv )
{
    return Bindless::sampleIndexWith( SW_ENGINE_ROLE( SourceColor ), SW_SAMPLER_POINT_CLAMP, PassTexture::toSourceViewRectUV( uv ) );
}
static float4 PassTexture::sampleSourceLevelZero( float2 uv )
{
    return Bindless::sampleIndexLevelZero( SW_ENGINE_ROLE( SourceColor ), PassTexture::toSourceViewRectUV( uv ) );
}
/**
 * @brief 깊이의 십자 다섯 칸(중심 + 상하좌우 한 텍셀)을 읽습니다 — 게더가 있으면 **두 번**에 끝낸다.
 * @details 반 텍셀 비낀 두 게더의 2x2 가 십자 다섯 칸을 정확히 덮는다(중심은 둘 다에 들어 있다).
 *          같은 텍셀을 읽으므로 점 샘플 다섯 번과 **값이 같다** — 근사가 아니다.
 * @note `outNeighborDepth` 의 **순서는 약속하지 않는다.** 게더 성분 순서는 백엔드마다 다를 수 있고,
 *       쓰는 쪽(외곽선)이 네 이웃의 **합**만 보므로 순서가 결과를 바꾸지 않는다. 방향이 필요한
 *       계산에는 쓰지 말 것.
 */
static void PassTexture::sampleDepthCross( float2 uv, float2 texel, out float outCenterDepth, out float4 outNeighborDepth )
{
    // **반 텍셀이 아니라 1/4 텍셀이다.** 정확히 텍셀 모서리에 찍으면 어느 2x2 를 잡을지가 반올림에
    // 달려 버려 백엔드·드라이버마다 갈릴 수 있다. 1/4 은 의도한 2x2 안쪽이라 어디서든 같은 넷이다.
    float4 gatherHi  = PassTexture::gatherDepthRed( uv + texel * 0.25f );
    float4 gatherLo  = PassTexture::gatherDepthRed( uv - texel * 0.25f );
    outCenterDepth   = gatherHi.w;
    outNeighborDepth = float4( gatherHi.z, gatherHi.x, gatherLo.x, gatherLo.z );
}
/** @brief 접촉 그림자 마스크(채널 넷 = 접촉 그림자 빛 넷). 패스가 걸지 않았으면(파이프라인에 없음 · 켠 빛 없음 · 반투명) 가림 없음(1)이다. */
static float4 PassTexture::sampleSkyClouds( float2 uv )
{
    if ( g_SkyCloudsIndex == kInvalidIndex )
        return float4( 0.0f, 0.0f, 0.0f, 0.0f );
    return Bindless::sampleIndexLevelZero( SW_ENGINE_ROLE( SkyClouds ), PassTexture::toViewRectUV( uv ) );
}
static float4 PassTexture::sampleContactShadow( float2 uv )
{
    if ( g_ContactShadowIndex == kInvalidIndex )
        return float4( 1, 1, 1, 1 );
    return Bindless::sampleIndexLevelZero( SW_ENGINE_ROLE( ContactShadow ), PassTexture::toViewRectUV( uv ) ); // 빛 루프 안에서 읽는다 — 미분 없는 밉 0(마스크는 화면과 같은 크기라 밉이 없다)
}

static const float kSkyAerialSliceKm        = 1.0f;   // 공중 원근 LUT 조각 하나의 깊이(km) — 조각 s 는 (s + 1) km 까지의 값이다(sky.hlsl 의 굽기와 같다)
static const float kCloudShadowHalfExtentKm = 8.0f;   // 구름 그림자 맵이 덮는 정사각형의 반폭(km, 눈이 가운데) — volumetric_clouds.hlsl 의 굽기와 같다
static const float kCloudShadowMinSunY      = 0.02f;  // 해가 이보다 낮으면 그림자 맵을 읽지 않는다(층을 거의 수평으로 지나 맵 밖이다)
static const float kWorldMetersToKm         = 0.001f; // 월드 단위는 m 이고 대기 · 구름 식은 km 다

/**
 * @brief 공중 원근 LUT(sky.hlsl `SW_PASS_SKY_AERIAL_PERSPECTIVE`)를 화면 UV @p uv · 시선 거리 @p distanceKm 에서 읽는다 — 칸 안은 쌍선형, 조각 사이는 선형이다.
 * @details 조각은 가로로 이어 붙였다(조각 수 = 가로 / 세로). 칸 가장자리 반 텍셀 안으로 자르므로 옆 조각이 섞이지 않는다. 첫 조각보다 가까우면 거리 0 의 (0, 0, 0, 1)과 섞는다.
 *          UV 는 뷰포트 안 좌표(풀 UV 가 아니다) — LUT 는 뷰 크기와 무관한 고정 크기이고 화면 칸을 g_InvViewProj 로 구웠다.
 */
static float4 PassTexture::sampleSkyAerialPerspective( float2 uv, float distanceKm )
{
    if ( g_SkyAerialPerspectiveIndex == kInvalidIndex )
        return float4( 0.0f, 0.0f, 0.0f, 1.0f );
    const float2 size          = float2( Bindless::getEngineTextureSize( SW_ENGINE_ROLE( SkyAerialPerspective ) ) );
    const float  sliceCount    = max( floor( size.x / max( size.y, 1.0f ) + 0.5f ), 1.0f );
    const float2 cellUv        = clamp( uv, 0.5f / size.y, 1.0f - 0.5f / size.y );
    const float  slicePosition = distanceKm / kSkyAerialSliceKm - 1.0f;
    const float  lowerSlice    = clamp( floor( slicePosition ), 0.0f, sliceCount - 1.0f );
    const float  upperSlice    = min( lowerSlice + 1.0f, sliceCount - 1.0f );
    const float4 lower         = Bindless::sampleIndexLevelZero( SW_ENGINE_ROLE( SkyAerialPerspective ), float2( ( lowerSlice + cellUv.x ) / sliceCount, cellUv.y ) );
    const float4 upper         = Bindless::sampleIndexLevelZero( SW_ENGINE_ROLE( SkyAerialPerspective ), float2( ( upperSlice + cellUv.x ) / sliceCount, cellUv.y ) );
    const float4 beyondFirst   = lerp( lower, upper, saturate( slicePosition - lowerSlice ) );
    return slicePosition < 0.0f ? lerp( float4( 0.0f, 0.0f, 0.0f, 1.0f ), lower, saturate( distanceKm / kSkyAerialSliceKm ) ) : beyondFirst;
}

/**
 * @brief 구름 그림자 맵(volumetric_clouds.hlsl `SW_PASS_CLOUD_SHADOW`)에서 월드 점 @p worldPosition 이 해 @p toSun 쪽으로 받는 구름 전달률을 읽는다.
 * @details 구름 층은 눈을 따라온다 — 점을 눈 기준 km 로 옮겨 해 쪽 반직선이 층 가운데 평면을 지나는 자리를 맵 UV 로 쓴다(굽기와 같은 식). 눈은 (0, 0, 1, 0) 의 역투영이고
 *          직교 뷰는 화면 가운데의 가까운 면 점이다(fog.hlsl 과 같은 판정). 웹은 읽지 않는다 — 포워드 셰이더의 단계 텍스처 한도(16)에 칸 하나를 더 쓰지 않는다(비 가림 맵과 같은 갈래).
 */
static float PassTexture::sampleCloudShadow( float3 worldPosition, float3 toSun )
{
    float transmittance = 1.0f;
#if !defined( SW_STAGE_TEXTURE_LIMIT_16 )
    SW_BRANCH if ( g_CloudShadowIndex != kInvalidIndex && toSun.y >= kCloudShadowMinSunY )
    {
        const float4 eyeHomogeneous    = mul( float4( 0.0f, 0.0f, 1.0f, 0.0f ), g_InvViewProj );
        const float4 centerHomogeneous = mul( float4( 0.0f, 0.0f, 0.0f, 1.0f ), g_InvViewProj );
        const float3 eye               = abs( eyeHomogeneous.w ) > 1.0e-6f ? eyeHomogeneous.xyz / eyeHomogeneous.w : centerHomogeneous.xyz / centerHomogeneous.w;
        const float3 relativeKm        = ( worldPosition - eye ) * kWorldMetersToKm;
        const float  middleKm          = g_SkyCloudShape.y + g_SkyCloudVolume.x * 0.5f;
        const float2 planeKm           = relativeKm.xz + toSun.xz * ( ( middleKm - relativeKm.y ) / toSun.y );
        const float2 uv                = planeKm / ( 2.0f * kCloudShadowHalfExtentKm ) + 0.5f;
        const bool   bInside           = all( uv >= 0.0f ) && all( uv <= 1.0f );
        const float  value             = Bindless::sampleIndexLevelZero( SW_ENGINE_ROLE( CloudShadow ), saturate( uv ) ).r;
        transmittance                  = bInside ? value : 1.0f;
    }
#endif
    return transmittance;
}
/**
 * @brief DBuffer 데칼 셋(Decal 패스 출력 — decal.hlsl 머리말의 인코딩)을 픽셀 @p pixelPosition(SV_POSITION.xy, 텍셀 가운데)의 텍셀로 읽는다. 밉 0 · 미분 없음이다.
 * @details 베이스 패스는 뷰 사각형의 원점에서 그리므로 풀 UV 는 픽셀 × (1 / 풀 크기)다. 걸지 않았으면(데칼이 없는 뷰 · DBuffer 없는 파이프라인) 무효 인덱스의 기본값
 *          (0, 0, 0, 1)이 곧 DBuffer 클리어 값 — "덮지 않음" 이다(Bindless::sampleIndexLevelZero). 따로 갈래를 두지 않는다.
 */
static float4 PassTexture::loadDBufferA( float2 pixelPosition )
{
    return Bindless::sampleIndexLevelZero( SW_ENGINE_ROLE( DBufferA ), pixelPosition * g_ViewRectSize.zw );
}
static float4 PassTexture::loadDBufferB( float2 pixelPosition )
{
    return Bindless::sampleIndexLevelZero( SW_ENGINE_ROLE( DBufferB ), pixelPosition * g_ViewRectSize.zw );
}
static float4 PassTexture::loadDBufferC( float2 pixelPosition )
{
    return Bindless::sampleIndexLevelZero( SW_ENGINE_ROLE( DBufferC ), pixelPosition * g_ViewRectSize.zw );
}
/**
 * @brief AO 화면 버퍼의 텍셀(r = 가림, gba = 굽은 노멀 0.5 + 0.5 × n). 파이프라인에 AO 패스가 없으면(인덱스 무효) 가림 1 · 굽은 노멀 없음(gba 0.5)이다.
 * @details 0 으로 폴백하면 화면이 검게 된다. 포워드 머티리얼 · AO 보기처럼 스칼라 가림만 쓰는 쪽은 r 을 읽는다.
 */
static float4 PassTexture::sampleAmbientOcclusionTexel( float2 uv )
{
    if ( g_AmbientOcclusionIndex == kInvalidIndex )
        return float4( 1.0f, 0.5f, 0.5f, 0.5f );
    return Bindless::sampleIndex( SW_ENGINE_ROLE( AmbientOcclusion ), PassTexture::toViewRectUV( uv ) );
}
/**
 * @brief SSAO · GTAO 결과를 가림 · 굽은 가림 · 굽은 노멀로 푼다(디퍼드 조명). 파이프라인에 AO 패스가 없으면 셋 다 가림 없음이다.
 * @details AOColor 의 gba 는 굽은 노멀을 0.5 + 0.5 × n 으로 싣는다. 굽은 노멀을 만들지 않는 쪽(SSAO · 하늘 · 클리어 값)은 0 벡터(gba 0.5)를 적는다.
 *          굽은 노멀이 있으면(GTAO) 가림은 그 원뿔의 가림 @p outBentOcclusion 이고, 없으면(SSAO) 방향 없는 가림 @p outOcclusion 이다. 반사 가림 식이 둘을 다르게 쓴다
 *          (SurfaceBRDF::_occlusion · _bentOcclusion). 굽은 노멀이 없으면 @p outBentNormal 은 @p normal 이다. 길이 0.5 문턱은 8 비트 양자화 · 경계의 쌍선형 섞임에도
 *          0 벡터와 단위 벡터를 가른다.
 */
static void PassTexture::sampleAmbientOcclusion( float2 uv, float3 normal, out float outOcclusion, out float outBentOcclusion, out float3 outBentNormal )
{
    const float4 sampled       = PassTexture::sampleAmbientOcclusionTexel( uv );
    const float3 bent          = sampled.gba * 2.0f - 1.0f;
    const float  lengthSquared = dot( bent, bent );
    const bool   bHasBent      = lengthSquared > 0.25f;
    outOcclusion               = bHasBent ? 1.0f : sampled.r;
    outBentOcclusion           = bHasBent ? sampled.r : 1.0f;
    outBentNormal              = bHasBent ? bent * rsqrt( max( lengthSquared, 1e-8f ) ) : normal;
}
/**
 * @brief 화면 속도(이번 UV - 지난 UV, 역할 Velocity)를 가장 가까운 텍셀로 읽습니다. 속도는 섞으면 가장자리에서 두 물체의 평균이 되어 어느 쪽도 아니다(점 샘플).
 * @details 패스가 속도를 걸지 않았으면(`g_VelocityIndex` 무효) 0 — 부르는 쪽(TAA · 모션 블러)은 속도를 필수 입력으로 선언하므로 로드 검증이 그 경우를 막는다.
 */
static float2 PassTexture::sampleVelocityPoint( float2 uv )
{
    if ( g_VelocityIndex == kInvalidIndex )
        return float2( 0.0f, 0.0f );
    return Bindless::sampleIndexWith( SW_ENGINE_ROLE( Velocity ), SW_SAMPLER_POINT_CLAMP, PassTexture::toViewRectUV( uv ) ).rg;
}
/** @brief 화면 왜곡 오프셋(화면 UV, 역할 Distortion)을 가장 가까운 텍셀로 읽습니다. 걸리지 않았으면 0(왜곡 없음)이다. */
static float2 PassTexture::sampleDistortionPoint( float2 uv )
{
    if ( g_DistortionIndex == kInvalidIndex )
        return float2( 0.0f, 0.0f );
    return Bindless::sampleIndexWith( SW_ENGINE_ROLE( Distortion ), SW_SAMPLER_POINT_CLAMP, PassTexture::toViewRectUV( uv ) ).rg;
}

#endif // SW_ENGINE_BINDING_TEXTURE_HLSLI
