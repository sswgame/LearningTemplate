/**
 * @file GPULight.h
 * @brief 라이트 하나를 셰이더 레이아웃 그대로 묶은 80바이트입니다(`lighting.hlsli` 의 `LightData`).
 * @details 라이트 컴포넌트(Object 층)가 자기 슬롯을 직접 채우고(`LightComponent::writeGPULight`), 렌더러가 모아 구조 버퍼로 업로드합니다
 *          (`GPULightBuffer`). 컴포넌트 층이 렌더러를 include 할 수 없어 이 구조체만 렌더러 아래의 계약 폴더에 둡니다.
 */
#pragma once
#include "Core/Container/EnumArray.h"
#include "Core/Foundation/EnumUtil.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Graphics/Lighting/LightKind.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"

#include "shading_model_ids.hlsli"

namespace sw
{
    static_assert( static_cast<uint32>( LightKind::Directional ) == shaderslot::kLightTypeDirectional && static_cast<uint32>( LightKind::Point ) == shaderslot::kLightTypePoint &&
                       static_cast<uint32>( LightKind::Spot ) == shaderslot::kLightTypeSpot && static_cast<uint32>( LightKind::Point2D ) == shaderslot::kLightTypePoint2D &&
                       static_cast<uint32>( LightKind::Global2D ) == shaderslot::kLightTypeGlobal2D && static_cast<uint32>( LightKind::Freeform2D ) == shaderslot::kLightTypeFreeform2D &&
                       static_cast<uint32>( LightKind::Rect ) == shaderslot::kLightTypeRect && static_cast<uint32>( LightKind::Count ) == shaderslot::kLightTypeCount,
                   "LightKind 는 셰이더의 빛 종류 값(binding_slots.hlsli SW_LIGHT_TYPE_*)과 같아야 한다" );

    /**
     * @brief 빛 종류가 받는 처리 하나입니다. 종류마다 어느 처리를 받는지는 `LightKindTable` 한 곳이 정하고, 빛을 종류로 거르는 곳(C++ · 셰이더)은 모두 그 표를 읽는다.
     * @details 셰이더는 처리마다 종류 비트 마스크 `SW_LIGHT_KIND_<처리>_MASK` 를 받는다(`ShaderCompiler::appendEngineDefines`, 셰이더 쪽은 light_data.hlsli LightKindMask).
     *          예전에는 거르는 곳마다 "점광 · 스폿" 을 손으로 적어(`<= SPOT` 등) 새 종류(면광원)가 조용히 빠졌다.
     */
    enum class LightAbility : uint8
    {
        Lit,           ///< PBR 조명 고리(lighting.hlsli SurfaceBRDF::shadeLights — 포워드 · 디퍼드 · 셰이딩 모델)가 셰이딩한다
        Punctual,      ///< 한 방향 · 감쇠 하나로 줄여 받는다(LightData::computeIncidence — 툰 toon.hlsl · 머리카락 hair_shading.hlsli · PBR 의 점 빛)
        ProbeBake,     ///< 에디터 라이트 프로브 베이크가 직접광으로 넣는다(LightProbeBakeInput::computeLightIncidence)
        RealtimeProbe, ///< 실시간 프로브 갱신이 광선이 닿은 면의 직접광으로 넣는다(RealtimeProbeUpdater · probe_update.hlsl)
        VolumetricFog, ///< 볼륨 안개가 빛 목록에서 산란을 받는다(volumetric_fog.hlsl). 방향광은 해 칸(g_FogParams)으로 따로 받아 여기 없다
        LocalShadow,   ///< 점광 · 스폿 그림자 아틀라스의 칸을 받을 수 있다(FrameShadowData::populateLocalShadows). 방향광은 캐스케이드로 따로다
        ContactShadow, ///< 접촉 그림자 채널을 받을 수 있다(FrameShadowData::populateContactShadows · LightData::computeShadow)
        LensFlare,     ///< 렌즈 플레어를 그린다(RenderPacketSceneCollector::collectLensFlares)
        AreaLTC,       ///< 면광원 LTC 표 자리를 `_params.w` 에 받는다(collectSceneLights · LightProbeElementBuilder::appendLTCTable). 점광 · 스폿은 그 칸이 그림자 타일 번호다
        Extension,     ///< 빛 확장 원소(`GPULightExtension` — 조명 채널 · 쿠키 · IES)를 받는다. 머리 원소의 `_extra.w` 가 그 원소 번호다(collectSceneLights · GPULightBuffer::cullLightsToLimit)
        LightProfile,  ///< IES 광도 표를 받는다(collectSceneLights · LightData::computeRadiance). 언리얼도 IES 는 점광 · 스폿 · 면광원만 받는다. 면광원은 LTC 적분에 곱할 자리가 아직 없어 뺀다
        Count,
    };

