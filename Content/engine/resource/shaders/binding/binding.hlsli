/**
 * binding.hlsli — 셰이더가 엔진 리소스(상수 · 버퍼 · 텍스처 · 샘플러)를 읽는 경로를 한곳에 모은 헤더.
 *
 * 셰이더는 `#include "binding/binding.hlsli"` 하나만 한다. 처음 읽는 사람은 아래 0 절(bindless 입문)만 읽어도 셰이더를 쓸 수 있다.
 * 슬롯 번호(t# · s# · space)의 원본은 binding_slots.hlsli 다 — 이 파일은 그 번호로 리소스를 선언하고 읽는 함수를 준다.
 *
 * ==============================================================================
 * 0) bindless 입문
 * ==============================================================================
 * 정신 모델
 *   옛 방식은 드로우마다 텍스처를 슬롯(t0, t1 …)에 바인딩하고 셰이더가 그 슬롯을 읽는다. 드로우가 바뀌면 바인딩도 바뀐다.
 *   bindless 는 텍스처를 전부 **크기 제한이 없는 배열 하나**에 넣어 두고, 셰이더가 **정수 인덱스**로 배열의 원소를 읽는다.
 *   바인딩은 프레임 내내 그대로이고, "어느 텍스처인가" 는 상수(uint 하나)로 넘어온다. 그래서 드로우 사이에 바인딩을
 *   교체하지 않고, 같은 PSO 의 드로우를 멀티 드로우 하나로 낼 수 있다.
 *   이 엔진의 배열은 SM5.1 의 무제한 배열(`Texture2D g_SwBindlessTex2D[]`)이다 — SM6.6 의 힙 직접 인덱싱(ResourceDescriptorHeap)이 아니다.
 *
 * 이름 규약
 *   PassCB 의 `uint g_<Name>Index` ↔ 엔진 리소스 `"<Name>"` (예: `g_SceneDepthIndex` ↔ "SceneDepth").
 *   엔진(C++ ShaderParameterBinder)이 리플렉션으로 필드 이름을 읽어 그 리소스의 인덱스를 채운다. 리소스가 없으면 `kInvalidIndex`(0xFFFFFFFF)다.
 *   머티리얼 텍스처는 머티리얼 구조체의 `uint …Map` 필드다(9 절). 이 이름들은 C++ 가 읽으므로 바꾸면 C++ 도 함께 바꿔야 한다.
 *
 * 최소 예 — 텍스처 하나 샘플
 *   float4 color  = Bindless::sampleIndex( SW_ENGINE_ROLE( SourceColor ), uv );                     // 엔진 텍스처(패스 입력 — 역할 이름 하나가 인덱스와 칸을 낸다)
 *   float4 albedo = MaterialTexture::sampleIndex( SW_MATERIAL( materialIndex )._albedoMap, uv );  // 머티리얼 텍스처
 *
 * 셰이더 작성자는 이 함수만 쓴다 — 네 백엔드에서 뜻이 같고, 무효 인덱스를 스스로 거른다
 *   엔진 텍스처  Bindless::sampleIndex · sampleIndexWith(샘플러 고르기) · sampleShadowComparison
 *   패스 입력    PassTexture::sampleShadow · sampleAlbedo · sampleNormal · sampleDepth · sampleSource · sampleDepthPoint · sampleSourcePoint ·
 *                sampleDepthCross · gatherDepthRed · sampleAmbientOcclusionTexel · sampleAmbientOcclusion
 *   머티리얼     MaterialTexture::sampleIndex · samplePoint · sampleGrad · computeSize
 *   컴퓨트 RW    Bindless::storeRwTexture2D · loadRwTexture2D
 *   함수는 구조체의 static 멤버로 묶는다 — FXC(DX11)에 네임스페이스가 없어 구조체가 그 자리를 맡는다. 묶음의 선언은 아래 0-1 절이다.
 *   `SW_NATIVE_BINDLESS` · `__spirv__` 분기와 `g_SwBindlessTex2D` · `g_SwEngineTex#` · `g_SwMaterialTex#` 는 **이 파일 안에서만** 쓴다.
 *   셰이더 파일(.hlsl)에 이 분기를 들이지 않는다 — 새 읽기 방식이 필요하면 여기에 진입 함수를 더한다.
 *
 * 백엔드 차이
 *   ┌────────┬──────────────────┬─────────────────────────────────────────┬──────────────────────────────────────────┐
 *   │ 백엔드 │ 방식             │ 텍스처가 있는 곳                        │ 인덱스의 뜻                              │
 *   ├────────┼──────────────────┼─────────────────────────────────────────┼──────────────────────────────────────────┤
 *   │ DX12   │ 네이티브 bindless│ t0 space1 무제한 배열(힙 전체 테이블)   │ 배열 원소 번호                           │
 *   │ Vulkan │ 네이티브 bindless│ set 1 binding 0 무제한 배열             │ 배열 원소 번호                           │
 *   │ DX11   │ 슬롯 에뮬        │ 엔진 t32..t63 · 머티리얼 t16..t31       │ 엔진: PassCB 인덱스와 값 비교로 슬롯 선택│
 *   │ OpenGL │ 슬롯 에뮬        │ 텍스처 유닛 16..49(결합)        │ 머티리얼: 서수 0..15 (DX11 과 같다)      │
 *   └────────┴──────────────────┴─────────────────────────────────────────┴──────────────────────────────────────────┘
 *   네이티브인지는 common.hlsli 의 `SW_NATIVE_BINDLESS` 가 정한다(ShaderCompiler 가 DX12 · Vulkan 에만 SW_BINDLESS=1 을 준다).
 *   에뮬 백엔드는 엔진 텍스처를 역할의 칸(SW_EMU_SLOT_<역할> — C++ 표에서 나온다)으로 읽는다. 칸은 컴파일 때 정해진 값이라 그 칸 하나만 셰이더에 남는다 —
 *   인덱스 값으로 칸을 되짚으면 엔진 칸이 모두 남아 GL 프래그먼트 텍스처 유닛 한도(32)를 머티리얼 16 칸과 함께 넘었다(Mesa 링크 실패). 칸 밖 번호는 자홍(kUnmappedEngineTextureColor)이다.
 *
 * 자주 하는 실수
 *   - 무효 인덱스로 배열을 읽는다. `kInvalidIndex` 로 원소를 읽으면 DX12 는 페이지 폴트(DEVICE_HUNG), Vulkan 은 DEVICE_LOST 다.
 *     진입 함수는 무효 인덱스를 먼저 걸러 정해진 값(색 (0,0,0,1) · 그림자 1 · AO 1 · 머티리얼 흰색)을 돌려준다.
 *   - `if ( index != kInvalidIndex )` 분기만 믿는다. 드라이버 컴파일러는 서술자 읽기를 분기 앞으로 끌어올릴 수 있어(부작용이 없다고 본다)
 *     분기 안의 읽기도 무효 인덱스로 실행될 수 있다. 그래서 첨자를 배열 크기로 **마스크**한다(Bindless::textureSlot, 11 절).
 *     배열을 직접 인덱싱하는 함수를 새로 쓰면 반드시 이 마스크를 거친다.
 *   - 픽셀마다 다를 수 있는 인덱스(머티리얼 텍스처)에 `NonUniformResourceIndex` 를 빼먹는다 — 결과가 정의되지 않는다.
 *   - 엔진 텍스처를 읽으며 인덱스와 칸을 따로 적는다. PassCB 역할은 `SW_ENGINE_ROLE( 역할 )` 하나로 넘긴다 — 둘이 어긋날 수 없다.
 *
 * ==============================================================================
 * 절 목차
 * ==============================================================================
 *    1) FrameCB · ViewCB · PassCB 2) 드로우별 루트 상수     3) GPUScene 인스턴스 버퍼   4) 씬 배치 테이블
 *    5) 모프 정점 풀           6) 정점 애니메이션(VAT)    7) 위치 · 노멀 변환        8) 인스턴스 읽기
 *    9) 머티리얼 데이터       10) 샘플러 세트            11) 텍스처 읽기(11-1 네이티브 bindless · 11-2 슬롯 에뮬 · 11-3 공통 진입 함수)
 *   12) 픽셀 출력
 *
 * 그 밖의 약속
 * - 셰이더는 `g_ViewProj` 등 엔진 상수 버퍼(FrameCB · ViewCB · PassCB) 필드와 진입 함수를 바로 쓴다(접근 함수 인다이렉션 없음).
 * - 엔진(C++ ShaderParameterBinder)이 ShaderReflection 으로 세 버퍼의 멤버 이름을 읽어 값을 채운다.
 *   따라서 이 파일의 필드를 고치면 C++ 는 자동으로 따라온다 (미러 없음). 필드가 어느 버퍼에 드는지만 C++ 표(shaderslot::kEngineConstants)와 맞춘다.
 * - GPUScene(언리얼 방식): 드로우별 데이터는 바인딩이 아니라 버퍼에서 읽는다.
 *     VS: `InstanceData instance = InstanceData::load( instanceSlot )` → instance._world / instance._materialIndex
 *     PS: `SW_MATERIAL( materialIndex )._color`  — VS 가 materialIndex 를 nointerpolation 으로 넘긴다.
 *   머티리얼 구조체는 셰이더가 SW_MATERIAL_BEGIN/END 로 선언하고, 엔진이 그 셰이더 타입의 머티리얼 데이터를
 *   StructuredBuffer(g_SwMaterials, t5)에 원소로 쌓아 인스턴스에 materialIndex 를 매긴다.
 */

#ifndef SW_ENGINE_BINDING_HLSLI
#define SW_ENGINE_BINDING_HLSLI

#include "common/common.hlsli"
#include "common/octahedral.hlsli"
#include "shared/instance/instance_data.hlsli"
#include "shared/lighting/light_grid_common.hlsli"

// 외곽선 깊이 패스는 외곽선 패스의 깊이 판이다 — 머티리얼 셰이더는 SW_PASS_MESH_OUTLINE 하나만 본다.
#if defined( SW_PASS_MESH_OUTLINE_DEPTH ) && !defined( SW_PASS_MESH_OUTLINE )
    #define SW_PASS_MESH_OUTLINE 1
#endif

// ------------------------------------------------------------------------------
// 0-0) InstanceData 의 칸 풀기(선언은 shared/instance/instance_data.hlsli). PackUtil 을 쓰므로 C++ 가 함께 읽는 선언 파일에 두지 않는다.
// ------------------------------------------------------------------------------
/** @brief 받는 쪽 조명 채널입니다(C++ PrimitiveRenderFlags::_lightingChannels, 채널 0 이 비트 0). 카메라가 거르는 렌더 레이어와 다른 비트다. */
uint InstanceData::getLightingChannels()
{
    return ( _instanceFlags >> SW_INSTANCE_CHANNEL_SHIFT ) & SW_LIGHTING_CHANNEL_ALL_MASK;
}

/** @brief 인스턴스 강조의 방식입니다(`SW_HIGHLIGHT_STYLE_*`). */
uint InstanceData::getHighlightStyle()
{
    return ( _highlight >> SW_HIGHLIGHT_STYLE_SHIFT ) & SW_HIGHLIGHT_STYLE_MASK;
}

/** @brief 인스턴스 강조의 색(RGB, 0..1)입니다. */
float3 InstanceData::getHighlightColor()
{
    return PackUtil::unpackUnorm8x4( _highlight ).rgb;
}

/** @brief 인스턴스 강조의 불투명도(0..1)입니다. 5 비트라 `SW_HIGHLIGHT_OPACITY_MAX` 로 나눈다. */
float InstanceData::getHighlightOpacity()
{
    return float( _highlight >> SW_HIGHLIGHT_OPACITY_SHIFT ) / float( SW_HIGHLIGHT_OPACITY_MAX );
}

/**
 * @brief 인스턴스의 UV 사각형 (u, v, 폭, 높이) — 머티리얼 uvRect 와 같은 꼴이다. 기본값(0, 0)–(1, 1)은 (0, 0, 1, 1) 이다.
 * @details 폭 · 높이는 음수일 수 있다(뒤집힌 프레임). 사각형 UV 에 아핀으로 적용하므로 정점에서 해도 픽셀에서 한 것과 같다.
 */
float4 InstanceData::computeUvRect()
{
    const float2 uvStart = PackUtil::unpackUnorm16x2( _sprite._uvStart );
    const float2 uvEnd   = PackUtil::unpackUnorm16x2( _sprite._uvEnd );
    return float4( uvStart, uvEnd - uvStart );
}

/** @brief 인스턴스 색 (r, g, b, a) — RGBA8 을 [0, 1] 로 푼다. 기본값은 흰색 불투명이다. */
float4 InstanceData::computeTint()
{
    return PackUtil::unpackUnorm8x4( _sprite._tint );
}

/** @brief 픽셀 스냅: 인스턴스 원점의 X · Y 를 자산 픽셀 격자(1 / PPU)에 붙이는 월드 오프셋입니다. 정점마다가 아니라 원점을 붙여 사각형이 찌그러지지 않는다. 스냅이 꺼졌으면 0 입니다. */
float3 InstanceData::computePixelSnapOffset()
{
    float3 offset = float3( 0.0f, 0.0f, 0.0f );
    if ( _sprite._pixelSnap > 0.0f )
    {
        const float2 origin  = mul( float4( 0.0f, 0.0f, 0.0f, 1.0f ), _world ).xy;
        const float2 snapped = floor( origin / _sprite._pixelSnap + 0.5f ) * _sprite._pixelSnap;
        offset.xy            = snapped - origin;
    }
    return offset;
}

/** @brief 인스턴스 사용자 값 @p index (0 또는 1)입니다. 정점 단계에서 읽어 보간 칸으로 넘긴다. */
float4 InstanceData::getCustomData( uint index )
{
    return index == 0u ? _customData0 : _customData1;
}

// ------------------------------------------------------------------------------
// 0-1) 이 헤더가 내놓는 함수의 묶음 — 선언만 둔다. 정의는 각 절에 있다(리소스 선언과 백엔드 분기 사이에 두어야 해서 밖에 정의한다).
//      정의도 `static` 을 붙인다(FXC 가 선언과 정의의 static 이 다르면 거절한다). 인스턴스 · 배치 원소의 함수는 그 구조체(instance_data · batch_data)에 선언이 있다.
// ------------------------------------------------------------------------------
/** @brief 정점 위치 · 노멀을 공간 사이로 옮긴다(7 절). 깊이에서 월드 위치를 되짚는 식은 lighting.hlsli 다. */
struct Transform
{
    static float4 computeWorldPosition( float3 localPosition, float4x4 world );
    static float4 computeClipPosition( float4 worldPosition, float4x4 viewProj );
    static float3 computeWorldNormal( float3 localNormal, float4x4 world );
    static float3 computeWorldPositionFromDepth( float2 uv, float deviceDepth );
    static float  computeViewDepthFromDepth( float2 uv, float deviceDepth );                             // 장면 깊이에서 뷰 깊이(m)
    static float  computeViewDepthFromColumn( float2 uv, float deviceDepth, float4 invViewProjColumnW ); // 역뷰-투영의 w 열만 받는 판(PassCB 가 없는 컴퓨트)
    static float2 computeCameraPreviousUv( float2 uv, float deviceDepth, out float outPreviousClipW );   // 카메라 움직임만의 지난 화면 자리
};

/** @brief 지금 뷰(ViewCB)에서 구하는 값. */
struct View
{
    static float4x4 getViewProjection();                            // 그림자 패스(SW_PASS_SHADOW)는 빛의 뷰-투영
    static float4x4 getInstanceViewProjection( uint instanceSlot ); // 이 인스턴스를 그리는 뷰-투영. 타일을 묶어 그리는 그림자 패스는 인스턴스의 컬링 슬롯이 고른 타일의 것
    static float3   computeToView( float3 worldPosition );
    static float    computeViewDepth( float3 worldPosition ); // 카메라 앞축 거리(m). 원근은 클립 w, 직교는 1
};

