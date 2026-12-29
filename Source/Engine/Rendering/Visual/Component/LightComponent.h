/**
 * @file LightComponent.h
 * @brief 빛 종류들의 공통 기반입니다. 색 · 세기 · 위치 · 방향 규약 · 레지스트리 등록을 한 곳에 둡니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Color.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Rendering/Graphics/Lighting/LightType.h"
#include "Engine/World/Object/Component/SceneComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct GPULight;
    struct GPULightExtension;
    struct IESProfile;
    struct LensFlareAsset;
    struct LightShadowSettings;

    /**
     * @class LightComponent
     * @brief 빛 하나의 공통 부분입니다. 종류(방향광 · 점광 · 스포트 · 면광원)는 파생이 정하고, 레지스트리와 수집이 그 종류로 나눕니다.
     * @details 언리얼 `ULightComponent` 의 자리입니다. 색 · 세기의 세터 · 등록과 해제 · 위치 · 방향 함수는 여기 하나입니다. 새 종류는 파생
     *          하나(GPU 원소의 자기 칸은 `writeGPULightTypeProperties` 재정의) + 셰이더 분기 하나 + 처리 표(`LightTypeTable`) 한 줄입니다. 수집(`GPULightBuffer::collectSceneLights`)은 종류를 모릅니다.
     *
     *          방향 규약. 3D 빛은 로컬 앞(+Z)을 비추고(`getLightDirection`), 2D 빛은 로컬 +X 를 쓴다(`computeLightDirection`). 월드 회전(부모 포함)이
     *          로컬 방향을 돌리고, 회전이 없는 루트 빛은 로컬 방향을 그대로 씁니다. 주의: "로컬 회전이 0 이면 기본 방향, 아니면 전방(+Z)" 처럼 갈라 두면
     *          부모의 회전을 무시하고, 회전이 임계값을 넘는 순간 방향이 기본 방향에서 +Z 로 튄다.
     *
     *          `REFLECT( Abstract )` 라 만들 수 없고 컴포넌트 팩토리도 없습니다. 색 · 세기 PROPERTY(`_color` · `_intensity`)는 저장된 씬 ·
     *          바이너리 · 기본값이 이름으로 묶입니다.
     */
    REFLECT( Abstract, Category = "Rendering 3D", DisplayName = "Light", Tooltip = "Common part of every light type", Meta = "Icon=LightPoint, IconColor=Light, Billboard" )
    class SW_API LightComponent : public SceneComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( LightComponent );

        /** @brief 조명 채널 기본값(채널 0)입니다. 셰이더 `shaderslot::kLightingChannelDefaultMask` 와 같다(.cpp 의 static_assert — 이 헤더를 읽는 GameFramework 가드가 슬롯 헤더를 막는다). */
        static constexpr uint32 kLightingChannelDefaultMask = 0x1u;
        /**
         * @brief 반경을 가진 빛(점광 · 스폿 · 면광원)의 반경 하한(m)입니다. 0 은 셰이더 감쇠가 0 으로 나누는 자리다.
         * @details 셰이더의 나눗셈 하한(`kLightFalloffEpsilon`, 1e-4)과 다른 편집 하한이다. 반경 칸은 기즈모 Meta · 기본값 · 툴팁이 종류마다 달라 파생에 있고,
         *          그림자 바탕(`ShadowCastingLightComponent`)과 묶음이 엇갈려(방향광 · 점광 · 스폿 대 점광 · 스폿 · 면광원) 다중 상속 없이는 바탕 하나로 모을 수 없어 하한만 여기 둔다.
         */
        static constexpr float32 kMinRadius = 0.01f;

        /** @brief 기본 소멸자입니다. */
        ~LightComponent() override = default;

        /** @brief 빛 종류입니다(GPU 칸 상수 `shaderslot::kLightType*` 와 같은 값). */
        LightType getLightType() const { return static_cast<LightType>( _lightType ); }
        /** @brief 컴포넌트 레지스트리에서 @p type 의 빛이 든 칸 번호입니다(`ComponentRegistry::getAll<LightComponent>( 칸 )`). */
        static constexpr uint32 getRegistryIndex( LightType type ) { return static_cast<uint32>( type ); }

        /**
         * @brief 셰이더 · 렌더 설정이 받는 선형 빛 색입니다. 적은 색(`_color`, sRGB)을 풀고, 색온도를 켰으면 그 색(`Color::fromTemperature`)을 곱해 돌려준다.
         * @details 적은 sRGB 값을 그대로 내는 게터는 두지 않는다. 렌더 쪽이 풀지 않은 값을 받아 장면이 바래는 결함을 이름으로 막는다(유니티 `Light.color` 의 선형 변환 자리).
         *          색온도는 언리얼 `bUseTemperature` · 유니티 `useColorTemperature` 처럼 적은 색에 곱한다. GPU 원소 · 렌즈 플레어 · 베이크가 모두 이 값을 읽어 칸을 따로 두지 않는다.
         */
        float3 getLinearColor() const;
        /** @brief 빛 색을 sRGB 로 설정합니다(인스펙터에 적는 값과 같은 공간). */
        void setColor( const SRGBColor& color );
        /** @brief 색온도(K)를 정합니다. 1000 ~ 15000 으로 자른다. 켜기는 `setUseTemperature` 다. */
        void setTemperature( float32 kelvin );
        /** @brief 색온도를 빛 색에 곱할지 정합니다. */
        void setUseTemperature( bool bUseTemperature );

        /** @brief 지금 빛 세기입니다 — 적은 세기에 배율(`setIntensityScale`)을 곱한 것이라 그리기와 빛을 재는 쪽이 같은 값을 봅니다. */
        FUNCTION( Watch = "Light.Intensity", Tooltip = "Current intensity of the target's light (authored intensity x weather scale)" )
        float32 getIntensity() const { return _intensity * _intensityScale; }
        /** @brief 빛 세기를 설정합니다. 음수는 0 으로 자릅니다. */
        void setIntensity( float32 intensity );
        /** @brief 적은 세기에 곱할 배율입니다(날씨 — 흐리면 해가 어둡다). 저장하지 않고, 시간대 · 깜빡임이 쓰는 `setIntensity` 와 섞이지 않습니다. 음수는 0 으로 자릅니다. */
        void setIntensityScale( float32 scale );

        /**
         * @brief 3D 빛(방향광 · 스폿)이 나아갈 방향(부모 공간)으로 로컬 회전을 정합니다. 롤은 0 입니다.
         * @details 3D 빛은 로컬 앞(+Z)을 비춘다 — 카메라와 같은 규약이라 회전이 곧 방향이다(유니티 `transform.forward = dir`, 언리얼 라이트의 앞 축).
         *          예전 규약(기울어진 기본 방향에 회전을 곱함)은 피치 1.5 를 준 해가 위를 향하는 함정이었다.
         */
        void setLocalLightDirection( const float3& localDirection );

        /** @brief 이 빛의 월드 위치입니다. */
        float3 getLightPosition() const;
        /**
         * @brief 3D 빛이 나아가는 방향(정규화)입니다. 로컬 앞(+Z)을 월드 회전으로 돌린 것이다(카메라와 같은 규약, 언리얼 `ULightComponent::GetDirection`).
         * @details 방향광 · 스폿은 비추는 방향, 면광원은 빛이 나가는 면의 노멀, 점광은 쿠키 · IES 의 앞 축이다.
         */
        float3 getLightDirection() const;

        /**
         * @brief 이 빛 하나를 GPU 원소로 씁니다. 공통 칸(색 · 세기 · 종류)은 여기서, 종류마다 다른 칸은 파생의 `writeGPULightTypeProperties` 가 채웁니다. 그림자 모양 값이 있는 종류는 그 뒤에 덧칸(`_extra.xy`)을 싣습니다(`findShadowSettings`).
         * @details 그림자 플래그(`_params.x`)는 쓰지 않습니다 — 그림자 맵의 빛은 씬이 하나 고르므로(`DirectionalLightComponent::findShadowCasting`)
         *          모으는 쪽이 켭니다. @p outLight 의 다른 칸은 모두 덮어씁니다.
         */
        void writeGPULight( GPULight& outLight ) const;
        /**
         * @brief 이 빛 원소 바로 뒤에 붙는 원소를 씁니다(자유 모양 2D 빛의 변). 기본은 없습니다.
         * @details 셰이더는 빛 원소의 개수 칸(자유 모양은 `_extra.z`)만큼 뒤 원소를 읽는다 — 모으는 쪽(`GPULightBuffer::collectSceneLights`)이 `writeGPULight` 바로 다음에 부른다.
         */
        virtual void appendGPUTrailingElements( vector<GPULight>& /*inoutListLight*/ ) const {}
        /**
         * @brief 이 빛의 확장 원소(조명 채널 · 쿠키 · 빛 축)를 @p outExtension 에 씁니다.
         * @details 확장을 받는 종류(`LightFeatureFlags::Extension`, 3D 빛)만 모으는 쪽(`GPULightBuffer::collectSceneLights`)이 부른다. IES 프로필 자리는 프로브 버퍼를 쥔 모으는 쪽이 채우고,
         *          원소를 붙일지는 그 뒤에 `GPULightExtension::isDefault` 로 정한다. 빛 축은 쿠키나 IES 프로필이 있을 때만 계산한다.
         */
        void writeGPULightExtension( GPULightExtension& outExtension ) const;
        /**
         * @brief IES 광도 파일(`IESProfile`, `*.ies`)의 경로입니다. 비면 프로필이 없습니다. 받는 종류는 처리 표(`LightFeatureFlags::LightProfile` — 점광 · 스폿)가 정한다.
         * @details 언리얼 `ULightComponent::IESTexture` 자리다. 수집이 경로로 읽어 구운 표를 프로브 버퍼에 붙인다(`LightProbeElementBuilder::appendLightProfile`). 수직각 0° 가 빛의 로컬 +Z, 수평각 0° 가 로컬 +X 다.
         *          쿠키(`getCookieTexturePath`)와 같이 넣을 때 만든 열쇠를 돌려준다 — 수집이 빛마다 프레임마다 경로 글을 견주지 않는다.
         */
        const hashed_string& getIESProfilePath() const { return _iesProfile.getKey(); }
        /** @brief IES 프로필 경로를 정합니다. 빈 경로는 프로필을 끈다. */
        void setIESProfilePath( string_view path );
        /**
         * @brief 빛 텍스처(쿠키)의 텍스처 경로입니다. 비면 쿠키가 없습니다.
         * @details 렌더러가 프레임마다 모아(`GPULightBuffer::collectSceneLights` 의 쿠키 목록) 쿠키 아틀라스(`LightCookieAtlas`)의 칸에 그리고, 칸 번호를 원소의 `_extra.w` 에 적는다.
         *          2D 빛은 빛 원소 자신, 3D 빛은 확장 원소(`GPULightExtension`)에 적는다.
         */
        virtual hashed_string getCookieTexturePath() const { return {}; }
        /**
         * @brief 조명 채널 비트입니다. 그릴 것의 조명 채널(`PrimitiveRenderFlags::_lightingChannels`)과 겹치는 물체만 비추고, 그 물체만 그림자를 드리운다. 3D 빛만 읽는다.
         * @details 언리얼 Lighting Channels · 유니티 HDRP Light Layers 와 같은 겹침 판정이다. 카메라가 그릴 것을 고르는 렌더 레이어(`_renderLayerMask`)와는 다른 칸이다.
         *          채널은 넷(`shaderslot::kLightingChannelAllMask`)뿐이다. 디퍼드 G버퍼가 받는 쪽 비트를 넷만 싣기 때문이고, 빛이 그 밖을 갖지 못해야 포워드 · 디퍼드가 같은 물체를 비춘다.
         */
        uint32 getLightingChannels() const { return _lightingChannels; }
        /** @brief 조명 채널 비트를 정합니다. 채널 밖의 비트가 있으면 오류를 남기고 바꾸지 않은 채 false 를 돌려준다. */
        [[nodiscard]] bool setLightingChannels( uint32 channels );
        /** @brief 읽어 들인 조명 채널을 검사합니다(밖의 비트는 오류를 남기고 떼어 낸다 — 그림자 · 조명이 같은 값을 읽게). */
        void onPostLoad() override;
        /** @brief 인스펙터가 조명 채널을 고치면 로드와 같은 검사를 합니다. */
        void onPropertyChanged( PropertyName propertyName ) override;
        /**
         * @brief 이 빛이 그림자를 드리우도록 켜졌으면 true 입니다. 그림자 칸이 없는 종류(면광원 · 2D 빛)는 false 다.
         * @details 그림자를 받을 수 있는 종류인지는 처리 표(`LightTypeTable` 의 LocalShadow)가 정하고, 이 값은 빛마다의 켜기만 답한다.
         */
        virtual bool castsShadow() const { return false; }
        /**
         * @brief 그림자 모양 값(원천 크기 · 접촉 그림자 길이)입니다. 그 값을 갖지 않는 종류(면광원 · 2D 빛)는 nullptr 이다.
         * @details 갖는 종류는 처리 표(`LightTypeTable`)에서 ContactShadow 를 받는 종류와 같아야 한다(LightComponentTest 가 종류마다 대조한다).
         *          언리얼 `ULightComponent` 는 그림자 칸을 기반에 둔다. 여기는 2D 빛도 같은 기반이라 인스펙터에 쓸모없는 칸이 생기지 않게 가진 종류만 재정의한다.
         *          GPU 원소의 덧칸(`writeGPULight`)과 씬 쿠킹의 기능 수집이 종류를 이름으로 나열하지 않고 이것을 읽는다.
         */
        virtual const LightShadowSettings* findShadowSettings() const { return nullptr; }
        /**
         * @brief 렌즈 플레어 파일(`LensFlareAsset`, `*.lensflare.xml`)의 경로입니다. 비면 플레어가 없습니다. 3D 빛(방향광 · 점광 · 스폿)만 그린다.
         * @details 렌더 수집기가 빛마다 읽어 패킷에 싣고(`RenderPacketSceneCollector::collectLensFlares`) 렌즈 플레어 패스가 그린다. 못 읽으면 오류를 한 번 남기고 그 빛은 플레어가 없다.
         */
        const string& getLensFlarePath() const { return _lensFlarePath.path(); }

    protected:
        /**
         * @brief 종류와 그 종류의 기본 색 · 세기로 만듭니다. 파생만 부릅니다.
         * @param lightType        `shaderslot::kLightType*`
         * @param defaultColor     기본 색(파생의 `XxxInternal` 상수)
         * @param defaultIntensity 기본 세기
         */
        LightComponent( GameObject& owner, uint32 lightType, const SRGBColor& defaultColor, float32 defaultIntensity );

        /**
         * @brief 로컬 기본 방향을 월드 회전(부모 포함)으로 돌린 빛 방향(정규화)입니다.
         * @details 스케일이 0 이라 방향이 사라지면 기본 방향을 그대로 돌려줍니다. 회전에 대해 연속이고 부모를 따릅니다.
         */
        float3 computeLightDirection( const float3& defaultLocalDirection ) const;
        /**
         * @brief 로컬 +X 를 월드 회전으로 돌려 빛 방향(`getLightDirection`)과 직각으로 맞춘 축(정규화)입니다. 쿠키 +U · IES 수평각 0° · 면광원 너비 축이 이것이다.
         * @details 부모 배율이 고르지 않으면 돌린 X 가 빛 방향과 직각이 아닐 수 있어 빛 방향 성분을 뺀다. 둘이 나란하면 빛 방향과 위(+Y)의 외적을 쓴다.
         */
        float3 computeLightRightAxis() const;

        /**
         * @brief 종류마다 다른 GPU 칸(위치 · 반경 · 방향 · 원뿔)을 씁니다. `writeGPULight` 가 공통 칸을 채운 뒤 부릅니다.
         * @details 방향은 `_directionType` 의 xyz 만 씁니다 — w 는 종류이고 이미 채워져 있습니다.
         */
        virtual void writeGPULightTypeProperties( GPULight& outLight ) const = 0;
        /** @brief 빛 목록의 칸은 종류입니다(방향광이 0 — 종류 순서로 돌면 앞에 온다). 종류는 만들 때 정해진다. */
        uint32 getRegistryChannel() const override { return _lightType; }

    private:
        /** @brief 저장 · 인스펙터 값의 조명 채널 밖 비트를 오류로 알리고 뗀다. */
        void dropOutOfRangeLightingChannels();

    private:
        PROPERTY( Category = "Light", DisplayName = "Color", Tooltip = "Light color (alpha unused)" )
        SRGBColor _color;
        PROPERTY( Category = "Light", DisplayName = "Intensity", Min = 0.0, Tooltip = "Light intensity" )
        float32 _intensity;
        PROPERTY( Category = "Light", DisplayName = "Lens Flare", Tooltip = "Lens flare data (.lensflare.xml) drawn for this 3D light - empty draws none" )
        AssetRef<LensFlareAsset> _lensFlarePath;
        PROPERTY( Category = "Light", DisplayName = "Lighting Channels", Tooltip = "Channel bits this 3D light affects (channels 0..3) - a receiver is lit when its lighting channels overlap (channel 0 by default)" )
        uint32 _lightingChannels{ kLightingChannelDefaultMask };
        PROPERTY( Category = "Light", DisplayName = "IES Profile", Tooltip = "IES photometric file (.ies) shaping a point or spot light - empty uses none" )
        AssetRef<IESProfile> _iesProfile;
        PROPERTY( Category = "Light", DisplayName = "Temperature", Min = 1000.0, Max = 15000.0, Tooltip = "Black-body color temperature in kelvin, multiplied into the color when Use Temperature is on" )
        float32 _temperature{ 6500.0f };
        PROPERTY( Transient )
        float32 _intensityScale; ///< 날씨 같은 실행 중 배율(저장하지 않는다)
        PROPERTY( Transient )
        uint32 _lightType; ///< `shaderslot::kLightType*`. 만들 때 파생이 정하고 바뀌지 않습니다
        PROPERTY( Category = "Light", DisplayName = "Use Temperature", Tooltip = "Multiply the light color by the black-body color of Temperature" )
        uint8                  _bUseTemperature : 1;
        [[maybe_unused]] uint8 _reservedLight   : 7;
    };
} // namespace sw