    /**
     * @struct LightKindTable
     * @brief 빛 종류마다 받는 처리(`LightAbility`)의 표입니다. 줄은 `LightKind` 순서이고 줄 수가 종류 수와 다르면 컴파일이 멈춘다(`makeEnumTable`).
     * @details 면광원은 지금 PBR 조명 고리(와 그 LTC 표)만 받는다 — 그림자 · 베이크 · 안개 · 툰 · 렌즈 플레어는 구현이 없어 비트가 없다(RectLightComponent.h 의 언리얼 대비 범위).
     *          2D 빛은 빛 받는 스프라이트(lighting_2d.hlsli)만 읽어 3D 처리가 하나도 없다.
     */
    struct LightKindTable
    {
        /** @brief 처리 @p ability 의 비트입니다. */
        static constexpr uint32 bit( LightAbility ability ) { return EnumUtil::bit<uint32>( ability ); }

        /** @brief 종류마다의 처리 비트입니다. 정의는 이 구조체 뒤다 — 클래스 안 초기화는 아직 정의되지 않은 `bit` 를 상수식으로 부를 수 없다. */
        static const EnumArray<LightKind, uint32> kArrAbilityBits;

        /** @brief 셰이더가 처리마다 받는 종류 마스크 매크로 이름입니다(`ShaderCompiler::appendEngineDefines`). */
        static constexpr EnumArray<LightAbility, const utf8*> kArrMaskMacroName = makeKeyedEnumTable<LightAbility, const utf8*>( {
            {          LightAbility::Lit,            "SW_LIGHT_KIND_LIT_MASK"},
            {     LightAbility::Punctual,       "SW_LIGHT_KIND_PUNCTUAL_MASK"},
            {    LightAbility::ProbeBake,     "SW_LIGHT_KIND_PROBE_BAKE_MASK"},
            {LightAbility::RealtimeProbe, "SW_LIGHT_KIND_REALTIME_PROBE_MASK"},
            {LightAbility::VolumetricFog, "SW_LIGHT_KIND_VOLUMETRIC_FOG_MASK"},
            {  LightAbility::LocalShadow,   "SW_LIGHT_KIND_LOCAL_SHADOW_MASK"},
            {LightAbility::ContactShadow, "SW_LIGHT_KIND_CONTACT_SHADOW_MASK"},
            {    LightAbility::LensFlare,     "SW_LIGHT_KIND_LENS_FLARE_MASK"},
            {      LightAbility::AreaLTC,       "SW_LIGHT_KIND_AREA_LTC_MASK"},
            {    LightAbility::Extension,      "SW_LIGHT_KIND_EXTENSION_MASK"},
            { LightAbility::LightProfile,  "SW_LIGHT_KIND_LIGHT_PROFILE_MASK"},
        } );