/** @brief 모프 · 스킨 정점 풀(5 절). */
struct MorphPool
{
    static uint2  loadSkinResultOffset( uint skinSlot );
    static float3 loadPreviousPosition( uint batchIndex, uint skinSlot, uint vertexID, float3 currentPosition ); // 화면 속도의 지난 로컬 위치(스킨 결과의 지난 벌)
    static uint   computeElement( uint batchIndex, uint skinSlot, uint vertexID );
    static void   loadVertex( uint batchIndex, uint skinSlot, uint vertexID, float3 restPosition, float3 restNormal, out float3 outPosition, out float3 outNormal );
    static float4 loadTangent( uint batchIndex, uint skinSlot, uint vertexID, float4 restTangent );
};

/** @brief 정점 애니메이션(VAT) 표(6 절). 인스턴스마다의 원소 번호(표 안 단어 번호)는 InstanceData::computeVertexAnimationElements 다. */
struct VertexAnimation
{
    static float3 loadNormal( uint element );
    static float3 computePosition( uint headerBase, uint firstElement, uint secondElement, float alpha );
};

/** @brief 등장 디더(8-1 절). */
struct Appearance
{
    static float  computeDitherThreshold( float2 pixelPosition );
    static float2 makeVarying( float appearance, uint cameraFade ); // (등장 비율, 카메라 가림 — 버리는 비율, 구멍이면 음수)
    static float  computeHoleMask( float2 pixelPosition );          // 뷰의 구멍 원 안이면 1, 밖이면 0(가장자리는 부드럽게)
    static void   clipDither( float2 fade, float2 pixelPosition );
    static float  computeLODFadeAppearance( float instanceAppearance, uint fadeCode );
};

/** @brief 머티리얼 데이터 버퍼(9 절). */
struct MaterialBuffer
{
    static uint getDrawCount(); // 이 드로우 그룹의 원소 수(루트 상수). 루트 상수 블록이 없는 셰이더는 0
    static uint clampIndex( uint index );
};

/**
 * @brief PassCB 역할 하나의 (인덱스, 칸) 인자 쌍입니다 — `Bindless::sampleIndex( SW_ENGINE_ROLE( SceneDepth ), uv )`. 두 값이 같은 이름에서 나와 어긋날 수 없다.
 * @details 에뮬 백엔드(DX11 · GL)는 칸이 컴파일 때 정해진 리터럴이라 그 칸의 텍스처 하나만 셰이더에 남는다. 언리얼이 셰이더 매개변수마다 텍스처 · 샘플러 자리를
 *          정적으로 두는 것과 같다 — 인덱스 값으로 칸을 되짚는 동적 분기는 모든 칸을 남겨 GL 텍스처 유닛 한도를 넘었다.
 */
#define SW_ENGINE_ROLE( role ) SW_CAT( SW_CAT( g_, role ), Index ), SW_CAT( SW_EMU_SLOT_, role )

/**
 * @brief bindless 배열과 에뮬 슬롯을 번호로 읽고 쓴다(11-1 · 11-2 절). 슬롯 함수는 DX11 · GL 에만 정의가 있다.
 * @details 엔진 텍스처 읽기는 모두 (index, emulatedSlot) 를 받는다 — 네이티브는 index 로, 에뮬은 패스가 거는 역할의 칸(SW_EMU_SLOT_<역할>)으로 읽는다.
 *          PassCB 역할이면 `SW_ENGINE_ROLE( 역할 )` 로 넘기고, 루트 상수로 받은 인덱스면 패스가 그 텍스처를 건 칸을 적는다. 분기는 11 절 안에서 끝난다.
 */
struct Bindless
{
    static uint   textureSlot( uint index );
    static uint   rwTextureSlot( uint index );
    static float4 sampleIndex( uint index, uint emulatedSlot, float2 uv );
    static float4 sampleIndexLevelZero( uint index, uint emulatedSlot, float2 uv ); // 밉 0 — 루프 · 정점 단계에서 읽는다(미분 없음)
    static float4 sampleIndexWith( uint index, uint emulatedSlot, uint samplerID, float2 uv );
    static float4 sampleArrayWith( uint index, uint samplerID, float2 uv ); // 네이티브 bindless(DX12 · Vulkan)만 정의가 있다 — 배열 원소 하나(머티리얼 텍스처도 쓴다)
    static float  sampleShadowComparison( uint index, uint emulatedSlot, float2 uv, float depth );
    static void   storeRwTexture2D( uint index, uint2 texelPosition, float4 value );
    static float4 loadRwTexture2D( uint index, uint2 texelPosition );
    static float4 loadEngineTexel( uint index, uint emulatedSlot, int2 texel );                  // 밉 0 의 텍셀 하나
    static uint2  getEngineTextureSize( uint index, uint emulatedSlot );                         // 밉 0 의 크기
    static float4 gatherEngineChannel( uint index, uint emulatedSlot, uint channel, float2 uv ); // 점 · 클램프 샘플러로 2x2 게더(channel 0 R · 1 G · 2 B)
    static float4 sampleSlotWith( Texture2D slotTexture, uint samplerID, float2 uv );
    static float4 sampleSlotPoint( Texture2D slotTexture, float2 uv );
};

/** @brief 패스가 이름으로 건 엔진 텍스처(PassCB 의 g_*Index)를 읽는다(11-3 절). */
struct PassTexture
{
    static float4 sampleShadow( float2 uv );
    static float4 sampleAlbedo( float2 uv );
    static float3 sampleNormal( float2 uv ); // G버퍼 노멀 칸(옥타헤드럴 좌표)을 푼 단위 노멀
    static float4 sampleGbufferMaterial( float2 uv );
    static void   loadGbufferMaterial( float2 uv, out float outRoughness, out float outMetallic, out float outSpecular, out float outOcclusion );
    static float4 sampleGbufferCustomData( float2 uv ); // 셰이딩 모델 번호마다의 사용자 칸(shading_model_ids.hlsli 표)
    static float4 sampleDepth( float2 uv );
    static float4 sampleSource( float2 uv );
    static float4 sampleDepthPoint( float2 uv );
    static float4 sampleSourcePoint( float2 uv );
    static float4 sampleSourceLevelZero( float2 uv ); // 선형 · 밉 0 — 반복 수가 픽셀마다 다른 루프(FXAA 가장자리 탐색)에서도 읽힌다
    static void   sampleDepthCross( float2 uv, float2 texel, out float outCenterDepth, out float4 outNeighborDepth );
    static float4 gatherDepthRed( float2 uv );
    static float4 sampleAmbientOcclusionTexel( float2 uv );                                                                                         // r = 가림, gba = 굽은 노멀 0.5 + 0.5 × n. 없으면 (1, 0.5, 0.5, 0.5)
    static void   sampleAmbientOcclusion( float2 uv, float3 normal, out float outOcclusion, out float outBentOcclusion, out float3 outBentNormal ); // 텍셀을 가림 · 굽은 노멀로 푼다(GTAO)
    static float2 sampleVelocityPoint( float2 uv );                                                                                                 // 화면 속도(이번 UV - 지난 UV) — 불투명 지오메트리 패스의 출력(SceneVelocity)
    static float2 sampleDistortionPoint( float2 uv );                                                                                               // 화면 왜곡 오프셋(화면 UV) — 왜곡 누적 패스의 출력(SceneDistortion)
    static float4 sampleLightCookieAtlas( float2 uv );
    static float4 sampleSkyClouds( float2 uv );                              // 볼륨 구름(산란 rgb — 불투명도 곱함, 불투명도 a). 패스가 걸지 않았으면 0(구름 없음)
    static float4 sampleContactShadow( float2 uv );                          // 접촉 그림자 마스크(채널 = 빛). 패스가 걸지 않았으면 1
    static float4 sampleSkyAerialPerspective( float2 uv, float distanceKm ); // 공중 원근(산란 rgb — 해 복사휘도 1 당, 평균 전달률 a). 뷰포트 UV · 시선 거리(km). 걸지 않았으면 (0, 0, 0, 1)
    static float  sampleCloudShadow( float3 worldPosition, float3 toSun );   // 구름 그림자(해 쪽 전달률). 맵 밖 · 해가 낮음 · 걸지 않음 · 웹이면 1
    static float4 loadDBufferA( float2 pixelPosition );                      // DBuffer 데칼 색(rgb 덮인 색, a 남은 비율) — SV_POSITION.xy 의 텍셀. 걸지 않았으면 (0, 0, 0, 1) = 덮지 않음
    static float4 loadDBufferB( float2 pixelPosition );                      // DBuffer 데칼 노멀(rgb 덮인 노멀 × 0.5 + 0.5, a 남은 비율)
    static float4 loadDBufferC( float2 pixelPosition );                      // DBuffer 데칼 거칠기 · 금속도(r · g, a 남은 비율)
    static float4 sampleAlbedoPrevious( float2 uv );                         // 지난 프레임 첨부를 알베도 역할로 건 패스(TAA 히스토리) — 지난 프레임의 사각형 배율로 읽는다
    static float4 sampleNamed( uint index, float2 uv );                      // 풀스크린 패스(`_type="Fullscreen"`)가 이름으로 건 입력 — 셰이더가 PassCB 끝에 적은 g_<입력>Index 를 넘긴다
    static float4 sampleNamedPrevious( uint index, float2 uv );              // 그 패스 출력의 지난 프레임(g_<출력>HistoryIndex) — 지난 프레임의 사각형 배율로 읽는다. 버린 프레임은 kInvalidIndex 라 (0, 0, 0, 1)
    static float4 sampleNamedAt( uint index, float2 fullUV );                // 위 둘의 몸통 — 풀 UV(사각형 변환을 마친 값)로 읽는다
    static uint2  getNamedSize( uint index );                                // 이름으로 건 텍스처의 크기(텍셀). 이름 바인딩 컴퓨트가 루트 상수의 번호로 부른다
    static float4 loadNamed( uint index, int2 texel );                       // 이름으로 건 텍스처의 텍셀 하나(가장자리 클램프) — 컴퓨트에는 PassCB 뷰 사각형이 없어 텍셀로 읽는다
    static float2 toViewRectUV( float2 uv );                                 // 화면 UV(0..1) → 풀 UV(사각형 안, 가장자리는 반 텍셀 안쪽). 그림자 · 쿠키 아틀라스처럼 뷰 크기가 아닌 텍스처에는 쓰지 않는다
    static float2 toPreviousViewRectUV( float2 uv );                         // 같은 변환을 지난 프레임 사각형으로
    static uint2  getViewRectSize();                                         // 텍셀 번호로 읽는 쪽의 크기 — 풀(텍스처)이 아니라 사각형
    static float4 getPassRectSize();                                         // 이 패스가 그리는 해상도 공간의 (사각형 픽셀 xy, 1 / 풀 픽셀 zw) — 픽셀 거리는 이 값으로 잰다
    static float2 toSourceViewRectUV( float2 uv );                           // 원본 역할(반해상도일 수 있다)의 변환 — 반 텍셀을 원본의 실제 텍셀로 잰다
    static float2 scaleToViewRect( float2 uv, float2 scale, float2 texel );
};

/** @brief 머티리얼이 준 텍스처 번호를 읽는다(11-3 절). 에뮬 백엔드의 번호는 머티리얼 슬롯 서수다. */
struct MaterialTexture
{
    static float4 sampleIndex( uint index, float2 uv );
    static float4 sampleIndexTexture( uint index, float2 uv ); // 텍스처를 읽는다(보기 모드 Mipmaps 가 아닐 때의 sampleIndex). 표시 신호 표지는 풀지 않는다(ImGui 는 제 판정으로 읽는다)
    static float4 samplePoint( uint index, float2 uv );
    static float4 sampleLevel( uint index, float2 uv, float level );                      // 준 밉 단계로 — 정점 · 도메인 셰이더
    static float4 sampleLevelTexture( uint index, float2 uv, float level );               // 표지를 풀기 전의 sampleLevel
    static float4 sampleGrad( uint index, float2 uv, float2 gradX, float2 gradY );        // 준 미분으로 — 아틀라스 타일을 frac 로 되풀이할 때
    static float4 sampleGradTexture( uint index, float2 uv, float2 gradX, float2 gradY ); // 표지를 풀기 전의 sampleGrad
    static float2 computeSize( uint index );
    static float4 sampleMipColor( uint index, float2 uv );
    static float4 sampleMipColorGrad( uint index, float2 gradX, float2 gradY ); // 준 미분의 밉 색 — 반복문 안(시차 단계)에서는 암묵 미분이 정해지지 않는다
    static uint   toTextureIndex( uint index );                                 // 표시 신호 표지(SW_MATERIAL_TEXTURE_DISPLAY_SIGNAL_BIT)를 뗀 번호. kInvalidIndex 는 그대로
    static float4 decodeDisplaySignal( uint index, float4 texel );              // 표지가 켜졌으면 rgb 의 sRGB 를 푼다(알파는 선형이라 그대로)
};

/** @brief 보기 모드가 바꾸는 색(12 절 앞). */
struct ViewMode
{
    static float4 computeMipColor( float lod );
#if defined( SW_NO_TEXTURE_LOD_QUERY ) && defined( SW_VIEWMODE_MIPMAPS )
    static float computeTextureLod( Texture2D textureObject, float2 uv ); // WGSL 에 LOD 조회가 없다 — 크기와 미분으로(binding_texture.hlsli)
#endif
    static float3 computeLightComplexityColor( uint visitCount );
    static float3 computeLODLevelColor( uint entry );
    static float3 computeLODFadeColor( uint entry );
    static float3 computeShadingPathColor();                                                                                                                   // 보기 모드 ShadingPath — 이 변형이 그리는 셰이딩 경로의 색
    static float4 computeColor( float4 shadedColor, float4 albedo, float3 worldNormal, float3 worldPosition, float roughness, float metallic, uint lodEntry ); // lodEntry 는 LODLevel · LODFade 만 읽는다
    static float3 overrideLightingAlbedo( float3 albedo );                                                                                                     // LightingOnly 만 표면 색을 회색으로 바꾼다
    static void   applyToSurface( inout float4 inoutLitColor, inout float4 inoutAlbedo, float3 worldNormal, float3 worldPosition, float roughness, float metallic, uint lodEntry );
    static float3 computeShadowCascadeColor( float3 worldPosition, float3 albedo ); // 보기 모드 ShadowCascades
};

/** @brief 방향광 캐스케이드 고르기(PassCB 의 g_ShadowCascade*, 12 절). 그림자 읽기(lighting.hlsli Shadow)와 보기 모드 ShadowCascades 가 같은 규칙을 쓴다. */
struct ShadowCascade
{
    static uint   count();
    static float4 load( uint cascadeIndex );
    static uint   select( float viewDepth ); // 뷰 깊이가 든 첫 캐스케이드, 모두 지났으면 count()
};

