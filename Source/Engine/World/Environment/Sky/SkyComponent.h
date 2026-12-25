/**
 * @file SkyComponent.h
 * @brief 씬의 하늘입니다. 천정 · 지평선 · 땅 색의 그러데이션 또는 대기 산란(레일리 · 미)으로 방향마다의 하늘빛(복사휘도)을 정하고, 그 위에 구름 층을 얹을 수 있습니다.
 * @details 렌더러는 이 값을 패킷으로 받아 스카이 패스(`RenderPassKind::Sky`, `sky.hlsl`)가 아무것도 그리지 않은 곳(깊이 원경)을 칠한다.
 *          같은 식(`SkyGradient::evaluateRadiance`)을 간접 조명 베이크가 프로브마다 SH 로 투영한다.
 *          언리얼 `SkyAtmosphere` + `SkyLight`, 유니티 `RenderSettings.skybox`(Gradient 앰비언트 · Panoramic) 자리다. HDRI 모드는 큐브로 굽지 않고 등장방형을 바로 읽는다(유니티 Panoramic 과 같다) — 프리팹 `engine/prefabs/sky/` 아래 파일 이 텍스처와 투영한 SH 계수를 함께 든다.
 *          대기 모드의 시간대는 씬의 방향광 방향이 정한다(해 = 방향광이 오는 쪽) — 방향광이 없으면 하늘이 어둡다. 구름은 평면 노이즈 층이거나 볼륨이다(`SkyClouds`).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Color.h"
#include "Core/Math/Math.h"
#include "Core/Math/Radians.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/World/Environment/Sky/SkyGradient.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class Texture2D;
    struct OctahedralRadianceMap;

    /**
     * @class SkyComponent
     * @brief 전역 하늘 하나입니다. 켜진 것이 둘이면 오류로 쓰지 않습니다(`findSky`). 없으면 배경은 파이프라인의 SceneColor 클리어 색입니다.
     */
    REFLECT( Category = "Environment", DisplayName = "Sky", Tooltip = "Global sky gradient drawn behind the scene", Meta = "Icon=LightGlobal, IconColor=Environment" )
    class SW_API SkyComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( SkyComponent );

        explicit SkyComponent( GameObject& owner );
        ~SkyComponent() override = default;

        /** @brief 지금 값입니다. */
        SkyGradient makeGradient() const;
        void        setZenithColor( const SRGBColor& color ) { _zenithColor = color; }
        void        setHorizonColor( const SRGBColor& color ) { _horizonColor = color; }
        void        setGroundColor( const SRGBColor& color ) { _groundColor = color; }
        void        setIntensity( float32 intensity ) { _intensity = intensity; }
        /** @brief 적은 세기에 곱할 배율입니다(날씨 — 흐린 하늘). 저장하지 않습니다. 음수는 0 으로 자릅니다. */
        void setIntensityScale( float32 scale ) { _intensityScale = scale > 0.0f ? scale : 0.0f; }
        /**
         * @brief 하늘빛에 곱할 색조입니다(시간대 x 날씨). 간접광도 같은 하늘을 읽으므로 함께 물듭니다. 선형으로 풀어 곱하고 저장하지 않습니다.
         * @details 그러데이션은 세 색에, 대기는 해 색에 곱한다 — 땅 색은 산란 LUT 의 입력이라 곱하면 틱마다 다시 굽는다. HDRI 는 그림의 색 그대로다(그림 · 반사 맵이 셰이더에서 따로 읽힌다).
         */
        void setColorTint( const SRGBColor& tint ) { _colorTint = tint; }
        void setMode( SkyMode mode ) { _mode = mode; }
        /** @brief 적은 구름 종류입니다(품질이 바꾸기 전 값, 씬 쿠킹이 볼륨 구름 요구를 읽는다). */
        SkyCloudMode getCloudMode() const { return _clouds._mode; }
        void         setCloudMode( SkyCloudMode mode ) { _clouds._mode = mode; }
        void         setHdriTexture( string_view path );
        void         setHdriRadianceMap( string_view path ) { _hdriRadianceMap = path; }
        void         setHdriAmbient( const SH9Color& ambient ) { _listHdriAmbient.assign( ambient._arrCoefficient, ambient._arrCoefficient + SH9Color::kCoefficientCount ); }

        /** @brief @p manager 의 켜진 하늘(씬에 하나)입니다. 없거나 둘 이상이면(오류) @p outGradient 를 비우고(세기 0) false 입니다. 읽기만 합니다. */
        [[nodiscard]] static bool findSky( const GameObjectManager& manager, SkyGradient& outGradient );

    private:
        PROPERTY( Category = "Sky", DisplayName = "Zenith Color", Tooltip = "Color straight up (alpha unused)" )
        SRGBColor _zenithColor{ 0.25f, 0.45f, 0.85f };
        PROPERTY( Category = "Sky", DisplayName = "Horizon Color", Tooltip = "Color at the horizon (alpha unused)" )
        SRGBColor _horizonColor{ 0.75f, 0.82f, 0.90f };
        PROPERTY( Category = "Sky", DisplayName = "Ground Color", Tooltip = "Color straight down, below the horizon (alpha unused)" )
        SRGBColor _groundColor{ 0.30f, 0.27f, 0.24f };
        PROPERTY( Category = "Sky", DisplayName = "Intensity", Min = 0.0, Tooltip = "Multiplies the three colors" )
        float32 _intensity{ 1.0f };
        PROPERTY( Category = "Sky", DisplayName = "Horizon Exponent", Min = 0.1, Tooltip = "Higher keeps the horizon color in a narrower band" )
        float32 _horizonExponent{ 4.0f };
        PROPERTY( Category = "Sky", DisplayName = "Mode", Tooltip = "Gradient: three colors. Atmosphere: Rayleigh + Mie scattering, the sun is the directional light (Ground Color is the ground albedo). Hdri: an equirectangular HDR texture" )
        SkyMode _mode{ SkyMode::Gradient };
        PROPERTY( Category = "HDRI", DisplayName = "Texture", EditCondition = "_mode == Hdri", Tooltip = "Equirectangular HDR texture drawn as the sky" )
        AssetRef<Texture2D> _hdriTexture;
        PROPERTY( Category = "HDRI", DisplayName = "Rotation", EditCondition = "_mode == Hdri", Tooltip = "Turns the sky around the vertical axis" )
        Radians _hdriRotation{};
        PROPERTY( Category = "HDRI", DisplayName = "Radiance Map", EditCondition = "_mode == Hdri", Tooltip = "Octahedral .radiancemap of the source image the sky light filters for reflections (roughness to level); written by Scripts/content_baking/make_sky_hdri_prefabs.py" )
        AssetRef<OctahedralRadianceMap> _hdriRadianceMap;
        PROPERTY( Category = "HDRI", DisplayName = "Ambient SH", EditCondition = "_mode == Hdri", Tooltip = "27 SH9 coefficients of the source image (basis * 3 + channel) lighting the probes; written by Scripts/content_baking/make_sky_hdri_prefabs.py" )
        vector<float32> _listHdriAmbient{};
        PROPERTY( Category = "Atmosphere", DisplayName = "Atmosphere", EditCondition = "_mode == Atmosphere", Tooltip = "Rayleigh and Mie scattering, planet and sun disc values" )
        SkyAtmosphere _atmosphere{};
        PROPERTY( Category = "Clouds", DisplayName = "Clouds", Tooltip = "Cloud layer drawn over the sky in any mode" )
        SkyClouds _clouds{};
        // 구름 색은 sRGB 로 적어 여기 둔다. `SkyClouds::_color` 는 선형이라 `makeGradient` 가 풀어 채운다.
        PROPERTY( Category = "Clouds", DisplayName = "Cloud Color", Tooltip = "Color multiplied onto the lit cloud (alpha unused)" )
        SRGBColor _cloudColor{ 1.0f, 1.0f, 1.0f };

        PROPERTY( Transient )
        float32 _intensityScale; ///< 날씨 같은 실행 중 배율(저장하지 않는다)
        PROPERTY( Transient )
        SRGBColor _colorTint; ///< 시간대 x 날씨가 정하는 하늘 색조(저장하지 않는다)
        /// 지난번 `makeGradient` 가 구운 대기 LUT — 매질 · 땅 색이 같으면 다시 굽지 않는다(게임 스레드만 부른다). 캐시라 const 함수가 바꾼다.
        PROPERTY( Transient )
        mutable shared_ptr<const SkyAtmosphereTables> _pAtmosphereTables;
    };
} // namespace sw