        /** @brief 종류 @p kind 가 처리 @p ability 를 받으면 true 입니다. */
        static constexpr bool hasAbility( LightKind kind, LightAbility ability ) { return ( kArrAbilityBits[kind] & bit( ability ) ) != 0u; }
        /**
         * @brief GPU 원소의 종류 값 @p lightType(`GPULight::_directionType.w`)이 처리 @p ability 를 받으면 true 입니다.
         * @details 빛 종류가 아닌 원소(2D 그림자 토막 · 프로브 · 자유 모양의 변 — `kLightTypeCount` 밖)는 어느 처리도 받지 않는다.
         */
        static constexpr bool hasAbility( uint32 lightType, LightAbility ability )
        {
            return lightType < shaderslot::kLightTypeCount && hasAbility( static_cast<LightKind>( lightType ), ability );
        }
        /** @brief 처리 @p ability 를 받는 종류의 비트(1 << 종류)입니다 — 셰이더의 `SW_LIGHT_KIND_<처리>_MASK` 값이다. */
        static constexpr uint32 computeTypeMask( LightAbility ability )
        {
            uint32 mask = 0u;
            for ( const LightKind kind : EnumRange<LightKind>{} )
            {
                if ( hasAbility( kind, ability ) )
                    mask |= EnumUtil::bit<uint32>( kind );
            }
            return mask;
        }
    };

    inline constexpr EnumArray<LightKind, uint32> LightKindTable::kArrAbilityBits = makeKeyedEnumTable<LightKind, uint32>( {
        {LightKind::Directional,                                                                                                         /* Directional */ bit( LightAbility::Lit ) | bit( LightAbility::Punctual ) | bit( LightAbility::ProbeBake ) | bit( LightAbility::RealtimeProbe ) | bit( LightAbility::ContactShadow ) |
                                                                                                         bit( LightAbility::LensFlare ) | bit( LightAbility::Extension )                                     },
        {      LightKind::Point,                                                                                                                                             /* Point */ bit( LightAbility::Lit ) | bit( LightAbility::Punctual ) | bit( LightAbility::ProbeBake ) | bit( LightAbility::RealtimeProbe ) | bit( LightAbility::VolumetricFog ) |
                                                                                                                                             bit( LightAbility::LocalShadow ) | bit( LightAbility::ContactShadow ) | bit( LightAbility::LensFlare ) | bit( LightAbility::Extension ) |
                                                                                                                                             bit( LightAbility::LightProfile )                               },
        {       LightKind::Spot,                                                                                                                                              /* Spot */ bit( LightAbility::Lit ) | bit( LightAbility::Punctual ) | bit( LightAbility::ProbeBake ) | bit( LightAbility::RealtimeProbe ) | bit( LightAbility::VolumetricFog ) |
                                                                                                                                              bit( LightAbility::LocalShadow ) | bit( LightAbility::ContactShadow ) | bit( LightAbility::LensFlare ) | bit( LightAbility::Extension ) |
                                                                                                                                              bit( LightAbility::LightProfile )                              },
        {    LightKind::Point2D,                                                                                                                                                                                             /* Point2D */ 0u},
        {   LightKind::Global2D,                                                                                                                                                                                            /* Global2D */ 0u},
        { LightKind::Freeform2D,                                                                                                                                                                                          /* Freeform2D */ 0u},
        {       LightKind::Rect, /* Rect — 조명 고리와 그 LTC 표, 확장 원소. 그림자 · 베이크 · 안개 · 점 근사(툰 · 머리카락) · 플레어는 아직 없다 */ bit( LightAbility::Lit ) | bit( LightAbility::AreaLTC ) | bit( LightAbility::Extension )},
    } );