// ------------------------------------------------------------------------------
// 1) 엔진 상수 버퍼 — 갱신 빈도로 셋이다(binding_slots.hlsli 1 절). 셰이더가 실제 쓰는 필드만 두고, 엔진이 리플렉션 이름으로 채운다.
//    필드를 더할 때는 C++ 가 그 값을 쓰는 때(프레임 시드 · 뷰 시드 · 패스)에 맞는 버퍼에 두고 C++ 표 shaderslot::kEngineConstants 의 그 줄에 같은 버퍼를 적는다(굽기 검사가 대조한다).
//    패스가 덮어쓰는 값(플래그 · 원본 텍셀 · 기록 표본 · 패스 전용 매개변수)은 뷰 · 프레임 버퍼에 두지 않는다. 그 버퍼는 뷰 · 프레임마다 한 번만 올라간다.
// ------------------------------------------------------------------------------
// 1-1) FrameCB — b4. 프레임 시드(C++ FrameRenderer::updateEngineConstants)가 프레임마다 한 번 채운다. 모든 뷰 · 패스가 같은 버퍼를 읽는다(유니티 UnityPerFrame 자리).
SW_DECLARE_CBUFFER( FrameCB, SW_SLOT_FRAME_CB )
{
    float4 g_KeyLightDirIntensity;
    float4 g_KeyLightColor;
    // 하늘 그러데이션(스카이 패스 sky.hlsl, C++ SkyGradient) — 천정(rgb, w 지평선 지수) · 지평선(rgb) · 땅(rgb, w 세기). 씬에 하늘이 없으면 스카이 패스가 돌지 않는다
    float4 g_SkyZenith;
    float4 g_SkyHorizon;
    float4 g_SkyGround;
    // 대기 산란 하늘(스카이 패스 sky.hlsl, C++ SkyAtmosphere) — (레일리 산란 계수 rgb 1/km, 대기 모드 1 · 그러데이션 0) · (미 산란 계수 1/km, 미 규모 높이 km, 미 이방성, 해 복사휘도 배율) ·
    // (행성 반지름 km, 대기 두께 km, 눈 고도 km, 해 원반 각 반지름 rad). 해 방향 · 색은 키 라이트 상수(g_KeyLightDirIntensity · g_KeyLightColor)에서 읽는다.
    float4 g_SkyAtmosphereRayleigh;
    float4 g_SkyAtmosphereMie;
    float4 g_SkyAtmosphereGeometry;
    // 구름 층(sky.hlsl, C++ SkyClouds) — (덮는 비율, 층 고도 km, 노이즈 배율 1/km, 최대 불투명도) · (바람 방향 xz 단위 벡터, 바람 속도 km/s, 경계 부드러움) · (구름 색 rgb, 종류 — 0 없음 · 1 평면 · 2 볼륨).
    float4 g_SkyCloudShape;
    float4 g_SkyCloudWind;
    float4 g_SkyCloudColor;
    float4 g_SkyCloudSun;
    float4 g_SkyCloudAmbient;
    float4 g_SkyCloudGround;
    // 스카이 라이트(lighting.hlsli SkyLight, C++ SkyLightData) — 하늘을 거칠기 단계마다 거른 환경광이 g_SwLightProbes(t13)에서 차지한 자리:
    // (옥타헤드럴 한 변 텍셀 수, 거칠기 단계 수, 첫 원소 번호, 0). 씬에 하늘이 없으면 모두 0 이고 환경광은 앰비언트 색이다. 배치는 binding_slots.hlsli 8 절.
    // g_SkyLightAmbient0..6 은 확산 SH9 원소 일곱(C++ SH9Color::makeGPUElement) — 씬에 하나라 픽셀마다 버퍼를 읽지 않는다(언리얼 SkyIrradianceEnvironmentMap · 유니티 unity_SHAr).
    float4 g_SkyLight;
    float4 g_SkyLightAmbient0;
    float4 g_SkyLightAmbient1;
    float4 g_SkyLightAmbient2;
    float4 g_SkyLightAmbient3;
    float4 g_SkyLightAmbient4;
    float4 g_SkyLightAmbient5;
    float4 g_SkyLightAmbient6;
    // 높이 · 거리 지수 안개(안개 패스 fog.hlsl, C++ FogSettings) — (안개 색 rgb, 밀도) · (높이 감쇠, 기준 높이, 시작 거리, 최대 불투명도) · (방향광 산란 색 × 세기 rgb, 지수).
    // 씬에 안개가 없으면 안개 패스가 돌지 않는다. 넷째 줄(볼륨 안개)은 패스가 고쳐 쓰므로 PassCB 의 g_FogVolumeParams 다.
    float4 g_FogColorDensity;
    float4 g_FogHeightParams;
    float4 g_FogInscatter;
    // 표면 변형 층의 창(C++ SurfaceDeformBinding::_params) — (창 최소 x, 창 최소 z, 1 / 창 너비, 깊이 범위). z 가 0 이면 층이 없다. 텍스처는 엔진 칸 SurfaceDeform(g_SurfaceDeformIndex)
    float4 g_SurfaceDeformParams;
    // 물 잔물결 층(C++ WaterRippleRenderer, water/water_ripple.hlsli) — (창 최소 x, 창 최소 z, 1 / 창 너비, 켬 1) · (상태 텍스처의 bindless 번호를 실수로, 텍셀 크기 m, 0, 0).
    // w 가 0 이면 층이 없다. 네이티브 bindless 백엔드는 이 번호로 텍스처를 읽고, 에뮬 백엔드는 번호 대신 상태 버퍼 g_SwWaterRipple 을 읽는다.
    float4 g_WaterRippleParams;
    float4 g_WaterRippleControl;
    // 전역 머티리얼 값(C++ MaterialGlobals) — 머티리얼마다 같은 값을 원소에 들지 않고 여기서 읽는다. 값이 바뀌어도 머티리얼을 다시 패킹하지 않는다.
    float4 g_MaterialGlobalWeather;     // x 젖음(0..1), y 웅덩이(0..1), z 눈(0..1), w 설선 높이(m) — 파라미터 묶음 engine/materials/nature/weather.matparams.xml 의 Weather
    float4 g_MaterialGlobalRain;        // x 비 세기(0..1 — 웅덩이 빗방울 링), yzw 0(예비) — 같은 묶음의 Rain
    float4 g_MaterialGlobalEnvironment; // xyz 환경의 기준 시점(게임 카메라 위치 — 식생 거리 페이드), w 환경 시간(초 — 바람, 결정적 사진은 멈춘다)
    float4 g_MaterialGlobalWind;        // xy 바람 방향(xz), z 풍속(m/s), w 흔들림 세기(m) — 씬의 WindComponent. 없으면 0(C++ MaterialGlobals::_wind)
    // 시점에 가까운 식생을 눕히는 구 넷(xyz 중심, w 반지름 — 0 이면 빈 칸, C++ MaterialGlobals::_arrFoliageInfluencer). 모든 식생이 같은 넷을 읽는다(foliage.hlsl computeBend)
    float4 g_MaterialGlobalFoliageInfluencer0;
    float4 g_MaterialGlobalFoliageInfluencer1;
    float4 g_MaterialGlobalFoliageInfluencer2;
    float4 g_MaterialGlobalFoliageInfluencer3;
    // 비 가림 맵(C++ FrameRainOcclusion) — 위에서 내려다본 정사영 뷰-투영과 (깊이 바이어스 NDC, 노멀 오프셋 m, 1 / 한 변, 켬 1). 맵이 없는 프레임은 w 가 0 이다. 텍스처는 엔진 칸 RainOcclusion
    float4x4 g_RainOcclusionViewProj;
    float4   g_RainOcclusionParams;
    // 지난번 그린 프레임의 환경 시간(초, g_MaterialGlobalEnvironment.w 의 지난 값 — C++ MaterialGlobals::selectPreviousEnvironmentTime). 화면 속도가 위치 오프셋 훅을
    // 이 시간으로 한 번 더 푼다(VertexContext::computePreviousWorldPosition).
    float g_PrevEnvironmentTime;
};

// 1-2) ViewCB — b3. 뷰 시드(C++ FrameRecorder::applyViewProjection · applyViewEngineConstants · applyViewShadowConstants)가 뷰마다 한 번 채운다.
//      CCTV 같은 추가 뷰는 제 ViewCB 를 받는다(언리얼 View 유니폼 버퍼 · 유니티 UnityPerCamera 자리).
SW_DECLARE_CBUFFER( ViewCB, SW_SLOT_VIEW_CB )
{
    float4x4 g_ViewProj;
    // 뷰-투영의 역행렬 — 디퍼드 조명이 **깊이에서 월드 위치를 복원**하는 데 쓴다(G버퍼에 위치를
    // 따로 저장하지 않는다: 첨부 하나를 통째로 아끼고, 언리얼도 깊이에서 복원한다). 점광은 위치가
    // 있어야 거리 감쇠를 계산할 수 있으므로 이게 없으면 디퍼드에 점광을 넣을 수 없다.
    float4x4 g_InvViewProj;
    // 지난번 이 뷰를 그린 뷰-투영 — 모션 블러가 깊이로 복원한 월드 위치를 다시 투영해 화면 속도를 구한다(motion_blur.hlsl). 처음 · 컷 프레임은 g_ViewProj 와 같다.
    float4x4 g_PrevViewProj;
    // 지난번 이 뷰를 그린 눈의 월드 위치(xyz, w 0). 처음 · 컷 프레임은 이번 눈이다 — 볼륨 안개가 지난 froxel 의 거리 조각을 찾는다(volumetric_fog.hlsl).
    float4 g_PrevViewPosition;
    // 이번에 이 뷰를 그리는 눈의 월드 위치(xyz, w 0). 머티리얼 그래프의 CameraPosition 노드가 읽는다. 시선 방향은 직교 카메라 때문에 View::computeToView 로 구한다.
    float4 g_ViewPosition;
    // 이번 프레임의 TAA 투영 지터 — xy 는 NDC 오프셋(g_ViewProj · g_InvViewProj 에만 들었다, g_PrevViewProj 에는 없다), z 는 디더 문턱 오프셋(0 ~ 1, Appearance::clipDither), w 는 0.
    // TAA 가 돌지 않는 뷰는 모두 0 이다(C++ TemporalJitterSequence).
    float4 g_TemporalJitter;
    // 머티리얼 텍스처의 밉 바이어스 — x = log2(렌더 높이 / 출력 높이)(배율 1 이면 0, 업스케일하면 음수). 픽셀 단계 머티리얼 샘플만 더한다(binding_texture.hlsli MaterialTexture::sampleIndexTexture)
    float4 g_TextureMipBias;
    float4 g_ShadowParams;
    // 방향광 캐스케이드 — x 수, y 칸 배율(1 = 아틀라스 전체, 0.5 = 사분면), z 경계 섞기 폭(캐스케이드 깊이 구간의 비율), w 그림자 거리 끝에서 옅어지기 시작하는 뷰 깊이(m, 1e30 이면 옅어지지 않음). 칸 c 의 원점은 사분면 c 다(lighting.hlsli).
    float4 g_ShadowCascadeLayout;
    // 캐스케이드마다 (배율, 이동 x, 이동 y, 깊이 끝) — 기준 NDC(g_LightViewProj) xy 를 그 캐스케이드 NDC 로 옮긴다. 배열이 아닌 까닭은 C++ 가 이름으로 채우기 때문이다(GL 리플렉션은 배열 이름에 [0] 을 붙인다).
    float4 g_ShadowCascade0;
    float4 g_ShadowCascade1;
    float4 g_ShadowCascade2;
    float4 g_ShadowCascade3;
    // 그림자 필터(C++ ShadowFilter::makeShaderParams) — x 품질(SW_SHADOW_FILTER_*). PCF · PCSS: y 방향광 반그림자 배율(기준 볼륨 텍셀 / NDC 깊이 1), z · w 커널 반지름 상한 · 하한(텍셀).
    // 지수: y 깊이 구간(m), z 지수(1/m). 분산: y 깊이 구간(m), z 분산 하한(m²), w 빛 번짐 줄이기(0 ~ 1)
    float4 g_ShadowFilter;
    // 접촉 그림자 채널 넷의 빛 원소 번호(C++ FrameShadowData::_contactShadowLights, -1 = 빈 채널) — 접촉 그림자 패스(contact_shadow.hlsl)만 읽는다
    float4 g_ContactShadowLights;
    // 블룸(post_bloom.hlsli, C++ PostProcessSettings) — x 문턱, y 세기, z 무릎, w 피라미드 업 단계의 산란
    float4 g_BloomParams;
    float4 g_CameraGrade; // 카메라별 색 보정 — x 노출 배율(2^EV), y 채도, z 대비, w 비네트 세기(PostProcessSettings, post_grade.hlsli)
    float4 g_CameraFrame; // 카메라별 화면 틀 — x 레터박스로 남길 가로/세로 비율(0 = 없음), y 지금 뷰의 가로/세로 비율, z 색각 보정 방식(color_vision.hlsli, 렌더 텍스처 뷰는 0)
    // 화면 출력(display_encode.hlsli, C++ FrameDisplayEncode) — x 톤 곡선 어깨(SDR 1, HDR 출력에 그리는 뷰는 최대 휘도 / 종이 흰색), y 톤 곡선 번호(C++ ToneCurve), z 렌더 텍스처 뷰면 1(선형으로 쓴다), w 보기 모드가 고른 화면 버퍼(C++ RenderViewScreenBuffer, post_grade.hlsli kScreenBuffer*). 톤맵 · Present 패스만 읽는다
    float4 g_DisplayOutput;
    // 컬러 그레이딩(post_grade.hlsli, C++ PostGradeConstants) — 화이트 밸런스 3x3 행(xyz), 범위(그림자 · 중간 · 밝은 부분)마다 채도 · 대비 · 감마 · 게인 · 오프셋 rgb(전역을 미리 합쳤다),
    // (그림자 끝 휘도, 밝은 부분 시작 휘도, 켬 1 · 끔 0, 0), (LUT 한 변 N — 0 이면 없음, LUT 세기, 0, 0). 톤맵하는 패스만 읽는다
    float4 g_GradeWhiteBalance0;
    float4 g_GradeWhiteBalance1;
    float4 g_GradeWhiteBalance2;
    float4 g_GradeShadowsSaturation;
    float4 g_GradeShadowsContrast;
    float4 g_GradeShadowsGamma;
    float4 g_GradeShadowsGain;
    float4 g_GradeShadowsOffset;
    float4 g_GradeMidtonesSaturation;
    float4 g_GradeMidtonesContrast;
    float4 g_GradeMidtonesGamma;
    float4 g_GradeMidtonesGain;
    float4 g_GradeMidtonesOffset;
    float4 g_GradeHighlightsSaturation;
    float4 g_GradeHighlightsContrast;
    float4 g_GradeHighlightsGamma;
    float4 g_GradeHighlightsGain;
    float4 g_GradeHighlightsOffset;
    float4 g_GradeParams;
    float4 g_GradeLUT;
    // 렌즈 · 필름(post_grade.hlsli, C++ PostProcessSettings) — (색수차 세기, 색수차 시작 반경, 렌즈 왜곡, 선명화) · (필름 그레인 세기, 그레인 크기 px, 0, 0). 톤맵하는 패스만 읽는다
    float4 g_LensParams;
    float4 g_GrainParams;
    // 블룸 렌즈(post_bloom.hlsli, C++ PostProcessSettings) — (먼지 마스크 세기 — 마스크가 없으면 0, 플레어 세기, 고스트 간격, 헤일로 반지름) · (플레어 색 rgb, 플레어 문턱). 블룸을 더하는 패스만 읽는다
    float4 g_BloomLens;
    float4 g_FlareTint;
    // 화면 공간 반사(screen_space_reflection.hlsl, C++ PostProcessSettings) — (세기, 최대 거리 m, 두께 m, 최대 거칠기). ScreenSpaceReflection 패스만 읽는다
    float4 g_SSRParams;
    float4 g_CameraLens; // 카메라별 피사계 심도 — x 초점 거리(m), y 착란원 반지름 배율(px, 반지름 = y · |1 - x / 깊이|), z 반지름 상한(px), w 켬 1 · 끔 0(depth_of_field.hlsl)
    // 카메라 가림 구멍(C++ CameraComponent::setOcclusionHole) — xy 원 중심(뷰 사각형 UV), z 반지름 · w 가장자리 폭(화면 높이 비율). 반지름 0 이면 구멍이 없다(binding.hlsli 8-1 절)
    float4 g_CameraOcclusionHole;
    float4 g_OutlineParams;
    // 뷰 사각형(C++ FrameRendererUtil::makeViewRectConstants) — 첨부 풀 안에서 이 뷰가 그리는 구간(원점 0,0). 자동 렌더 배율은 풀을 다시 만들지 않고 이 구간만 줄인다(언리얼 ViewRect).
    // g_ViewRectScale: xy 이번 사각형 / 풀 배율, zw 지난 프레임의 그 배율(TAA 히스토리). g_ViewRectSize: xy 사각형 픽셀, zw 1 / 풀 픽셀. UV 변환은 PassTexture 한 곳이다(11-3 절).
    float4 g_ViewRectScale;
    float4 g_ViewRectSize;
    // 출력 해상도 공간(시간 업스케일 뒤 — C++ TransientAttachmentPool::getOutputWidth)의 사각형: xy 사각형 픽셀, zw 1 / 출력 풀 픽셀. 사각형 배율은 렌더 공간과 같다(g_ViewRectScale).
    // 업스케일하지 않으면 g_ViewRectSize 와 같다. TAA 기록(출력 공간)을 읽는 자리 · 출력 픽셀 단위를 쓰는 자리가 읽는다.
    float4 g_OutputRectSize;
    // 시간 업스케일(TAAU — taa.hlsl): x 업스케일하면 1 · 아니면 0, y 렌더 / 출력 배율(가로), zw 0. 0 이면 TAA 가 업스케일 없는 경로와 같은 값을 낸다.
    float4 g_TemporalUpscale;
};

// 1-3) PassCB — b0. 패스마다 올라가는 값이다(언리얼 패스 유니폼 버퍼 자리). 드로우마다 바뀌는 값은 여기 두지 않는다(2 절 루트 상수 · 3 절 인스턴스 버퍼).
SW_DECLARE_CBUFFER( PassCB, SW_SLOT_PASS_CB )
{
    float4x4 g_LightViewProj;
    float4   g_SSRHZBParams; // 화면 공간 반사의 HZB(hzb.hlsli) — xy 지은 깊이 사각형 px, z 밉 수, w 0. ScreenSpaceReflection 패스만 읽는다(C++ FrameRecorder::executeScreenSpaceReflectionPass)
    float4   g_OutlineColor;
    float4   g_SourceTexel; // xy = 1 / 원본(SourceColor 역할 입력) 크기, zw = 그 크기. 원본이 없는 패스는 프레임 크기 — 반해상도 첨부를 읽는 패스가 비켜 읽는 거리
    // 볼륨 구름(volumetric_clouds.hlsl, C++ SkyClouds) — (층 두께 km, 소멸 계수 1/km, 기록 비율 — 기록이 없으면 0, 걸음 수) · (해 복사휘도에 곱할 배율 rgb — 투과율 · 대기 모드의 해 배율, 산란 옥타브 수) ·
    // (구름이 받는 하늘빛 rgb, 층 바닥에서 가리는 비율) · (땅에서 반사해 올라오는 빛 rgb, 산란 옥타브마다 이어지는 몫).
    float4 g_SkyCloudVolume;
    // 시간 누적 표본(기록 첨부를 첫 출력으로 쓰는 패스마다, C++ FrameRecorder::bindOutputHistory) — (텍셀 안 자리 xy: 텍셀 단위 ±0.5, 걸음 시작 0..1, 첨부 나눗수). 기록을 버리면 0 번 표본부터.
    float4 g_TemporalSample;
    // 볼륨 안개(안개 패스 fog.hlsl) — (볼륨 안개 켬 1, 볼륨 거리, 산란 배율, 이방성). 켬은 이 뷰에서 froxel 패스가 돈 프레임만 1 이다(FrameRecorder::executeFogPass 가 고쳐 쓴다).
    float4 g_FogVolumeParams;
    float4 g_FogVolumeTemporal; // 볼륨 안개 froxel 패스(C++ FrameFog::makeTemporalParams) — (기록 비율: 기록이 없으면 0, 방향광 그림자 표본 수: 0 이면 읽지 않음, 0, 0)
    float4 g_FogDebugParams;    // 안개 진단 보기(C++ FrameFog::makeDebugParams) — x 보기(0 없음 · 1 비교 · 2 산란 단면 · 3 투과율 단면), y 단면 조각, z 비교 경계 uv.x. 안개 패스만 읽는다
    // 데칼 구조 버퍼 g_SwDecals(decal.hlsl)의 원소 수 — 범위 밖 원소를 막는다. 묶음의 첫 원소는 루트 상수 g_SwDrawFirst 다.
    uint g_DecalCount;
    uint g_DeferredTileCapacity; // 디퍼드 조명 타일 목록의 종류 하나 칸 수(deferred_lighting.hlsl VSTile — 타일 그리기만 쓴다)
    // 마스크 볼륨(binding_slots.hlsli 10 절 SW_MASK_*, C++ GPULightBuffer::getMaskVolumeFirst)의 라이트 버퍼 안 첫 원소와 수. 수가 0 이면 읽지 않는다.
    uint g_SwMaskVolumeFirst;
    uint g_SwMaskVolumeCount;
    // bindless 번호 칸(C++ shaderslot::BindlessIndexField) — C++ 가 패스 레지스트리의 번호로 채우는 칸은 컴파일러가 넣는 매크로로만 선언한다.
    // 엔진 텍스처는 SW_ENGINE_TEXTURE_INDEX_<칸>(C++ 열거 EngineTextureRole 의 열거자 이름), 엔진 구조 버퍼는 SW_ENGINE_BUFFER_INDEX_<선언 이름>(표 kEngineStructuredBufferNames 의 줄 그대로)다.
    // 바인더는 표에 있는 칸만 채운다. 표 밖 이름으로 번호 칸을 두면 채우는 쪽이 없어 굽기 검사가 멈춘다. 걸려 있지 않은 칸은 kInvalidIndex 다.
    // 표에 없는 엔진 텍스처 인덱스는 에뮬 백엔드(DX11 · GL)가 칸을 몰라 자홍을 낸다. 아래 32 줄은 SW_ENGINE_TEXTURE_COUNT 와 같은 수다.
#if !defined( SW_ENGINE_TEXTURE_INDEX_0 ) || !defined( SW_ENGINE_TEXTURE_INDEX_31 ) || defined( SW_ENGINE_TEXTURE_INDEX_32 ) || SW_ENGINE_TEXTURE_COUNT != 32
    #error "SW_ENGINE_TEXTURE_INDEX_* missing or count changed - ShaderCompiler::appendEngineDefines injects them from the EngineTextureRole enumerator names; match the 32 fields below"
#endif
#if !defined( SW_ENGINE_BUFFER_INDEX_g_SwInstances ) || !defined( SW_ENGINE_BUFFER_INDEX_g_SwVisibleInstanceIDs ) || !defined( SW_ENGINE_BUFFER_INDEX_g_SwShadowTiles ) ||           \
    !defined( SW_ENGINE_BUFFER_INDEX_g_SwMorphVertices ) || !defined( SW_ENGINE_BUFFER_INDEX_g_SwSkinResultOffsets ) || !defined( SW_ENGINE_BUFFER_INDEX_g_SwPrevInstanceWorlds ) || \
    !defined( SW_ENGINE_BUFFER_INDEX_g_SwLights ) || !defined( SW_ENGINE_BUFFER_INDEX_g_SwLightGrid ) || !defined( SW_ENGINE_BUFFER_INDEX_g_SwLightProbes ) ||                       \
    !defined( SW_ENGINE_BUFFER_INDEX_g_SwBatches ) || !defined( SW_ENGINE_BUFFER_INDEX_g_SwVertexAnimation )
    #error "SW_ENGINE_BUFFER_INDEX_* missing - ShaderCompiler::appendEngineDefines injects one per shaderslot::kEngineStructuredBufferNames row; a renamed row must rename the PassCB field below"
#endif
    uint  SW_ENGINE_TEXTURE_INDEX_0;
    uint  SW_ENGINE_TEXTURE_INDEX_1;
    uint  SW_ENGINE_TEXTURE_INDEX_2;
    uint  SW_ENGINE_TEXTURE_INDEX_3;
    uint  SW_ENGINE_TEXTURE_INDEX_4;
    uint  SW_ENGINE_TEXTURE_INDEX_5;
    uint  SW_ENGINE_TEXTURE_INDEX_6;
    uint  SW_ENGINE_TEXTURE_INDEX_7;
    uint  SW_ENGINE_TEXTURE_INDEX_8;
    uint  SW_ENGINE_TEXTURE_INDEX_9;
    uint  SW_ENGINE_TEXTURE_INDEX_10;
    uint  SW_ENGINE_TEXTURE_INDEX_11;
    uint  SW_ENGINE_TEXTURE_INDEX_12;
    uint  SW_ENGINE_TEXTURE_INDEX_13;
    uint  SW_ENGINE_TEXTURE_INDEX_14;
    uint  SW_ENGINE_TEXTURE_INDEX_15;
    uint  SW_ENGINE_TEXTURE_INDEX_16;
    uint  SW_ENGINE_TEXTURE_INDEX_17;
    uint  SW_ENGINE_TEXTURE_INDEX_18;
    uint  SW_ENGINE_TEXTURE_INDEX_19;
    uint  SW_ENGINE_TEXTURE_INDEX_20;
    uint  SW_ENGINE_TEXTURE_INDEX_21;
    uint  SW_ENGINE_TEXTURE_INDEX_22;
    uint  SW_ENGINE_TEXTURE_INDEX_23;
    uint  SW_ENGINE_TEXTURE_INDEX_24;
    uint  SW_ENGINE_TEXTURE_INDEX_25;
    uint  SW_ENGINE_TEXTURE_INDEX_26;
    uint  SW_ENGINE_TEXTURE_INDEX_27;
    uint  SW_ENGINE_TEXTURE_INDEX_28;
    uint  SW_ENGINE_TEXTURE_INDEX_29;
    uint  SW_ENGINE_TEXTURE_INDEX_30;
    uint  SW_ENGINE_TEXTURE_INDEX_31;
    uint  g_Flags;
    uint  SW_ENGINE_BUFFER_INDEX_g_SwInstances;          // 인스턴스 구조버퍼가 걸려 있으면 유효, kInvalidIndex 면 단위 월드 행렬 폴백 (풀스크린·픽스처)
    uint  g_SwInstanceCount;                             // 인스턴스 버퍼 원소 수 — 범위 밖 인덱스를 막는다 (DX12 루트 SRV 는 경계 검사가 없다)
    uint  SW_ENGINE_BUFFER_INDEX_g_SwVisibleInstanceIDs; // 컬링이 만든 가시 ID 목록이 걸려 있으면 유효, 아니면 kInvalidIndex
    uint  g_SwVisibleSlotCount;                          // 그 목록의 칸 수(가시 구간의 합 — LOD 그룹이 없으면 인스턴스 수) — 범위 밖 슬롯을 막는다
    uint  g_SwVisiblePerSlot;                            // 컬링 슬롯 하나의 가시 목록 칸 수(C++ GPUCullLayout::_visiblePerSlot). 인스턴스 슬롯 ÷ 이 값이 그 인스턴스의 컬링 슬롯이다
    uint  SW_ENGINE_BUFFER_INDEX_g_SwShadowTiles;        // 그림자 타일 표(g_SwShadowTiles, t11)가 걸려 있으면 유효. 그림자 패스가 타일을 묶어 그릴 때만 건다(View::getInstanceViewProjection)
    uint  g_SwShadowTileCount;                           // 그 표의 원소 수. 범위 밖 원소를 막는다
    uint  SW_ENGINE_BUFFER_INDEX_g_SwMorphVertices;      // GPU 가 변형한 정점 풀이 걸려 있으면 유효, 아니면 kInvalidIndex
    uint  g_SwMorphVertexCount;                          // 그 풀의 원소 수 — 범위 밖 인덱스를 막는다
    uint  SW_ENGINE_BUFFER_INDEX_g_SwSkinResultOffsets;  // 스킨 칸 → 결과 시작 표(g_SwSkinResultOffsets, t14)가 걸려 있으면 유효, 아니면 kInvalidIndex
    uint  g_SwSkinResultOffsetCount;                     // 그 표의 칸 수 — 범위 밖 칸을 막는다
    uint  g_SwSkinResultShift;                           // 스킨 결과의 이번 벌 이동(정점) — 스킨 구간은 두 벌이고 표의 시작은 앞 벌 기준이다(C++ GPUDeformPool::getSkinCurrentShift)
    uint  g_SwSkinPreviousShift;                         // 지난 프레임 스킨 결과가 든 벌의 이동(정점). kInvalidIndex 면 기록이 없다(배치가 바뀐 프레임) — 화면 속도의 지난 위치가 이번 위치다
    uint  SW_ENGINE_BUFFER_INDEX_g_SwPrevInstanceWorlds; // 지난 월드 행렬 버퍼(g_SwPrevInstanceWorlds, t15)가 걸려 있으면 유효, 아니면 kInvalidIndex — 지난 행렬이 이번 행렬이다(속도는 카메라 움직임뿐)
    uint  g_SwPrevInstanceWorldCount;                    // 그 버퍼의 원소 수(인스턴스 수) — 범위 밖 번호를 막는다
    uint  SW_ENGINE_BUFFER_INDEX_g_SwLights;             // 씬 라이트 버퍼가 걸려 있으면 유효, 아니면 kInvalidIndex
    uint  g_SwLightCount;                                // 그 버퍼의 빛 원소 수 (0 이면 빛 없음 — 앰비언트만 받는다)
    uint  g_SwLightElementCount;                         // 그 버퍼의 전체 원소 수(빛 + 뒤에 붙은 그림자 타일 원소) — 범위 밖 타일 원소를 막는다(LightBuffer::loadElement)
    uint  SW_ENGINE_BUFFER_INDEX_g_SwLightGrid;          // 라이트 그리드 버퍼(g_SwLightGrid, t12)가 걸려 있으면 유효, 아니면 kInvalidIndex
    uint  g_SwLightGridBase;                             // 지금 뷰의 라이트 그리드 첫 단어(g_SwLightGrid 안). kInvalidIndex 면 그리드 없이 목록 전체를 돈다(gv_lightCulling 0)
    uint  g_SwLightGridWordCount;                        // 그 버퍼의 단어 수 — 범위 밖 단어를 막는다(LightGrid::loadWord)
    uint  SW_ENGINE_BUFFER_INDEX_g_SwLightProbes;        // 라이트 프로브 SH9 버퍼(g_SwLightProbes, t13)가 걸려 있으면 유효, 아니면 kInvalidIndex — 프로브 볼륨 원소는 이것이 유효할 때만 읽는다
    uint  g_SwLightProbeElementCount;                    // 그 버퍼의 원소(float4) 수 — 범위 밖 원소를 막는다(LightProbe::readElement)
    uint  SW_ENGINE_BUFFER_INDEX_g_SwBatches;            // 씬 배치 표가 걸려 있으면 유효, 아니면 kInvalidIndex (풀스크린·픽스처)
    uint  g_SwBatchCount;                                // 그 표의 원소 수 — 범위 밖 배치 번호를 막는다
    uint  SW_ENGINE_BUFFER_INDEX_g_SwVertexAnimation;    // 정점 애니메이션(VAT) 표가 걸려 있으면 유효, 아니면 kInvalidIndex
    uint  g_SwVertexAnimationCount;                      // 그 표의 단어(uint32) 수 — 범위 밖 번호를 막는다
    float g_SwVertexAnimationTime;                       // VAT 시계(초) — 게임 스레드의 군중 시계를 EngineConfig _shaderTimeRollover 주기로 접은 값(인스턴스 위상도 같은 접힌 시계로 잰다)
    float g_SwMaterialTime;                              // 머티리얼 애니메이션 시계(초, 툰 UV 애니메이션) — VAT 시계와 같은 값이지만 VAT 표가 없어도 늘 걸린다
    uint  g_VirtualShadowElement;                        // g_SwLights 의 빛 뒤에서 가상 그림자 머리 원소의 자리 + 1. 0 이면 끔(lighting.hlsli Shadow::sampleVirtualPages)
    // 풀스크린 패스(`_type="Fullscreen"`, C++ FrameRecorder::executeFullscreenPass)의 칸 — 셰이더가 binding.hlsli 를 include 하기 전에 적는다:
    //     #define SW_PASS_CB_USER_PARAMS uint g_<입력>Index; uint g_<출력>HistoryIndex; float g_<값>;
    // 엔진 칸과 같은 규칙으로 C++ 가 리플렉션 이름으로 채운다(미러 없음). 유니티 Full Screen Pass 가 셰이더 프로퍼티 이름으로 거는 쪽이고, 언리얼은 패스마다 C++ 매개변수 구조체를 따로 선언한다.
    // 엔진 칸 뒤에 붙어 엔진 칸의 자리가 바뀌지 않고, 칸 수는 로드 검증이 막는다(RenderGraphPassDesc::kMaxNamedPassCBParams).
#if defined( SW_PASS_CB_USER_PARAMS )
    // 표지(C++ shaderslot::kPassUserParamsBegin). 채우지 않는다. 굽기 검사가 이 오프셋부터는 엔진 표와 맞추지 않는다 — 엔진 칸은 모두 이 위에 둔다.
    uint g_PassUserParamsBegin;
    SW_PASS_CB_USER_PARAMS
#endif
};