    /**
     * @struct GPULight
     * @brief 라이트 하나입니다. 셰이더의 `LightData`(lighting.hlsli)와 레이아웃이 같아야 합니다.
     * @details `float4` 다섯입니다. 원소를 `float3` 과 섞으면 std430 은 vec4 를 16 바이트 경계에
     *          맞추는 반면 DX · Vulkan 은 DXC 가 명시 오프셋을 적어 넘어가, OpenGL 에서만 값이
     *          어긋납니다. 증상이 "빛 하나가 조용히 엉뚱한 위치에 있다"라 찾기 어렵습니다.
     *          `float4` 는 그 자체가 16 바이트 정렬 단위라 이 함정이 없습니다.
     */
    struct GPULight
    {
        float4 _positionRadius{}; ///< xyz 월드 위치, w 반경 (점광과 스폿광. 방향광은 0)
        float4 _colorIntensity{}; ///< rgb 빛 색, a 세기
        float4 _directionType{};  ///< xyz 빛이 나아가는 방향(방향광과 스폿광), w 타입 (shaderslot::kLightType*)
        float4 _params{};         ///< x 그림자 플래그(그림자 아틀라스 슬롯을 받은 빛이면 1), y 스폿 바깥 원뿔 cos, z 스폿 안쪽 원뿔 cos, w 점광과 스폿의 첫 그림자 타일 원소(빛 수 기준 상대 번호)
        /**
         * @brief 종류마다의 덧칸입니다. 3D 빛은 0 입니다.
         * @details 2D 빛(점 · 자유 모양)은 x 그림자 원천 반경(m, 0 이면 딱딱한 그림자), y 섞는 방식(`shaderslot::kLight2DBlend*`), z 자유 모양의 변 수(바로 뒤 원소 수), w 쿠키 아틀라스 칸입니다.
         *          3D 빛(방향광 · 점광 · 스폿)은 x 원천 크기(PCSS), y 접촉 그림자 길이(m, 0 = 끔), z 접촉 그림자 채널 + 1(0 = 채널 없음, `FrameShadowData::populateContactShadows`)입니다(`LightShadowSettings`).
         *          확장 원소를 받는 종류(`LightAbility::Extension` — 3D 빛 넷)는 w 가 확장 원소의 번호입니다(0 = 없음, `GPULightExtension`). 면광원의 xyz 는 너비 축 × 반 너비입니다.
         *          프로브 볼륨은 x 가시성 모먼트 묶음의 첫 원소, y 모먼트가 있으면 1(실시간 볼륨만 — `LightProbeElementBuilder::appendRealtimeVolume`, binding_slots.hlsli 8 절)입니다.
         *          셰이더는 구조 버퍼의 멤버를 따로 읽으므로 이 칸을 읽지 않는 3D 조명 루프에는 대역폭이 들지 않는다.
         */
        float4 _extra{};
    };

    // 셰이더 쪽 stride 는 쿠킹 리플렉션이 같은 상수와 견준다(ShaderBindingValidatorIssue).
    static_assert( sizeof( GPULight ) == shaderslot::kLightDataBytes, "GPULight 는 셰이더 LightData(light_data.hlsli) 와 같은 크기여야 한다(binding_slots.hlsli 13 절)" );

    /**
     * @struct GPULightExtension
     * @brief 3D 빛 하나의 확장 원소(빛별 옵션)입니다. 옵션을 쓴 빛 원소 바로 뒤에 `kLightTypeExtension` 원소로 붙고, 빛 원소의 `_extra.w` 가 그 번호입니다(binding_slots.hlsli 8 절).
     * @details 빛 원소의 칸 뜻을 종류마다 갈라 쓰면 새 옵션이 들어갈 자리가 없다. 옵션은 모두 이 원소에 두고 칸 배치는 `makeElement` 한 곳이 정한다(셰이더 쪽은 lighting.hlsli LightExtension::load).
     *          옵션이 모두 기본값이면(`isDefault`) 원소를 붙이지 않는다. 빛 원소 80 바이트는 그대로라 옵션 없는 빛의 대역폭이 늘지 않는다.
     *          번호가 목록 자리라서 목록을 줄여 당기는 곳(`GPULightBuffer::cullLightsToLimit`)은 `linkHead` 로 다시 적는다.
     */
    struct GPULightExtension
    {
        /**
         * 조명 채널은 `kLightingChannelCount` 개다. 디퍼드 G버퍼가 받는 쪽 비트를 이만큼만 싣고(shading_model_ids.hlsli SW_LIGHTING_CHANNEL_COUNT), 인스턴스 플래그의 4..7 비트가 같은 수다.
         * 빛이 이 밖의 비트를 가지면 아무것도 비추지 못하므로 빛 쪽이 설정 · 로드에서 거절한다(`LightComponent::setLightingChannels`).
         */
        static constexpr uint32 kLightingChannelCount   = SW_LIGHTING_CHANNEL_COUNT;
        static constexpr uint32 kLightingChannelAllMask = ( 1u << kLightingChannelCount ) - 1u;
        static_assert( kLightingChannelAllMask == shaderslot::kLightingChannelAllMask && SW_INSTANCE_CHANNEL_SHIFT + kLightingChannelCount == SW_INSTANCE_LAYER_SHIFT,
                       "SW_LIGHTING_CHANNEL_ALL_MASK and the instance channel bits (binding_slots.hlsli) must hold SW_LIGHTING_CHANNEL_COUNT channels below the render layers" );