// ------------------------------------------------------------------------------
// 2) 드로우별 루트 상수 — **배치마다 달라지는 값만** 여기 둔다.
//    PassCB 는 패스당 한 번 올리는 버퍼라, 배치마다 바뀌는 값을 거기 넣으면 한 패스의 드로우들이 서로를
//    덮어써 전부 마지막 값을 읽는다(GPU 는 제출 뒤에 읽는다). 언리얼이 FMeshDrawCommand 의 느슨한
//    파라미터를 드로우별로 싣는 자리와 같다. DX12 루트 상수 / Vulkan 푸시 상수 / DX11·GL 은 b2 에뮬.
//    컴퓨트 셰이더는 자기 루트 상수 블록을 직접 선언하므로(예: compute_texture_write.hlsl) 여기서는 빼 둔다 —
//    한 셰이더에 블록이 둘이면 재정의다. 자기 블록을 쓰는 그래픽스 셰이더(canvas.hlsl)는 include 앞에 SW_OWN_ROOT_CONSTANTS 를 정의한다.
// ------------------------------------------------------------------------------
#if !defined( SW_STAGE_COMPUTE ) && !defined( SW_OWN_ROOT_CONSTANTS )
SW_ROOT_CONSTANTS_BEGIN
{
    // 이 드로우 그룹의 머티리얼 데이터 버퍼(g_SwMaterials) 원소 수 — SW_MATERIAL 이 클램프한다. 그룹(같은 PSO·머티리얼 버퍼) 안에서
    // 같다. 배치마다 다른 값(인스턴스 시작·모프 풀 시작·정점 풀 시작)은 루트 상수가 아니라 배치 표(g_SwBatches)에 있고, 정점은
    // 인스턴스 슬롯 스트림(정점 셰이더 인자 SW_INSTANCESLOT)으로 자기 인스턴스를, 인스턴스로 자기 배치를 찾는다 — 그래서 같은 PSO 의
    // 배치들이 루트 상수를 바꾸지 않고 멀티 드로우 하나로 나간다.
    uint g_SwMaterialCount;
    // 그림자 타일 묶어 그리기: 이 그리기의 첫 컬링 슬롯(g_SwShadowTileFirstSlot)이 읽는 타일 표 원소. 슬롯이 하나 늘면 원소도 하나 는다(View::getInstanceViewProjection).
    // kInvalidIndex 면 타일을 묶지 않은 그리기다(g_SwDrawMatrix). 타일마다 바뀌는 값이라 PassCB 에 두면 타일마다 상수 버퍼를 새로 잡아야 한다.
    uint g_SwShadowTileEntry;
    uint g_SwShadowTileFirstSlot;
    // 미리 돌린 스왑체인 이미지에 쓰는 풀스크린 그리기(Present)의 회전 수(fullscreen.hlsli). 다른 그리기는 0 이다(FrameRecorder::bindForDraw).
    uint g_SwSurfaceQuarterTurns;
    // 아래는 그리기마다 바뀌는 값이다(C++ DrawRootConstants — 차례가 같아야 한다). 그림자 패스는 이 행렬로 투영한다: 타일을 묶지 않은 그리기는 타일 행렬,
    // 그 밖은 기준 볼륨(PassCB g_LightViewProj 와 같은 값). 확장 요소(extension_draw_demo.hlsl)는 요소의 월드 행렬이다.
    float4x4 g_SwDrawMatrix;
    uint     g_SwDrawFirst;   // 데칼 묶음의 첫 원소 · 렌즈 플레어 구간의 첫 스프라이트(D3D 는 시작 인스턴스 · 정점을 SV_ 값에 더하지 않는다)
    uint     g_SwDrawTexture; // 렌즈 플레어 Image 구간의 텍스처 번호(MaterialTexture::sampleIndex 의 뜻, 절차적 구간은 kInvalidIndex)
    float    g_SwDrawWeight;  // 후처리 머티리얼의 블렌더블 무게(0..1, post_process_material_main.hlsli)
    uint     g_SwDrawSource;  // 원본(SourceColor) 역할의 텍스처 번호. C++ bindForDraw 가 레지스트리에서 그리기마다 채운다
    // 확장 요소 상수(C++ ExtensionDrawElement::_arrConstant). 확장 셰이더는 이름이 아니라 번호로 읽는다(언리얼 Custom Primitive Data 자리). 다른 그리기는 읽지 않는다.
    float4 g_SwDrawConstants[2];
};
SW_ROOT_CONSTANTS_END
    // 원본 번호는 그리기마다 바뀐다(쿠키 아틀라스 칸 · 이어 그린 후처리 머티리얼). PassCB 칸 g_SourceColorIndex 는 위에서 선언을 마쳤고,
    // 이 아래 읽기만 루트로 돌린다. PassCB 에서 읽으면 원본이 바뀔 때마다 PassCB 칸을 새로 잡아야 한다. 컴퓨트 · 자기 블록 셰이더는 PassCB 칸 그대로다.
    #define g_SourceColorIndex SW_ROOT( g_SwDrawSource )
static uint MaterialBuffer::getDrawCount()
{
    return SW_ROOT( g_SwMaterialCount );
}
static uint SurfaceRotation::getQuarterTurns()
{
    return SW_ROOT( g_SwSurfaceQuarterTurns );
}
#else
    #if defined( SW_PASS_SHADOW )
        #error "shadow pass shaders project with the root block's g_SwDrawMatrix - do not use SW_OWN_ROOT_CONSTANTS or the compute stage with SW_PASS_SHADOW"
    #endif
// 컴퓨트 · 자기 블록을 쓰는 셰이더에는 이 블록이 없다 — 그래픽스 전용 헬퍼(SW_MATERIAL)가 컴파일만 되게 0 으로 둔다.
static uint MaterialBuffer::getDrawCount()
{
    return 0u;
}
#endif

// 뷰-투영 — 그림자 패스는 그리기의 빛 뷰-투영(루트 상수), 나머지는 카메라다. 클립 위치를 만드는 쪽은 패스를 가르지 않고 이것을 부른다.
#if defined( SW_PASS_SHADOW )
static float4x4 View::getViewProjection()
{
    return SW_ROOT( g_SwDrawMatrix );
}
#else
static float4x4 View::getViewProjection()
{
    return g_ViewProj;
}
#endif

// 그림자 타일 표 — 점광 · 스폿 · 캐스케이드 타일을 한 그리기 묶음으로 그릴 때 타일마다의 뷰-투영(C++ FrameShadowData::collectLocalTileViews · appendCascadeTileViews 가 채운다, 원소 64 바이트).
// 타일은 인스턴스의 컬링 슬롯으로 고른다: 슬롯마다 가시 목록 구간이 따로라(GPUCullLayout) 인스턴스 슬롯 ÷ 슬롯당 칸 수가 그 그리기의 컬링 슬롯이다.
// 언리얼 인스턴스드 스테레오가 인스턴스 번호로 뷰를 고르는 자리다. 웹은 단계당 저장 버퍼 한도(8)가 이미 차서 표 없이 타일마다 루트 상수 행렬로 그린다(C++ 도 묶지 않는다).
#if defined( SW_PASS_SHADOW ) && !defined( SW_STAGE_STORAGE_BUFFER_LIMIT_8 )
struct ShadowTileView
{
    float4x4 _viewProj;
};
SW_DECLARE_STRUCTURED_BUFFER( ShadowTileView, g_SwShadowTiles, SW_SLOT_PASS_SRV );

static float4x4 View::getInstanceViewProjection( uint instanceSlot )
{
    const uint entry    = SW_ROOT( g_SwShadowTileEntry );
    float4x4   viewProj = View::getViewProjection();
    if ( g_SwShadowTilesIndex != kInvalidIndex && entry != kInvalidIndex && g_SwVisiblePerSlot > 0u )
    {
        const uint tile = entry + instanceSlot / g_SwVisiblePerSlot - SW_ROOT( g_SwShadowTileFirstSlot );
        if ( tile < g_SwShadowTileCount )
            viewProj = g_SwShadowTiles[tile]._viewProj;
    }
    return viewProj;
}
#else
static float4x4 View::getInstanceViewProjection( uint instanceSlot )
{
    return View::getViewProjection();
}
#endif

/**
 * @brief 이 월드 위치에서 카메라로 가는 단위 방향입니다. 원근 · 직교 둘 다 맞다 — 이 위치를 지나는 시선의 가까운 면 점과 먼 면 점을 잇는다.
 * @details PassCB 에 카메라 위치 칸을 두지 않고 뷰-투영(g_ViewProj · g_InvViewProj)에서 구한다 — 직교 카메라는 위치가 시선 방향을 정하지 않는다.
 */
static float3 View::computeToView( float3 worldPosition )
{
    const float4 clip  = mul( float4( worldPosition, 1.0f ), g_ViewProj );
    const float2 ndcXy = clip.xy / max( abs( clip.w ), 1e-6f ) * sign( clip.w ); // 카메라 뒤의 점(w < 0)도 시선이 맞는다(툰 외곽선 · 물의 정점)
    // 깊이 0 과 1 의 두 점은 역행렬의 셋째 행(깊이)만큼 다르다 — 행렬 곱 둘 대신 공통 합 하나로 구한다.
    const float4 nearPoint = ndcXy.x * g_InvViewProj[0] + ndcXy.y * g_InvViewProj[1] + g_InvViewProj[3];
    const float4 farPoint  = nearPoint + g_InvViewProj[2];
    return normalize( nearPoint.xyz / nearPoint.w - farPoint.xyz / farPoint.w );
}

/** @brief 이 월드 위치의 뷰 깊이입니다. 깊이 버퍼에서 되짚는 식(Transform::computeViewDepthFromDepth)과 같은 값이다. */
static float View::computeViewDepth( float3 worldPosition )
{
    return mul( float4( worldPosition, 1.0f ), g_ViewProj ).w;
}

// ------------------------------------------------------------------------------
// 3) GPUScene 인스턴스 버퍼 (per-instance world/material/스프라이트 프레임 · 색). 원소 정의는 instance_data.hlsli 하나다(컴퓨트도 그것을 쓴다).
//    네 백엔드 공통 — 엔진이 리플렉션 슬롯 t4 에 인스턴스 버퍼를 바인딩한다 (레지스트리 이름 "SwInstances"). 읽는 함수는 8 절.
// ------------------------------------------------------------------------------
SW_DECLARE_STRUCTURED_BUFFER( InstanceData, g_SwInstances, SW_SLOT_INSTANCE_SRV );

// ------------------------------------------------------------------------------
// 4) 씬 배치 테이블 — C++ GPUBatchInfo 와 레이아웃 일치(4바이트 스무 칸, 80바이트, batch_data.hlsli).
//    배치마다 다른 값은 전부 여기 있다. 정점은 인스턴스(InstanceData::load)의 meshBatchIndex 로 자기 배치를 찾는다.
// ------------------------------------------------------------------------------
// 원소 정의는 batch_data.hlsli 하나다(컬링 컴퓨트도 같은 파일을 쓴다).
#include "shared/common/batch_data.hlsli"

SW_DECLARE_STRUCTURED_BUFFER( BatchData, g_SwBatches, SW_SLOT_BATCH_SRV );

/**
 * @brief 배치 표의 원소. 표가 안 걸렸거나(풀스크린·픽스처) 범위 밖이면 "인스턴스 0 부터 · 모프 없음 · 정점 풀 없음" 이다.
 * @note 분기는 있지만 early-return 은 없다 — GL 드라이버가 early-return 을 잘못 컴파일한 사연은 MorphPool::computeElement 참고.
 */
static BatchData BatchData::load( uint batchIndex )
{
    BatchData batch;
    batch._instanceBase        = 0u;
    batch._instanceCount       = 0u;
    batch._sortMode            = 0u;
    batch._morphVertexBase     = kInvalidIndex;
    batch._baseVertex          = 0u;
    batch._vertexAnimationBase = kInvalidIndex;
    batch._visibleBase         = 0u;
    batch._lodLevelCount       = 0u;
    batch._lodError            = 0.0f;
    batch._uvDensity           = 0.0f;
    batch._meanEdgeLength      = 0.0f;
    batch._compactHead         = kInvalidIndex;
    batch._compactCount        = 0u;
    const bool bValid          = ( g_SwBatchesIndex != kInvalidIndex ) && ( batchIndex < g_SwBatchCount );
    if ( bValid )
        batch = g_SwBatches[batchIndex];
    return batch;
}

// ------------------------------------------------------------------------------
// 5) 모프 정점 풀 — GPU 가 변형한 정점. C++ `GPUMorphVertex` 와 바이트 배치 일치(float4 셋).
//    메시마다 버퍼를 따로 두지 않고 **풀 하나에 구간을 나눠 쓴다** — 언리얼 GPU Skin Cache 가 캐시
//    버퍼 하나를 할당해 나눠 쓰는 것과 같다. 그래야 드로우 사이에 바인딩이 바뀌지 않는다(이 엔진의 규약).
// ------------------------------------------------------------------------------
// **구조체가 아니라 평면 uint 배열이다.** 정점 하나가 단어 SW_MORPH_RESULT_WORDS_PER_VERTEX 개 — 위치 float 비트 셋, 노멀 · 탄젠트 옥타헤드럴(Octahedral::pack) 하나씩.
// 탄젠트 부호(w)는 변형으로 바뀌지 않아 싣지 않는다(입력 스트림 값). 예전 float4 셋(48 B)에서 20 B 다 — 언리얼 스킨 캐시도 법선 · 탄젠트를 묶어 쓴다.
// 주의: `struct { float4 pos; float4 nrm; }` 로 두면 레이아웃이 네 백엔드에서 같아도(ArrayStride 32 · 오프셋 0/16)
// OpenGL 만 **같은 원소의 두 멤버를 다른 원소에서 읽는다**(셰이더 모양에 따라 달라진다 — 드라이버의 SPIR-V 경로가
// 구조체 멤버 로드를 다루는 방식). 평면 배열은 멤버가 없으니 그 자리가 아예 없다.
// 색은 담지 않는다 — 정점 셰이더가 색·UV 는 **입력 스트림에서** 읽고 풀에서는 위치와 노멀만 가져간다.
SW_DECLARE_STRUCTURED_BUFFER( uint, g_SwMorphVertices, SW_SLOT_MORPH_VERTEX_SRV );
// 스킨 칸 → (결과 시작, 변형한 LOD 단계의 첫 정점) 표(binding_slots.hlsli SW_SLOT_SKIN_RESULT_OFFSET_SRV, C++ GPUSkinResultOffset). 스킨 결과는 메시가 아니라 칸(유닛 · 군중 묶음)마다 하나라
// 같은 메시의 캐릭터들이 한 배치로 그려지고, 칸마다 그리는 단계 하나만 변형된다.
SW_DECLARE_STRUCTURED_BUFFER( uint2, g_SwSkinResultOffsets, SW_SLOT_SKIN_RESULT_OFFSET_SRV );

/** @brief 스킨 칸의 (결과 시작, 단계 첫 정점) — 칸이 없거나(@p skinSlot 이 kInvalidIndex) 표가 안 걸렸으면 시작이 kInvalidIndex. 분기는 있지만 early-return 은 없다. */
static uint2 MorphPool::loadSkinResultOffset( uint skinSlot )
{
    uint2      base   = uint2( kInvalidIndex, 0u );
    const bool bValid = ( skinSlot != kInvalidIndex ) && ( g_SwSkinResultOffsetsIndex != kInvalidIndex ) && ( skinSlot < g_SwSkinResultOffsetCount );
    if ( bValid )
        base = g_SwSkinResultOffsets[skinSlot];
    return base;
}

/**
 * @brief 이 정점의 풀 원소 번호 — 모프 대상이 아니면 `kInvalidIndex`.
 * @details 폴백이 조건 셋인 이유: (1) 이 배치가 모프 대상이 아니거나, (2) 풀이 안 걸렸거나,
 *          (3) 예산이 모자라 이 메시가 풀에 못 들어갔을 수 있다. 셋 다 "레스트 포즈로 그린다" 로
 *          끝나야 한다 — 언리얼도 스킨 캐시가 차면 일반 경로로 되돌아간다.
 */
// **분기 없는 한 식이어야 한다.** 주의: `if (base == INVALID || …) return INVALID;` 같은 early-return 을 DXC 는
// SPIR-V 의 `OpSwitch(0){ default: … }` 구조로 내는데, OpenGL 드라이버가 그 모양을 잘못 컴파일해 **같은 인보케이션에서
// 같은 UBO 멤버를 두 번 읽어 다른 값**(0 과 -1)을 낸다 — 결과는 정점마다 한 칸 앞 원소를 읽는 것(DX12·DX11·Vulkan 은
// 같은 소스로 멀쩡하다). 이 회귀를 픽셀로 잡는 GPU 테스트는 지금 없다(옛 RenderPassGPUTest.MorphPoolIdentityMatchesRest, 3f70e665f3 에서 지웠다).
static uint MorphPool::computeElement( uint batchIndex, uint skinSlot, uint vertexID )
{
    const BatchData batch = BatchData::load( batchIndex );
    // **API 차이 — 이 메시의 로컬 정점 번호.** 씬 드로우는 인덱스 드로우이고 인덱스는 메시 안 번호다. 간접 인자의 baseVertex 를
    // SV_VertexID 가 포함하는지가 백엔드마다 다르다: Vulkan(VertexIndex)·OpenGL(gl_VertexID)은 인덱스 + baseVertex 이고,
    // D3D11·D3D12 는 인덱스 값 그대로다(D3D 의 SV_VertexID 는 BaseVertexLocation 을 더하지 않는다 — SM 6.8 이 SV_StartVertexLocation 을 따로 둔 까닭). 네 백엔드의 스킨 · 모프 골든 시나리오가 이 기대를 본다 —
    // 넷 다 포함한다고 보고 빼기만 하면 DX 에서 정점 풀 첫 메시만 모프된다.
    // 구간 · LOD 배치도 로컬 번호는 메시 안 번호다(인덱스 범위만 다르다). 셰이더 파일에 백엔드 분기는 없다 — 이 헤더가 흡수한다.
#if defined( SW_VERTEX_ID_INCLUDES_BASE_VERTEX )
    const uint local = vertexID - batch._baseVertex; // 풀 밖 메시는 baseVertex 가 0 이라 그대로다
#else
    const uint local = vertexID;
#endif
    // 결과 시작은 메시 종류마다 하나다 — 스킨 메시는 인스턴스의 칸(유닛마다 결과, 변형한 단계의 첫 정점부터), 모프 메시는 배치(메시마다 결과). 폴백이 아니다.
    const uint2 skinResultOffset = MorphPool::loadSkinResultOffset( skinSlot );
    const bool  bSkin            = skinSlot != kInvalidIndex;
    // 스킨 결과는 두 벌이라 이번 벌의 이동을 더한다(표의 시작은 앞 벌 기준). 표가 없는 칸(시작 kInvalidIndex)은 그대로 무효로 둔다.
    const uint skinBase = ( skinResultOffset.x != kInvalidIndex ) ? skinResultOffset.x + g_SwSkinResultShift : kInvalidIndex;
    const uint base     = bSkin ? skinBase : batch._morphVertexBase;
    const uint element  = base + ( local - ( bSkin ? skinResultOffset.y : 0u ) ); // 칸의 인스턴스는 모두 변형한 그 단계를 그린다(구간 컴포넌트는 주 메시의 단계를 따른다 — MeshComponent::setLODIndex)
    // 잘못된 번호(밑돎으로 커진 local)는 element 가 풀 크기를 넘어 여기서 걸러진다.
    const bool bValid = ( base != kInvalidIndex ) && ( g_SwMorphVerticesIndex != kInvalidIndex ) && ( element < g_SwMorphVertexCount );
    return bValid ? element : kInvalidIndex;
}

/**
 * @brief 이 정점의 위치·노멀 — 모프 대상이면 GPU 가 변형한 값을, 아니면 입력 스트림 값을 돌려준다.
 * @details 위치와 노멀을 **함께** 돌려주는 이유는 둘이 같이 변하기 때문이다. 노멀은 정점 속성이므로 위치만 바꾸면
 *          **레스트 포즈의 노멀**이 남아 변형된 표면이 원래 모양대로 칠해진다.
 */
static void MorphPool::loadVertex( uint batchIndex, uint skinSlot, uint vertexID, float3 restPosition, float3 restNormal, out float3 outPosition, out float3 outNormal )
{
    outPosition        = restPosition;
    outNormal          = restNormal;
    const uint element = MorphPool::computeElement( batchIndex, skinSlot, vertexID );
    if ( element != kInvalidIndex )
    {
        const uint word = element * SW_MORPH_RESULT_WORDS_PER_VERTEX;
        outPosition     = asfloat( uint3( g_SwMorphVertices[word], g_SwMorphVertices[word + 1u], g_SwMorphVertices[word + 2u] ) );
        outNormal       = Octahedral::unpack( g_SwMorphVertices[word + 3u] );
    }
    // 칸이 있는데 결과가 없다(풀 상한 초과 · 버퍼 실패 — 풀이 오류를 남겼다) — 레스트 포즈로 대신 그리지 않는다. 거절은 스킨 칸(메시) 단위라 모든 정점을 한 점으로
    // 모으면 넓이 0 삼각형이 되어 래스터가 그리지 않는다. NaN 위치는 쓰지 않는다 — WGSL 은 무한대 · NaN 상수를 받지 않는다(Tint 가 상수 접기에서 멈췄다).
    const bool bRefused = ( skinSlot != kInvalidIndex ) && ( element == kInvalidIndex );
    outPosition         = bRefused ? float3( 0.0f, 0.0f, 0.0f ) : outPosition;
}

/**
 * @brief 이 정점의 **지난 프레임** 로컬 위치 — 화면 속도의 지난 위치다. 스킨 결과의 지난 벌이 있으면 그 값, 없으면(스킨이 아님 · 배치가 바뀐 프레임 · 모프 메시) @p currentPosition.
 * @details 스킨 구간은 두 벌이고 이번 벌과 지난 벌의 차이는 벌 크기 하나다(g_SwSkinResultShift · g_SwSkinPreviousShift). 모프(블렌드 셰이프 컴퓨트) 메시는 한 벌이라 변형의 속도는 싣지 않는다 — 물체 움직임은 지난 월드 행렬이 싣는다.
 *          early-return 이 없다 — GL 드라이버 사연은 MorphPool::computeElement 참고.
 */
static float3 MorphPool::loadPreviousPosition( uint batchIndex, uint skinSlot, uint vertexID, float3 currentPosition )
{
    float3     previous = currentPosition;
    const uint element  = MorphPool::computeElement( batchIndex, skinSlot, vertexID );
    // 이번 벌 번호에서 이번 이동을 빼고 지난 이동을 더한다. 부호 없는 덧셈은 감겨도 같은 값이다.
    const uint previousElement = element - g_SwSkinResultShift + g_SwSkinPreviousShift;
    const bool bValid          = ( skinSlot != kInvalidIndex ) && ( element != kInvalidIndex ) && ( g_SwSkinPreviousShift != kInvalidIndex ) && ( previousElement < g_SwMorphVertexCount );
    if ( bValid )
    {
        const uint word = previousElement * SW_MORPH_RESULT_WORDS_PER_VERTEX;
        previous        = asfloat( uint3( g_SwMorphVertices[word], g_SwMorphVertices[word + 1u], g_SwMorphVertices[word + 2u] ) );
    }
    return previous;
}

/**
 * @brief 이 정점의 탄젠트(xyz 로컬 방향, w 바이탄젠트 부호) — 모프 · 스킨 대상이면 컴퓨트가 돌린 값을, 아니면 입력 스트림 값을 돌려준다.
 * @details 부호는 변형으로 바뀌지 않아 입력 스트림 값을 쓴다. 노멀 맵을 읽는 셰이더만 부른다 — 부르지 않는 패스는 이 로드가 빠진다.
 *          early-return 이 없다 — GL 드라이버 사연은 MorphPool::computeElement 참고.
 */
static float4 MorphPool::loadTangent( uint batchIndex, uint skinSlot, uint vertexID, float4 restTangent )
{
    const uint element = MorphPool::computeElement( batchIndex, skinSlot, vertexID );
    return ( element == kInvalidIndex ) ? restTangent : float4( Octahedral::unpack( g_SwMorphVertices[element * SW_MORPH_RESULT_WORDS_PER_VERTEX + 4u] ), restTangent.w );
}

// ------------------------------------------------------------------------------
// 6) 정점 애니메이션(VAT) — 클립 하나를 미리 스키닝해 베이크한 프레임 × 정점 테이블(C++ `MeshVertexAnimation`, `GPUVertexAnimationPool`).
//    먼 군중은 CPU 포즈 · GPU 스키닝 없이 이 테이블을 **인스턴스마다 다른 시각**(g_SwVertexAnimationTime + instance._vertexAnimationPhase)으로 읽는다.
//    표는 32 비트 단어 배열이다. 메시마다 머리 단어 SW_VERTEX_ANIMATION_HEADER_WORDS 개(프레임 수 · 프레임율 · 정점 수 · 반복 · 위치 경계 중심 · 반 크기) 뒤에
//    원소가 프레임 우선 순서로 이어진다. 원소 하나 = 단어 둘(8 B): 단어0 = 위치 x · y(snorm16 둘), 단어1 = 위치 z(snorm16) · 옥타헤드럴 법선 u · v(snorm8 둘).
//    텍스처가 아니라 구조버퍼인 것은 모프 풀과 같은 이유다(정점 셰이더가 SV_VertexID 로 읽는다 — 네 백엔드가 같은 경로).
// ------------------------------------------------------------------------------
SW_DECLARE_STRUCTURED_BUFFER( uint, g_SwVertexAnimation, SW_SLOT_VERTEX_ANIMATION_SRV );
// 헤더 · 원소 단어 수는 SW_VERTEX_ANIMATION_HEADER_WORDS · SW_VERTEX_ANIMATION_WORDS_PER_ELEMENT(binding_slots.hlsli — C++ MeshVertexAnimationElement 와 같은 배치).

/** @brief 원소의 법선(snorm8 옥타헤드럴 둘, 단어1 의 위쪽 16 비트)을 단위 노멀로 푼다. C++ `MeshVertexAnimation::unpackNormal` 과 같은 식이다. */
static float3 VertexAnimation::loadNormal( uint element )
{
    return Octahedral::decode( PackUtil::unpackSnorm8x4( g_SwVertexAnimation[element + 1u] ).zw ); // 바이트 2 · 3 = u · v
}

/**
 * @brief 이 정점의 VAT 두 프레임 원소 번호와 사이 비율. VAT 가 없으면 `outValid` 가 거짓이다.
 * @details 프레임 고르기는 C++ 와 함께 쓰는 `VertexAnimationMath::computeFrame`(instance_data.hlsli)이다.
 *          early-return 이 없다 — GL 드라이버 사연은 MorphPool::computeElement 참고.
 */
void InstanceData::computeVertexAnimationElements( uint vertexID, out bool outValid, out uint outFirstElement, out uint outSecondElement, out float outAlpha )
{
    const BatchData batch = BatchData::load( _meshBatchIndex );
    // VAT 표는 메시 전체의 정점 순서다 — 로컬 번호가 곧 메시 안 번호다(MorphPool::computeElement 와 같은 API 차이).
#if defined( SW_VERTEX_ID_INCLUDES_BASE_VERTEX )
    const uint meshLocal = vertexID - batch._baseVertex;
#else
    const uint meshLocal = vertexID;
#endif
    const uint                 base         = batch._vertexAnimationBase;
    const bool                 bTable       = ( base != kInvalidIndex ) && ( g_SwVertexAnimationIndex != kInvalidIndex ) && ( base + SW_VERTEX_ANIMATION_HEADER_WORDS <= g_SwVertexAnimationCount );
    const uint                 headerFrames = bTable ? g_SwVertexAnimation[base] : 0u;
    const float                headerRate   = bTable ? asfloat( g_SwVertexAnimation[base + 1u] ) : 0.0f;
    const uint                 vertexCount  = bTable ? g_SwVertexAnimation[base + 2u] : 0u;
    const bool                 bLoop        = bTable && ( g_SwVertexAnimation[base + 3u] != 0u );
    const VertexAnimationFrame frame        = VertexAnimationMath::computeFrame( g_SwVertexAnimationTime + _vertexAnimationPhase, headerRate, max( headerFrames, 1u ), bLoop );
    outFirstElement                         = base + SW_VERTEX_ANIMATION_HEADER_WORDS + ( frame._first * vertexCount + meshLocal ) * SW_VERTEX_ANIMATION_WORDS_PER_ELEMENT;
    outSecondElement                        = base + SW_VERTEX_ANIMATION_HEADER_WORDS + ( frame._second * vertexCount + meshLocal ) * SW_VERTEX_ANIMATION_WORDS_PER_ELEMENT;
    outAlpha                                = frame._alpha;
    outValid                                = bTable && ( headerFrames > 0u ) && ( meshLocal < vertexCount ) && ( outFirstElement + 1u < g_SwVertexAnimationCount ) &&
                                              ( outSecondElement + 1u < g_SwVertexAnimationCount );
}