        uint32 _lightingChannels{ shaderslot::kLightingChannelDefaultMask }; ///< 조명 채널 비트(받는 쪽 채널과 겹치면 비춘다). `kLightingChannelAllMask` 안이다
        int32  _profileBase{ shaderslot::kLightNoProfile };                  ///< IES 프로필 표의 첫 원소(프로브 버퍼 t13). `kLightNoProfile` 이면 프로필이 없다
        float3 _forwardAxis{ 0.0f, 0.0f, 1.0f };                             ///< 빛의 로컬 +Z(월드) — 점광 쿠키의 방향 틀 · IES 수직각 0°
        float3 _cookieAxis{ 1.0f, 0.0f, 0.0f };                              ///< 빛의 로컬 +X(월드, 빛 축과 직각인 단위 벡터) — 쿠키 +U · IES 수평각 0°
        uint8  _bCookie{ SW_FALSE };                                         ///< 쿠키 텍스처가 있다 — 칸은 쿠키 아틀라스가 원소의 `_extra.w` 에 적는다

        /** @brief 옵션이 모두 기본값이면 true 입니다. 그 빛에는 원소를 붙이지 않는다. */
        bool isDefault() const { return _lightingChannels == shaderslot::kLightingChannelDefaultMask && _profileBase < 0 && _bCookie == SW_FALSE; }

        /** @brief GPU 원소로 씁니다. 쿠키 칸은 비어 있고(`kLightNoCookieCell`) 쿠키 아틀라스가 채운다. */
        GPULight makeElement() const
        {
            GPULight element{};
            element._positionRadius = float4{ static_cast<float32>( _lightingChannels & kLightingChannelAllMask ), static_cast<float32>( _profileBase ), 0.0f, 0.0f };
            element._colorIntensity = float4{ _forwardAxis._x, _forwardAxis._y, _forwardAxis._z, 0.0f };
            element._directionType  = float4{ _cookieAxis._x, _cookieAxis._y, _cookieAxis._z, static_cast<float32>( shaderslot::kLightTypeExtension ) };
            element._extra          = float4{ 0.0f, 0.0f, 0.0f, static_cast<float32>( shaderslot::kLightNoCookieCell ) };
            return element;
        }

        /** @brief 빛 원소 @p inoutHead 가 목록 자리 @p extensionIndex 의 확장 원소를 가리키게 합니다(`_extra.w`). 확장은 늘 빛 원소 바로 뒤라 0 이 될 수 없다. */
        static void linkHead( GPULight& inoutHead, uint32 extensionIndex ) { inoutHead._extra._w = static_cast<float32>( extensionIndex ); }
        /** @brief 빛 원소 @p head 가 확장 원소를 가리키면 true 입니다. 확장을 받지 않는 종류(2D 빛 — `_extra.w` 가 쿠키 칸)는 false 다. */
        static bool hasLink( const GPULight& head )
        {
            const uint32 lightType = static_cast<uint32>( head._directionType._w + 0.5f );
            return LightKindTable::hasAbility( lightType, LightAbility::Extension ) && head._extra._w > 0.5f;
        }
    };
} // namespace sw