/**
 * @brief VAT 위치 — 깊이 프리패스와 기본 패스가 비트까지 같아야 해 이 함수 하나로 만든다(precise). 정규화한 두 원소를 보간한 뒤 머리의 경계(중심 + 반 크기)로 푼다.
 * @param headerBase 이 메시의 머리 단어 번호(BatchData::_vertexAnimationBase).
 */
static float3 VertexAnimation::computePosition( uint headerBase, uint firstElement, uint secondElement, float alpha )
{
    const uint     firstWord0       = g_SwVertexAnimation[firstElement];
    const uint     firstWord1       = g_SwVertexAnimation[firstElement + 1u];
    const uint     secondWord0      = g_SwVertexAnimation[secondElement];
    const uint     secondWord1      = g_SwVertexAnimation[secondElement + 1u];
    const float3   firstNormalized  = float3( PackUtil::unpackSnorm16x2( firstWord0 ), PackUtil::unpackSnorm16x2( firstWord1 ).x );
    const float3   secondNormalized = float3( PackUtil::unpackSnorm16x2( secondWord0 ), PackUtil::unpackSnorm16x2( secondWord1 ).x );
    const float3   center           = float3( asfloat( g_SwVertexAnimation[headerBase + 4u] ), asfloat( g_SwVertexAnimation[headerBase + 5u] ), asfloat( g_SwVertexAnimation[headerBase + 6u] ) );
    const float3   halfExtent       = float3( asfloat( g_SwVertexAnimation[headerBase + 7u] ), asfloat( g_SwVertexAnimation[headerBase + 8u] ), asfloat( g_SwVertexAnimation[headerBase + 9u] ) );
    precise float3 position         = center + halfExtent * lerp( firstNormalized, secondNormalized, alpha );
    return position;
}

/**
 * @brief 이 정점의 위치 · 노멀 — VAT 가 걸린 배치면 표에서, 아니면 모프 · 스킨 결과(MorphPool::loadVertex)에서, 그것도 아니면 입력 스트림에서.
 * @details 정점을 읽는 **모든** 패스(본 · G버퍼 · 그림자 · 깊이 프리패스)가 머티리얼 셰이더 뼈대(material_shader_main.hlsli)를 거쳐 이것 하나로 읽는다 —
 *          위치만 읽는 짧은 형태를 따로 두면 패스마다 위치가 비트 단위로 갈라질 수 있어 없앴다.
 */
void InstanceData::loadAnimatedVertex( uint vertexID, float3 restPosition, float3 restNormal, out float3 outPosition, out float3 outNormal )
{
    MorphPool::loadVertex( _meshBatchIndex, _skinSlot, vertexID, restPosition, restNormal, outPosition, outNormal );
    bool  bAnimated;
    uint  firstElement;
    uint  secondElement;
    float alpha;
    computeVertexAnimationElements( vertexID, bAnimated, firstElement, secondElement, alpha );
    if ( bAnimated )
    {
        const float3 firstNormal  = VertexAnimation::loadNormal( firstElement );
        const float3 secondNormal = VertexAnimation::loadNormal( secondElement );
        outPosition               = VertexAnimation::computePosition( BatchData::load( _meshBatchIndex )._vertexAnimationBase, firstElement, secondElement, alpha );
        outNormal                 = normalize( lerp( firstNormal, secondNormal, alpha ) );
    }
}

// ------------------------------------------------------------------------------
// 7) 위치 · 노멀 변환 — 정점 위치를 만드는 모든 지오메트리 패스가 같은 식을 쓰게 한곳에 둔다.
// ------------------------------------------------------------------------------
/**
 * @brief 로컬 위치를 월드로 옮긴다. 정점 위치를 만드는 **모든** 지오메트리 패스가 이것과 Transform::computeClipPosition 를 쓴다.
 * @details 깊이 프리패스와 기본 패스가 같은 정점에서 **비트까지 같은 깊이**를 내야 기본 패스의 LessEqual 이 통과한다(언리얼은 depth-only 패스와
 *          base pass 가 같은 정점 팩토리 코드를 쓴다). 셰이더마다 같은 식을 따로 적으면 컴파일러가 곱셈 · 덧셈을 다르게 묶을 수 있어(FMA)
 *          `precise` 로 묶음을 고정하고 한 함수로 모은다.
 */
static float4 Transform::computeWorldPosition( float3 localPosition, float4x4 world )
{
    precise float4 worldPosition = mul( float4( localPosition, 1.0f ), world );
    return worldPosition;
}

/** @brief 월드 위치를 클립 공간으로 옮긴다(카메라는 g_ViewProj, 그림자는 g_LightViewProj). Transform::computeWorldPosition 와 같은 이유로 precise 다. */
static float4 Transform::computeClipPosition( float4 worldPosition, float4x4 viewProj )
{
    precise float4 clipPosition = mul( worldPosition, viewProj );
    return clipPosition;
}

/**
 * @brief 로컬 노멀을 월드로 옮겨 정규화한다. 노멀을 내보내는 **모든** 지오메트리 패스(forward_lit · gbuffer · gbuffernormal)가 이것을 쓴다.
 * @details 노멀은 위치처럼 월드 행렬로 옮기면 안 된다. 행 벡터 규약(`p' = p · M`)에서 접선은 `t · M` 으로 가므로, 수직을 지키는 노멀은
 *          `n · (M⁻¹)ᵀ` 다. 균등 스케일 · 회전뿐이면 두 식의 방향이 같아 드러나지 않지만, 비균등 스케일(스케일한 부모 아래 회전한 자식도)에서는
 *          노멀이 늘어난 축 **쪽으로** 기울어 조명이 틀린다(`mul( float4( n, 0 ), world )` 가 그렇다).
 *          역행렬은 필요 없다. 3x3 의 `(M⁻¹)ᵀ = cof(M) / det(M)` 이고 여인수 행렬의 행은 월드 행 셋의 외적 셋(r1×r2, r2×r0, r0×r1)이다.
 *          정규화하므로 행렬식은 **부호만** 남긴다 — 거울 변환(det < 0)에서 노멀이 안쪽을 보지 않게 한다. 한 축이 0 인 납작한 물체도
 *          보이는 면의 노멀이 남는다(월드 행렬을 곱하면 그 면의 노멀이 0 이 되어 NaN 이다). 언리얼의 로컬 정점 팩토리도 노멀을
 *          역스케일 · 행렬식 부호로 옮긴다. 이 회귀를 G버퍼 노멀로 잡는 GPU 테스트는 지금 없다(옛 RenderPassGPUTest.NormalsStayPerpendicularUnderNonUniformScale,
 *          3f70e665f3 에서 지웠다).
 */
static float3 Transform::computeWorldNormal( float3 localNormal, float4x4 world )
{
    const float3 row0        = world[0].xyz;
    const float3 row1        = world[1].xyz;
    const float3 row2        = world[2].xyz;
    const float3 cofactor0   = cross( row1, row2 );
    const float3 cofactor1   = cross( row2, row0 );
    const float3 cofactor2   = cross( row0, row1 );
    const float  handedness  = ( dot( row0, cofactor0 ) < 0.0f ) ? -1.0f : 1.0f;
    const float3 worldNormal = localNormal.x * cofactor0 + localNormal.y * cofactor1 + localNormal.z * cofactor2;
    return normalize( worldNormal * handedness );
}

/**
 * @brief 화면 UV와 깊이에서 월드 위치를 복원합니다 (깊이를 읽는 풀스크린 패스 — 디퍼드 조명 · SSR · GTAO · 접촉 그림자 · TAA · 모션 블러).
 * @details G버퍼에 위치를 저장하지 않는다 — 첨부 하나를 통째로 아끼고, 복원은 역행렬 곱 하나다.
 *          이 엔진은 행벡터 규약이라 `mul( 벡터, 행렬 )` 이다(`mul( worldPosition, g_ViewProj )` 와 같은 순서).
 */
static float3 Transform::computeWorldPositionFromDepth( float2 uv, float deviceDepth )
{
    const float2 ndcXy = uv * float2( 2.0f, -2.0f ) + float2( -1.0f, 1.0f );
    const float4 world = mul( float4( ndcXy, deviceDepth, 1.0f ), g_InvViewProj );
    return world.xyz / world.w;
}

/**
 * @brief 화면 UV 와 장치 깊이의 뷰 깊이(카메라 앞축 거리, m)입니다. 깊이를 역뷰-투영으로 되돌린 동차 좌표 w 의 역수가 클립 w 다.
 * @details 원근은 (ndc, depth, 1) · 역행렬 = 월드 / 클립 w 라 근 · 원 평면 상수가 필요 없다. w 만 쓰므로 역행렬의 넷째 열(@p invViewProjColumnW)만 받는다.
 *          피사계 심도 · 모션 블러의 픽셀 구현과 컴퓨트 구현(post_compute.hlsli, 루트 상수로 열을 받는다)이 이 식 하나를 쓴다.
 */
static float Transform::computeViewDepthFromColumn( float2 uv, float deviceDepth, float4 invViewProjColumnW )
{
    const float2 ndcXy = uv * float2( 2.0f, -2.0f ) + float2( -1.0f, 1.0f );
    const float  w     = dot( float4( ndcXy, deviceDepth, 1.0f ), invViewProjColumnW );
    return 1.0f / max( abs( w ), 1e-6f );
}

static float Transform::computeViewDepthFromDepth( float2 uv, float deviceDepth )
{
    const float4 columnW = float4( g_InvViewProj[0].w, g_InvViewProj[1].w, g_InvViewProj[2].w, g_InvViewProj[3].w );
    return Transform::computeViewDepthFromColumn( uv, deviceDepth, columnW );
}

/**
 * @brief 깊이로 복원한 월드 위치를 지난 뷰-투영(g_PrevViewProj)으로 옮긴 화면 UV 입니다 — 카메라 움직임만의 재투영(하늘 · 속도 없는 픽셀).
 * @details 이 픽셀의 깊이는 지터를 실은 래스터에서 왔고 지난 뷰-투영에는 지터가 없다. 지터(g_TemporalJitter.xy)를 더해 "UV - 화면 속도" 와 같은 자리를 낸다
 *          (화면 속도는 이번 위치에서 지터를 뺀다 — material_shader_main.hlsli). 카메라가 서 있으면 이 UV 는 이 픽셀 그대로다.
 * @param outPreviousClipW 지난 클립 w — 0 이하면 지난 프레임에 카메라 뒤였다
 */
static float2 Transform::computeCameraPreviousUv( float2 uv, float deviceDepth, out float outPreviousClipW )
{
    const float3 worldPosition = Transform::computeWorldPositionFromDepth( uv, deviceDepth );
    const float4 previousClip  = mul( float4( worldPosition, 1.0f ), g_PrevViewProj );
    const float2 previousNdc   = previousClip.xy / max( abs( previousClip.w ), 1e-5f ) * sign( previousClip.w ) + g_TemporalJitter.xy;
    outPreviousClipW           = previousClip.w;
    return previousNdc * float2( 0.5f, -0.5f ) + 0.5f;
}

// ------------------------------------------------------------------------------
// 8) 인스턴스 읽기 — 인스턴스 슬롯을 실제 인스턴스 번호로 바꾸고(GPU 컬링의 가시 목록) 3 절의 버퍼에서 읽는다.
// ------------------------------------------------------------------------------
// GPU 컬링이 압축해 넣은 가시 인스턴스 번호 목록. 컬링이 꺼져 있거나 못 만들면 바인딩되지 않는다.
SW_DECLARE_STRUCTURED_BUFFER( uint, g_SwVisibleInstanceIDs, SW_SLOT_VISIBLE_INSTANCE_SRV );

/**
 * @brief 인스턴스 슬롯(전역 자리)을 **실제 인스턴스 번호**로 바꾼다.
 * @details GPU 컬링이 켜져 있으면 드로우가 그리는 것은 "배치의 n 번째 인스턴스"가 아니라 "배치에서
 *          살아남은 n 번째 인스턴스"다. 그 대응이 g_SwVisibleInstanceIDs 에 들어 있다.
 *          목록이 없으면(컬링 없음) 슬롯이 곧 인스턴스 번호다.
 */
static uint InstanceData::resolveEntry( uint instanceSlot )
{
    // 슬롯은 입력 어셈블러가 인스턴스 슬롯 스트림에서 준 전역 자리다(간접 인자의 startInstance + 인스턴스 서수).
    const uint slot = instanceSlot;
    if ( g_SwVisibleInstanceIDsIndex != kInvalidIndex && slot < g_SwVisibleSlotCount )
        return g_SwVisibleInstanceIDs[slot];
    return slot;
}

static uint InstanceData::resolveID( uint instanceSlot )
{
    return InstanceData::resolveEntry( instanceSlot ) & kVisibleEntryIDMask;
}

/**
 * @brief 이 드로우의 인스턴스 데이터 — 씬 메시는 전부 인스턴스 버퍼에서 읽는다(경로 하나).
 * @details 인스턴스 버퍼가 안 걸린 드로우(풀스크린·픽스처)나 범위 밖 인덱스는 단위 월드 행렬과 머티리얼 원소 0 으로 만든다.
 *          범위 검사는 백엔드마다 다른 OOB 결과(DX11/GL 0, Vulkan robustBufferAccess 0, DX12 루트 SRV 는 정의되지 않음)를
 *          하나로 맞추기 위한 것이다.
 */
static InstanceData InstanceData::load( uint instanceSlot )
{
    const uint   entry   = InstanceData::resolveEntry( instanceSlot );
    const uint   element = entry & kVisibleEntryIDMask;
    InstanceData instance; // 출구가 하나다 — 이른 반환이면 FXC 가 초기화되지 않은 값으로 본다(X4000)
    if ( g_SwInstancesIndex != kInvalidIndex && element < g_SwInstanceCount )
    {
        instance = g_SwInstances[element];
        // LOD 크로스페이드 중인 항목은 인스턴스의 등장 비율 대신 상보 디더 값을 받는다(8-1 절). 코드가 0 이면 그대로다.
        instance._appearance = Appearance::computeLODFadeAppearance( instance._appearance, entry >> kVisibleEntryFadeShift );
        // 그리는 배치는 LOD 그룹 머리 + 단계다 — 정점 풀 · 모프(스킨) 시작은 단계 배치 행이 든다. 단계가 0 이면 그대로다.
        instance._meshBatchIndex += ( entry >> kVisibleEntryLevelShift ) & kVisibleEntryLevelMask;
    }
    else
    {
        instance._world                = float4x4( 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 ); // 월드 행렬을 받는 그리기는 모두 인스턴스 버퍼로 읽는다
        instance._boundsCenter         = float3( 0, 0, 0 );
        instance._boundsRadius         = 0;
        instance._meshBatchIndex       = 0;
        instance._materialIndex        = 0;
        instance._cameraFade           = 0u;
        instance._spinSeed             = 0;
        instance._sprite._uvStart      = 0u;          // (0, 0)
        instance._sprite._uvEnd        = 0xFFFFFFFFu; // (1, 1) — 텍스처 전체
        instance._sprite._tint         = 0xFFFFFFFFu; // 흰색 불투명
        instance._sprite._pixelSnap    = 0.0f;        // 스냅 없음
        instance._vertexAnimationPhase = 0.0f;
        instance._highlight            = 0u;            // 강조 없음
        instance._appearance           = 1.0f;          // 다 보인다
        instance._skinSlot             = kInvalidIndex; // 스킨 결과 없음
        instance._customData0          = float4( 0.0f, 0.0f, 0.0f, 0.0f );
        instance._customData1          = float4( 0.0f, 0.0f, 0.0f, 0.0f );
        instance._motionKey            = uint2( 0u, 0u ); // 기록 없음
        instance._slotSerial           = 0u;
        instance._instanceFlags        = kInstanceFlagDefault;
    }
    return instance;
}

static float4x4 InstanceData::loadWorld( uint instanceSlot )
{
    return InstanceData::load( instanceSlot )._world;
}

// ------------------------------------------------------------------------------
// 8-2) 지난 월드 행렬 — 화면 속도(이번 UV - 지난 UV)의 지난 위치. 렌더 쪽 움직임 기록(C++ GPUInstanceMotionHistory)이 인스턴스 번호 순서로 채운다.
//      언리얼 GPUScene 의 PreviousLocalToWorld 와 같은 자리다. 기록이 없는 칸(생성 · 순간이동 · GPU 가 고쳐 쓰는 회전 · 인스턴스 배치 항목)은 모두 0 이라 이번 행렬로 읽는다.
// ------------------------------------------------------------------------------
struct InstancePrevWorld
{
    float4x4 _world;
};
SW_DECLARE_STRUCTURED_BUFFER( InstancePrevWorld, g_SwPrevInstanceWorlds, SW_SLOT_PREV_INSTANCE_WORLD_SRV );

/** @brief 인스턴스 슬롯의 지난 월드 행렬입니다. 버퍼가 없거나 범위 밖이거나 기록이 없는 칸(`_44` 가 0)이면 @p currentWorld 입니다. early-return 없이 값을 고른다. */
static float4x4 InstanceData::loadPreviousWorld( uint instanceSlot, float4x4 currentWorld )
{
    float4x4   previous = currentWorld;
    const uint element  = InstanceData::resolveID( instanceSlot );
    const bool bValid   = ( g_SwPrevInstanceWorldsIndex != kInvalidIndex ) && ( element < g_SwPrevInstanceWorldCount );
    if ( bValid )
    {
        const float4x4 stored = g_SwPrevInstanceWorlds[element]._world;
        previous              = ( stored[3][3] != 0.0f ) ? stored : currentWorld;
    }
    return previous;
}

// ------------------------------------------------------------------------------
// 8-1) 등장 디더 — 로드가 끝난 메시 · 텔레포트 · 사라지기가 한 프레임에 튀지 않고 서서히 나타나게 한다(언리얼 Dithered LOD Transition 과 같은 기법).
//
//      등장 중인 인스턴스(appearance < 1)만 디더 변형(`SW_APPEARANCE_DITHER`)으로 그린다 — 다 보이는 인스턴스는 그 변형이 아니라서 픽셀 버리기가 없고
//      조기 깊이 검사를 잃지 않는다(배치 키가 퍼뮤테이션 해시라 등장 중인 것만 따로 배치된다, GPUSceneBuilder). 문턱은 화면 픽셀의 4x4 Bayer 행렬이라
//      깊이 프리패스 · 그림자 · 기본 패스가 **같은 픽셀**을 버린다 — 프리패스가 쓴 깊이와 기본 패스가 남긴 픽셀이 어긋나 구멍이 나지 않는다.
//      TAA 가 꺼진 품질 단계에서도 그대로 디더다: 등장 시간이 짧고(MeshComponent `_appear`), 알파 페이드는 불투명 정렬 · 깊이 쓰기를 깨기 때문이다.
//      TAA 가 도는 뷰는 문턱을 프레임마다 옮긴다(g_TemporalJitter.z). 같은 픽셀이 프레임마다 남거나 버려져 누적이 반투명처럼 섞는다(언리얼 DitherTemporalAA).
//      한 프레임 안의 패스들은 같은 값을 읽으므로 프리패스 · 기본 패스가 같은 픽셀을 버리는 것과 LOD 상보 패턴은 그대로다. 그림자 패스는 옮기지 않는다(뷰 화면의 누적과 무관하다).
//
//      쓰는 셰이더: VS 출력 구조체에 `SW_APPEARANCE_VARYING`, VS 끝에 `SW_APPEARANCE_WRITE( output, Appearance::makeVarying( instance._appearance, instance._cameraFade ) )`, PS 의 출력을 다 만든 **뒤**(반환 직전)에
//      `SW_APPEARANCE_CLIP( input )`. Vulkan 1.2 타깃의 `clip` 은 OpKill 이라 버린 픽셀이 쿼드 이웃의 미분(ddx · Sample 의 밉)에서 빠진다 — 텍스처 읽기 앞에서
//      버리면 이웃의 밉이 틀린다. 1.3 의 demote(도움 호출로 남기기)를 요구하지 않으려고 순서로 막는다(constant::render::kVulkanRequiredMinor).
//      순서는 커밋 훅의 린트(Scripts/lint/rules/shaders/shaders.py)가 본다 — 버리기 뒤에 미분을 쓰는 읽기 · 호출이 있는 함수는 커밋되지 않는다.
//      변형이 아니면 셋 다 비어 바이트코드가 그대로다.
//
//      카메라 가림(C++ CameraOcclusionFader → MeshComponent::setCameraFade → InstanceData::_cameraFade)도 같은 변형 · 같은 문턱으로 버린다. 두 값이 같은 Bayer 문턱을
//      쓰므로 함께 걸려도 남는 픽셀은 둘 중 작은 비율이다(LOD 크로스페이드의 상보 패턴과 겹쳐도 두 단계의 합이 가림 비율이 된다). 가림은 카메라를 위한 것이라
//      그림자 패스(SW_PASS_SHADOW)에서는 버리지 않는다 — 흐린 벽의 그림자가 남는다. 구멍 방식은 뷰의 원(g_CameraOcclusionHole) 안에서만 버린다.
// ------------------------------------------------------------------------------

/** @brief 화면 픽셀 @p pixelPosition(SV_POSITION.xy)의 디더 문턱(0 ~ 1)입니다. 4x4 Bayer 행렬 — 16 단계가 화면에 고르게 흩어진다. */
static float Appearance::computeDitherThreshold( float2 pixelPosition )
{
    static const float arrBayer4x4[16] = { 0.0f, 8.0f, 2.0f, 10.0f, 12.0f, 4.0f, 14.0f, 6.0f, 3.0f, 11.0f, 1.0f, 9.0f, 15.0f, 7.0f, 13.0f, 5.0f };
    const uint2        cell            = uint2( pixelPosition ) & 3u;
    return ( arrBayer4x4[cell.y * 4u + cell.x] + 0.5f ) / 16.0f;
}

/**
 * @brief 등장 비율 @p appearance 보다 문턱이 높은 픽셀을 버린다(0 이면 모두, 1 이면 하나도 버리지 않는다).
 * @details **음수는 상보 패턴이다.** `[-1, 0)` 이면 문턱이 `appearance + 1` 보다 낮은 픽셀을 버린다 — 같은 값 p 에서 `appearance = p` 와 `appearance = p - 1` 은 겹치지도
 *          비지도 않고 화면을 나눈다. LOD 크로스페이드가 새 단계에 p, 옛 단계에 p - 1 을 준다(`Appearance::computeLODFadeAppearance`).
 */
static void Appearance::clipDither( float2 fade, float2 pixelPosition )
{
#if defined( SW_PASS_SHADOW )
    const float threshold = Appearance::computeDitherThreshold( pixelPosition );
#else
    const float threshold = frac( Appearance::computeDitherThreshold( pixelPosition ) + g_TemporalJitter.z ); // TAA 가 없으면 z 가 0 이라 고정 Bayer 다
#endif
    float kept = fade.x >= 0.0f ? fade.x - threshold : threshold - ( fade.x + 1.0f );
#if !defined( SW_PASS_SHADOW )
    const float removed = fade.y >= 0.0f ? fade.y : -fade.y * Appearance::computeHoleMask( pixelPosition );
    kept                = min( kept, ( 1.0f - removed ) - threshold );
#endif
    clip( kept );
}

/** @brief 정점 단계가 넘길 (등장 비율, 카메라 가림)입니다. 가림의 y 는 버리는 비율이고 구멍 방식이면 음수다(SW_INSTANCE_CAMERA_FADE_HOLE). */
static float2 Appearance::makeVarying( float appearance, uint cameraFade )
{
    const float removed = float( cameraFade & SW_INSTANCE_CAMERA_FADE_AMOUNT_MASK ) / float( SW_INSTANCE_CAMERA_FADE_AMOUNT_MASK );
    return float2( appearance, ( cameraFade & SW_INSTANCE_CAMERA_FADE_HOLE ) != 0u ? -removed : removed );
}

/**
 * @brief 화면 픽셀 @p pixelPosition 이 뷰의 구멍 원(g_CameraOcclusionHole — 중심 xy 는 뷰 사각형 UV, z 반지름 · w 가장자리 폭은 화면 높이 비율) 안이면 1 입니다.
 * @details 가장자리는 w 폭에서 1 에서 0 으로 내려간다. 반지름이 0 인 뷰(구멍을 걸지 않은 카메라 · 캡처)는 어디서나 0 이라 구멍 방식 메시를 버리지 않는다.
 */
static float Appearance::computeHoleMask( float2 pixelPosition )
{
    const float2 viewSize = max( g_ViewRectSize.xy, float2( 1.0f, 1.0f ) );
    const float2 offset   = ( pixelPosition / viewSize - g_CameraOcclusionHole.xy ) * float2( viewSize.x / viewSize.y, 1.0f );
    const float  distance = length( offset );
    const float  inner    = g_CameraOcclusionHole.z - g_CameraOcclusionHole.w;
    return g_CameraOcclusionHole.z > 0.0f ? 1.0f - smoothstep( inner, g_CameraOcclusionHole.z, distance ) : 0.0f;
}

/**
 * @brief 가시 목록 항목의 크로스페이드 코드(위쪽 5비트: 직전 단계 비트 | 진행 L = 1 ~ 15)를 이 인스턴스의 등장 비율로 바꿉니다. 코드 0 이면 인스턴스 값 그대로입니다.
 * @details 새 단계는 `L / 16`, 직전 단계는 `L / 16 - 1`(상보). 4x4 Bayer 문턱이 16 단계라 L 이 곧 남는 픽셀 수(16 칸 중)다.
 */
static float Appearance::computeLODFadeAppearance( float instanceAppearance, uint fadeCode )
{
    const float progress = float( fadeCode & 15u ) / 16.0f;
    const float faded    = ( fadeCode & 16u ) != 0u ? progress - 1.0f : progress;
    return fadeCode == 0u ? instanceAppearance : faded;
}

// 매크로로 남긴 이유: `SW_APPEARANCE_VARYING` 은 구조체 **필드 선언**이라 함수가 될 수 없고, 나머지 둘은 그 필드가 있을 때만 존재하는 구조체 멤버를 읽는다(퍼뮤테이션이 필드 유무를 가른다).
#if defined( SW_APPEARANCE_DITHER )
    #define SW_APPEARANCE_VARYING                nointerpolation float2 _appearance : TEXCOORD15;
    #define SW_APPEARANCE_WRITE( output, value ) ( output )._appearance = ( value ); // value 는 Appearance::makeVarying 의 값 — 변형이 아니면 식째 사라진다
    #define SW_APPEARANCE_CLIP( input )          Appearance::clipDither( ( input )._appearance, ( input )._position.xy );
#else
    #define SW_APPEARANCE_VARYING
    #define SW_APPEARANCE_WRITE( output, value )
    #define SW_APPEARANCE_CLIP( input )
#endif

// ------------------------------------------------------------------------------
// 9) 머티리얼 데이터 — 셰이더가 구조체를 선언하면 엔진이 그 타입의 머티리얼들을 StructuredBuffer 원소로 쌓는다.
//      SW_MATERIAL_BEGIN { float4 _color; uint _albedoMap; } SW_MATERIAL_END
//      ... SW_MATERIAL( instance._materialIndex )._color
//      리플렉션 이름 g_SwMaterials(t5) ↔ 레지스트리 "SwMaterials" (배치마다 그 셰이더 타입의 버퍼를 등록한다).
//      원소 레이아웃은 네 백엔드가 같다 — SPIR-V 도 DX 패킹(-fvk-use-dx-layout, ShaderCompiler.cpp)으로 쿠킹한다.
//      인덱스는 g_SwMaterialCount 로 클램프한다 — 잘못된 인덱스가 백엔드마다 다른 OOB 결과를 내지 않도록.
//      **텍스처 인덱스 필드는 스칼라 uint 다.** 어느 칸이 텍스처인지는 `.material` 의 type 선언(Texture2D 등)이 정한다. 리플렉션은 그 칸도
//      그냥 uint 라 이름 · 형식으로 짐작하지 않는다(Material::matchPropertiesToSchema 가 선언과 칸을 대조한다). 머티리얼 버퍼가 없는 배치는
//      그리지 않는다(FrameRecorder::registerMaterialBuffer). 대신 원소로 그리면 텍스처 칸의 0 이 Vulkan 의 첫 실제 텍스처 · DX11 · GL 의 서수 0 이 된다.
//      **머티리얼은 픽셀 단계에서만 읽는다.** 정점 · 픽셀 두 단계가 g_SwMaterials 를 함께 읽으면 GL(ARB_gl_spirv) 드라이버가 구조 버퍼의
//      이름 없는 멤버를 단계마다 다른 SPIR-V id 로 이름 짓고("_struct14_member0" · "_struct19_member0") 링크를 거절한다 — 그 배치는 패스
//      셰이더로 물러나 그려진다. 정점에서 필요한 값(sprite_2d 의 uvRect)은 픽셀에서 적용한다(아핀이면 결과가 같다).
//      GL 에서 확인하던 GPU 테스트(옛 RenderPassGPUTest.SpriteDrawsWithTheSpriteShader)는 3f70e665f3 에서 지워져 지금은 없다.
// ------------------------------------------------------------------------------
static uint MaterialBuffer::clampIndex( uint index )
{
    const uint materialCount = MaterialBuffer::getDrawCount();
    return ( materialCount == 0 ) ? 0 : min( index, materialCount - 1 );
}
// 원소 크기는 16 바이트의 배수, 3 · 4 성분 벡터는 16 바이트 경계에서 시작해야 한다(DX 의 촘촘한 배치 = GL std430 — ShaderBindingValidator 가 막는다).
// 모자라면 끝에 `SW_MATERIAL_PADDING( 0 );` 처럼 번호를 붙여 채움 칸을 둔다. 이름 앞말은 엔진이 주고(shaderslot::kMaterialPaddingFieldPrefix) 머티리얼은 같은 값으로
// 채움 칸을 가린다(shaderslot::ShaderFieldNameUtil::isMaterialPaddingField). 손으로 이름을 지어 적지 않는다.
#if !defined( SW_MATERIAL_PADDING_FIELD )
    #error "SW_MATERIAL_PADDING_FIELD 가 없다 - ShaderCompiler::appendEngineDefines 가 shaderslot::kMaterialPaddingFieldPrefix 로 넣는다"
#endif
#define SW_MATERIAL_PADDING( index ) uint SW_CAT( SW_MATERIAL_PADDING_FIELD, index )
#define SW_MATERIAL_BEGIN            struct MaterialData
#define SW_MATERIAL_END \
    ;                   \
    SW_DECLARE_STRUCTURED_BUFFER( MaterialData, g_SwMaterials, SW_SLOT_MATERIAL_BUFFER );
// 매크로로 남긴 이유: `MaterialData` 는 셰이더마다 선언이 다른 구조체라 함수의 반환형을 적을 수 없다(HLSL 에 템플릿이 없다). 원소 참조를 그대로 돌려주는 자리가 매크로뿐이다.
#define SW_MATERIAL( index ) g_SwMaterials[MaterialBuffer::clampIndex( index )]

#include "binding/binding_output.hlsli"  // 12 절
#include "binding/binding_texture.hlsli" // 10 · 11 절

#endif // SW_ENGINE_BINDING_HLSLI
