/**
 * @file SkyGradient.h
 * @brief 하늘 한 벌(그러데이션 또는 대기 산란, 구름 층)과 방향마다의 하늘빛 식입니다.
 * @details 값은 씬의 `SkyComponent` 가 정하고, 렌더 패킷(`RenderFramePacket::_sky`)이 렌더 스레드로 나른다. 렌더러가 컴포넌트 헤더를 보지 않도록 값 타입만 따로 둔다.
 *          모드가 셋이다. `Gradient`(천정 · 지평선 · 땅 3색), `Atmosphere`(레일리 · 미 · 오존, 다중 산란 LUT — `SkyAtmosphere`), `Hdri`. 구름(`SkyClouds`)은 모드와 무관하게 하늘 위에 얹는다(평면 노이즈 층 또는 볼륨 — 셰이더만 그리고
 *          프로브 베이크는 구름을 보지 않는다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/Radians.h"
#include "Core/Math/SH9Color.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "shared/sky_atmosphere.hlsli"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct SkyCloudSettings;
    struct SkyAtmosphereTables;
} // namespace sw

namespace sw
{
    /** @brief 하늘을 어떻게 그리는가입니다. */
    ENUM()
    enum class SkyMode : uint8
    {
        Gradient = 0, ///< 천정 · 지평선 · 땅 3색 그러데이션(`sky.hlsl` 의 evaluateSky)
        Atmosphere,   ///< 레일리 · 미 · 오존 산란과 다중 산란 LUT(`SkyAtmosphere::evaluateScattering`) — 시간대는 방향광 방향이 정한다
        Hdri,         ///< 등장방형 HDR 텍스처(`sky.hlsl` 의 evaluateHdri, 언리얼 HDRI Backdrop · 유니티 Skybox/Panoramic). 간접 조명은 원본을 투영한 SH9 계수다
    };
} // namespace sw

namespace sw
{
    /** @brief 구름을 어떻게 그리는가입니다. 값은 셰이더 상수 `g_SkyCloudColor.w` 다. */
    ENUM()
    enum class SkyCloudMode : uint8
    {
        None = 0,   ///< 구름이 없다
        Layer,      ///< 평면 노이즈 층(sky.hlsl — 유니티 HDRP Cloud Layer 자리). 레이마치가 없다
        Volumetric, ///< 두께 있는 층의 레이마치(volumetric_clouds.hlsl — 언리얼 Volumetric Cloud · 유니티 HDRP Volumetric Clouds 자리). 품질(`SkyCloudSettings`)이 끄면 Layer 로 그린다
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 대기 산란의 값과 식입니다(Hillaire 2020 "A Scalable and Production Ready Sky and Atmosphere Rendering Technique" — 언리얼 SkyAtmosphere 와 같은 자리). 거리 단위는 km 입니다.
     * @details 매질은 레일리(산란 계수 `computeRayleighBeta`, 규모 높이 `kRayleighScaleHeightKm`) · 미(`computeMieBeta`, `kMieScaleHeightKm`, 소멸 = 산란 × `kMieExtinctionRatio`,
     *          위상 이방성 `_mieAnisotropy`) · 오존(흡수만, 25 km 가운데 삼각 분포)의 합이다. 눈은 행성 중심에서 `_planetRadiusKm + _observerAltitudeKm` 위(+y)에 있다.
     *          LUT 둘은 해 방향과 무관해 매질 값이 바뀔 때만 다시 굽는다(`SkyAtmosphereTables`): 전달률 T(r, μ)(Bruneton 매개화)와 다중 산란 Ψ(h, μs)(구 64 방향의 2 차 산란 ÷ (1 − f_ms)).
     *          방향 하나의 하늘빛은 시선을 `kSkyViewStepCount` 구간으로 걸으며 (레일리 · 미 위상 × 해 전달률 + 산란 × Ψ)를 적분하고, 시선이 행성 표면에 닿으면 땅 반사(알베도 × N·L × 해 전달률 / π)를 더한다.
     *          결과는 해 복사휘도 1 당 값이고 부르는 쪽이 해 색 · 세기를 곱한다.
     *          셰이더 `sky.hlsl` 의 LUT 패스(전달률 · 다중 산란 · 하늘 보기 · 공중 원근)가 같은 구간 수 · 상수 · LUT 크기를 쓰고, 기하 · LUT 좌표 · 위상은 같은 파일 sky_atmosphere_math.hlsli 를 컴파일한다.
     *          GPU 는 하늘 보기 LUT 를 쌍선형으로 읽고 CPU 는 그 텍셀의 적분을 방향마다 바로 구한다(차이는 LUT 보간뿐이다).
     *          `SkyComponent` 가 이 값을 칸 하나(`_atmosphere`)로 들고 저장한다(언리얼 `USkyAtmosphereComponent` 의 매질 칸 묶음 자리).
     */
    REFLECT()
    struct SW_API SkyAtmosphere
    {
        REFLECT_BODY();

        // 셰이더와 함께 쓰는 값은 정본 sky_atmosphere.hlsli 에서 읽는다(sky.hlsl 이 같은 파일을 include 한다).
        static constexpr uint32  kTransmittanceStepCount         = SW_SKY_TRANSMITTANCE_STEP_COUNT;           ///< 전달률 LUT 텍셀 하나의 구간 수
        static constexpr uint32  kMultiScatteringStepCount       = SW_SKY_MULTI_SCATTERING_STEP_COUNT;        ///< 다중 산란 LUT 방향 하나의 구간 수
        static constexpr uint32  kMultiScatteringSqrtSampleCount = SW_SKY_MULTI_SCATTERING_SQRT_SAMPLE_COUNT; ///< 다중 산란 LUT 의 구 표본은 이 수의 제곱(64)이다
        static constexpr uint32  kSkyViewStepCount               = SW_SKY_VIEW_STEP_COUNT;                    ///< 하늘 보기 시선의 구간 수
        static constexpr float32 kRayleighScaleHeightKm          = SW_SKY_RAYLEIGH_SCALE_HEIGHT_KM;           ///< 레일리 밀도가 1/e 로 줄어드는 높이
        static constexpr float32 kMieScaleHeightKm               = 1.2f;                                      ///< 미 밀도가 1/e 로 줄어드는 높이(셰이더는 상수 버퍼 g_SkyAtmosphereMie.y 로 받는다)
        static constexpr float32 kMieExtinctionRatio             = SW_SKY_MIE_EXTINCTION_RATIO;               ///< 미 소멸 계수 / 산란 계수
        static constexpr float32 kRayleighBetaRedPerKm           = 0.0058f;                                   ///< 레일리 산란 계수(1/km) 빨강 — 해수면, `_rayleighScale` 1
        static constexpr float32 kRayleighBetaGreenPerKm         = 0.0135f;                                   ///< 같은 계수의 초록
        static constexpr float32 kRayleighBetaBluePerKm          = 0.0331f;                                   ///< 같은 계수의 파랑
        static constexpr float32 kMieBetaPerKm                   = 0.021f;                                    ///< 미 산란 계수(1/km), `_mieScale` 1
        static constexpr float32 kOzoneAbsorptionRedPerKm        = SW_SKY_OZONE_ABSORPTION_R_PER_KM;          ///< 오존 흡수 계수(1/km) 빨강 — 분포가 1 인 높이의 값(Hillaire 2020 표 1)
        static constexpr float32 kOzoneAbsorptionGreenPerKm      = SW_SKY_OZONE_ABSORPTION_G_PER_KM;          ///< 같은 계수의 초록
        static constexpr float32 kOzoneAbsorptionBluePerKm       = SW_SKY_OZONE_ABSORPTION_B_PER_KM;          ///< 같은 계수의 파랑
        static constexpr float32 kOzoneCenterKm                  = SW_SKY_OZONE_CENTER_KM;                    ///< 오존 분포가 1 인 높이
        static constexpr float32 kOzoneHalfWidthKm               = SW_SKY_OZONE_HALF_WIDTH_KM;                ///< 오존 분포가 0 으로 줄어드는 반폭(삼각 분포)

        PROPERTY( Category = "Atmosphere", DisplayName = "Rayleigh Scale", Min = 0.0, Tooltip = "Multiplies the Rayleigh scattering (blue sky); 0 removes it" )
        float32 _rayleighScale{ 1.0f };
        PROPERTY( Category = "Atmosphere", DisplayName = "Mie Scale", Min = 0.0, Tooltip = "Multiplies the Mie scattering (haze, the glow around the sun)" )
        float32 _mieScale{ 1.0f };
        PROPERTY( Category = "Atmosphere", DisplayName = "Mie Anisotropy", Min = 0.0, Max = 0.95, Tooltip = "Higher keeps the glow in a narrower cone around the sun" )
        float32 _mieAnisotropy{ 0.76f };
        PROPERTY( Category = "Atmosphere", DisplayName = "Sun Intensity", Min = 0.0, Tooltip = "Sun radiance multiplier (sun color is the directional light color)" )
        float32 _sunIntensity{ 20.0f };
        PROPERTY( Category = "Atmosphere", DisplayName = "Planet Radius", Min = 100.0, Units = km, Tooltip = "Planet radius in kilometres" )
        float32 _planetRadiusKm{ 6360.0f };
        PROPERTY( Category = "Atmosphere", DisplayName = "Atmosphere Height", Min = 1.0, Units = km, Tooltip = "Atmosphere thickness in kilometres" )
        float32 _atmosphereHeightKm{ 60.0f };
        PROPERTY( Category = "Atmosphere", DisplayName = "Observer Altitude", Min = 0.0, Units = km, Tooltip = "Eye altitude above the planet surface in kilometres (0.1 = 100 m)" )
        float32 _observerAltitudeKm{ 0.0f };
        // 셰이더만 해 원반을 그린다. 프로브 베이크는 원반을 넣지 않는다(방향광이 따로 비춘다).
        PROPERTY( Category = "Atmosphere", DisplayName = "Sun Disc Angle", Min = 0.0, Max = 11.45, Tooltip = "Angular radius of the sun disc; 0 hides the disc" )
        Radians _sunDiscAngle{ Radians::fromRadians( 0.03f ) };

        /** @brief 레일리 산란 계수(1/km)입니다 — 기본 계수 × `_rayleighScale`. */
        [[nodiscard]] float3 computeRayleighBeta() const;
        /** @brief 미 산란 계수(1/km)입니다 — 기본 계수 × `_mieScale`. */
        [[nodiscard]] float32 computeMieBeta() const;
        /** @brief 오존 흡수 계수(1/km)입니다 — 오존은 배율이 없다(언리얼 SkyAtmosphere 의 Absorption 기본값 자리). */
        [[nodiscard]] static float3 computeOzoneAbsorption();
        /**
         * @brief 눈 바로 위 @p heightAboveObserverKm 의 점에서 해까지의 전달률(rgb)입니다. 행성이 해를 가리면 0 입니다.
         * @details 전달률 LUT 텍셀 하나와 같은 적분이다(`kTransmittanceStepCount` 구간). 볼륨 구름은 층 가운데 높이의 값을 해 빛에 곱한다(`FrameRenderer::applyFrameSky`).
         */
        [[nodiscard]] float3 computeSunTransmittance( const float3& toSun, float32 heightAboveObserverKm ) const;
        /**
         * @brief 이 매질과 땅 반사율 @p groundAlbedo 의 LUT 둘(전달률 · 다중 산란)을 굽습니다. sky.hlsl 의 전달률 · 다중 산란 패스와 같은 식이다.
         * @details 해 방향과 무관하다. 굽기는 수십 ms 라 매질이 바뀔 때만 부른다(`SkyGradient::prepareAtmosphereTables`).
         */
        [[nodiscard]] shared_ptr<const SkyAtmosphereTables> createTables( const float3& groundAlbedo ) const;
        /**
         * @brief 방향 @p direction(단위 벡터)에서 오는 산란 복사휘도(단일 + 다중)입니다. 해 복사휘도 1 당이다. 하늘 보기 LUT 텍셀 하나와 같은 적분이다.
         * @param toSun 해 쪽 단위 방향(눈 기준 월드)
         * @param groundAlbedo 시선이 행성 표면을 만났을 때의 땅 반사율(선형 RGB)
         * @param tables 이 매질 · 이 반사율로 구운 LUT(`createTables`)
         */
        [[nodiscard]] float3 evaluateScattering( const float3& direction, const float3& toSun, const float3& groundAlbedo, const SkyAtmosphereTables& tables ) const;
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 대기의 CPU LUT 둘입니다 — 전달률 T(r, μ)와 다중 산란 Ψ(h, μs). GPU 패스(sky.hlsl)와 같은 크기 · 같은 매개화 · 같은 적분이다.
     * @details 텍셀은 행 우선(가로가 빠르다)이고 읽기는 클램프 쌍선형이다(GPU 엔진 텍스처 샘플러와 같다). 구운 매질 값을 함께 들어 맞는지 스스로 답한다(`matches`).
     */
    struct SW_API SkyAtmosphereTables
    {
        static constexpr uint32 kTransmittanceWidth  = SW_SKY_TRANSMITTANCE_LUT_WIDTH;   ///< 전달률 LUT 가로(μ) — 파이프라인 첨부 SkyTransmittanceLut 과 같다
        static constexpr uint32 kTransmittanceHeight = SW_SKY_TRANSMITTANCE_LUT_HEIGHT;  ///< 전달률 LUT 세로(r)
        static constexpr uint32 kMultiScatteringSize = SW_SKY_MULTI_SCATTERING_LUT_SIZE; ///< 다중 산란 LUT 한 변(가로 μs · 세로 h) — 첨부 SkyMultiScatteringLut 과 같다

        vector<float3> _listTransmittance;   ///< kTransmittanceWidth × kTransmittanceHeight
        vector<float3> _listMultiScattering; ///< kMultiScatteringSize²
        float32        _rayleighScale{ 0.0f };
        float32        _mieScale{ 0.0f };
        float32        _planetRadiusKm{ 0.0f };
        float32        _atmosphereHeightKm{ 0.0f };
        float3         _groundAlbedo{};

        /** @brief 이 LUT 가 @p atmosphere 의 매질과 @p groundAlbedo 로 구운 것이면 true 입니다. */
        [[nodiscard]] bool matches( const SkyAtmosphere& atmosphere, const float3& groundAlbedo ) const;
        /** @brief 반지름 @p radiusKm 의 점에서 천정과 @p cosZenith 의 각을 이룬 방향으로 대기 끝까지의 전달률입니다. 그 방향이 행성에 닿으면 0 입니다. */
        [[nodiscard]] float3 sampleTransmittance( float32 radiusKm, float32 cosZenith ) const;
        /** @brief 높이 @p heightKm · 해 천정 코사인 @p cosSunZenith 의 다중 산란 Ψ 입니다(해 복사휘도 1, 산란 계수를 곱하기 전). */
        [[nodiscard]] float3 sampleMultiScattering( float32 heightKm, float32 cosSunZenith ) const;
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 구름 층입니다 — 눈 위 고정 고도에 노이즈를 놓고 바람으로 흘립니다. 평면이면 sky.hlsl 이, 볼륨이면 volumetric_clouds.hlsl 이 그린다.
     * @details 볼륨은 `_altitudeKm` 부터 `_thicknessKm` 만큼 두께 있는 층을 걷고 소멸 계수 `_extinctionPerKm` 로 빛을 줄인다. 나머지 값은 두 종류가 함께 쓴다.
     *          평면의 구름 밀도 = 값 노이즈 fbm 을 `_coverage` 로 문턱 처리한 것이다. 시선이 평면에 닿는 점(`_altitudeKm` / 시선 y)의 xz 를 `_scale`(1/km)로 곱해 노이즈를 읽고, 시간은
     *          패스 상수의 머티리얼 시계(`g_SwMaterialTime`)에 `_windSpeedKmPerSecond` 를 곱해 흘린다. 지평선 근처는 평면이 너무 멀어 서서히 지운다.
     *          `SkyComponent` 가 이 값을 칸 하나(`_clouds`)로 들고 저장한다. 색은 적는 꼴(sRGB)과 렌더 꼴(선형)이 달라 컴포넌트가 sRGB 로 들고,
     *          여기의 선형 `_color` 는 `SkyComponent::makeGradient` 가 채운다(PROPERTY 가 없어 저장하지 않는다).
     */
    REFLECT()
    struct SW_API SkyClouds
    {
        REFLECT_BODY();

        PROPERTY( Category = "Clouds", DisplayName = "Cloud Mode", Tooltip = "Layer: a flat noise layer. Volumetric: a thick layer marched at low resolution (Layer when the render quality turns volumetric clouds off)" )
        SkyCloudMode _mode{ SkyCloudMode::None };
        PROPERTY( Category = "Clouds", DisplayName = "Coverage", Min = 0.0, Max = 1.0, EditCondition = "_mode != None", Tooltip = "Share of the sky the clouds cover" )
        float32 _coverage{ 0.5f };
        PROPERTY( Category = "Clouds", DisplayName = "Altitude", Min = 0.1, Units = km, EditCondition = "_mode != None", Tooltip = "Height of the cloud layer above the eye in kilometres" )
        float32 _altitudeKm{ 2.0f };
        PROPERTY( Category = "Clouds", DisplayName = "Scale", Min = 0.01, EditCondition = "_mode != None", Tooltip = "Noise frequency per kilometre; higher makes smaller clouds" )
        float32 _scale{ 0.4f };
        PROPERTY( Category = "Clouds", DisplayName = "Opacity", Min = 0.0, Max = 1.0, EditCondition = "_mode != None", Tooltip = "Maximum cloud opacity" )
        float32 _opacity{ 0.9f };
        PROPERTY( Category = "Clouds", DisplayName = "Wind Direction", EditCondition = "_mode != None", Tooltip = "Wind direction (from +x toward +z)" )
        Radians _windDirection{};
        PROPERTY( Category = "Clouds", DisplayName = "Wind Speed", Min = 0.0, EditCondition = "_mode != None", Tooltip = "Cloud drift speed in kilometres per second" )
        float32 _windSpeedKmPerSecond{ 0.01f };
        PROPERTY( Category = "Clouds", DisplayName = "Softness", Min = 0.0, Max = 0.5, EditCondition = "_mode != None", Tooltip = "Softness of the cloud edge" )
        float32 _softness{ 0.15f };
        float3  _color{ 1.0f, 1.0f, 1.0f }; ///< 구름 색(선형 RGB, `SkyComponent::_cloudColor` 를 푼 값). 빛을 받은 흰색에 곱한다
        PROPERTY( Category = "Clouds", DisplayName = "Thickness", Min = 0.1, Units = km, EditCondition = "_mode == Volumetric", Tooltip = "Thickness of the volumetric layer in kilometres" )
        float32 _thicknessKm{ 1.5f };
        PROPERTY( Category = "Clouds", DisplayName = "Extinction", Min = 0.0, EditCondition = "_mode == Volumetric", Tooltip = "Light lost per kilometre inside the densest cloud; higher makes darker, harder clouds" )
        float32 _extinctionPerKm{ 18.0f };
        PROPERTY( Category = "Clouds", DisplayName = "Multi Scattering", Min = 0.0, Max = 1.0, EditCondition = "_mode == Volumetric", Tooltip = "Share of light each further scattering octave keeps; higher brightens thick clouds" )
        float32 _multiScattering{ 0.5f };
        PROPERTY( Category = "Clouds", DisplayName = "Bottom Occlusion", Min = 0.0, Max = 1.0, EditCondition = "_mode == Volumetric", Tooltip = "Share of the sky light blocked at the bottom of the volumetric layer" )
        float32 _bottomOcclusion{ 0.5f };
        PROPERTY( Category = "Clouds", DisplayName = "Ground Light", Min = 0.0, EditCondition = "_mode == Volumetric", Tooltip = "Multiplies the light bounced off the ground onto the cloud bottoms" )
        float32 _groundLight{ 1.0f };
        // 품질 값은 렌더 패킷이 `applyQuality` 로 채운다(PROPERTY 가 없어 저장하지 않는다). 볼륨이 아니면 쓰지 않는다.
        uint32  _viewStepCount{ 0 };      ///< 시선마다 걷는 걸음 수
        uint32  _scatterOctaveCount{ 0 }; ///< 여러 번 산란을 어림하는 옥타브 수
        float32 _historyWeight{ 0.0f };   ///< 시간 누적의 기록 비율
        uint32  _resolutionDivisor{ 0 };  ///< 레이마치 첨부(SkyCloudColor)의 해상도 나눗수(1 · 2 · 4)

        /** @brief 품질 값 @p config 를 싣습니다 — 볼륨을 끈 품질이면 볼륨 구름을 평면 구름으로 바꿉니다. 볼륨인데 걸음 수 · 산란 옥타브 수가 없으면 멈춥니다(폴백 없음). */
        void applyQuality( const SkyCloudSettings& config );
    };
} // namespace sw

namespace sw
{
    /** @brief 볼륨 구름이 해 말고 받는 빛입니다(선형 RGB). 반구 하나의 등방 산란 몫 1/2 을 곱한 값이다(`SkyGradient::computeCloudLighting`). */
    struct SkyCloudLighting
    {
        float3 _sky{};    ///< 위 반구의 하늘빛
        float3 _ground{}; ///< 땅에서 반사해 올라오는 빛
    };

    /**
     * @brief 하늘 한 벌입니다. 셰이더(`sky.hlsl`)와 같은 식을 CPU 에서 셉니다.
     * @details `Gradient` 모드: 위쪽은 천정 색에서 지평선 색으로, 아래쪽은 땅 색에서 지평선 색으로 간다. 지평선 쪽 비율은 `(1 - |y|)^지수` 이고 마지막에 세기를 곱한다.
     *          지수가 클수록 지평선 띠가 좁다. 셰이더 상수로는 `g_SkyZenith`(rgb, w = 지수) · `g_SkyHorizon`(rgb) · `g_SkyGround`(rgb, w = 세기)로 싣는다.
     *          `Atmosphere` 모드: 산란(`SkyAtmosphere`) × 해 색 × `_atmosphere._sunIntensity` × 세기. 해는 `setSun` 으로 받는다 — 해(방향광)가 없으면 해 색이 0 이라 하늘은 0(땅도 0)이다(폴백 없음).
     *          산란은 매질 · 땅 반사율로 구운 LUT(`_pAtmosphereTables`)를 읽는다 — 값을 바꾼 뒤 `prepareAtmosphereTables` 를 부르지 않고 평가하면 멈춘다(폴백 없음).
     *          셰이더는 해 방향 · 색을 키 라이트 상수(`g_KeyLightDirIntensity` · `g_KeyLightColor`)에서 읽는다 — 같은 값이다. 같은 식을 간접 조명 베이크가 프로브마다 SH 로 투영한다.
     *          `Hdri` 모드: 셰이더는 텍스처를 읽고, 이 식은 원본을 투영한 SH9 계수(`_hdriAmbient`)를 평가해 간접 조명에 저주파 빛을 준다(언리얼 Sky Light 의 저차 SH 와 같은 자리). 음수 링잉은 0 으로 자른다.
     *          스카이 라이트의 반사는 이 식이 아니라 옥타헤드럴 원본(`_hdriRadianceMap`)을 거칠기 단계마다 거른 것이다(`SkyLightData::make`).
     */
    struct SW_API SkyGradient
    {
        float3                                _zenithColor{};                      ///< 바로 위(+y)의 색(선형 RGB)
        float3                                _horizonColor{};                     ///< 지평선의 색(선형 RGB)
        float3                                _groundColor{};                      ///< 바로 아래(-y)의 색(선형 RGB). 대기 모드에서는 땅의 반사율이다
        float32                               _intensity{ 0.0f };                  ///< 세 색(또는 산란)에 곱하는 세기
        float32                               _horizonExponent{ 1.0f };            ///< 지평선 쪽 비율 `(1 - |y|)` 의 지수(0 보다 크다)
        SkyMode                               _mode{ SkyMode::Gradient };          ///< 하늘 모드
        SkyAtmosphere                         _atmosphere{};                       ///< 대기 모드의 값
        SkyClouds                             _clouds{};                           ///< 구름 층(모드와 무관)
        float3                                _toSunDirection{ 0.0f, 1.0f, 0.0f }; ///< 해 쪽 단위 방향(대기 모드). `setSun` 이 정한다
        float3                                _sunColor{};                         ///< 해 색(선형 RGB, 세기 곱하기 전). 0 이면 해가 없다
        hashed_string                         _hdriTexture{};                      ///< HDRI 모드의 등장방형 텍스처 경로
        float32                               _hdriRotation{ 0.0f };               ///< HDRI 모드에서 하늘을 Y 축으로 돌리는 각(라디안)
        SH9Color                              _hdriAmbient{};                      ///< HDRI 모드의 저주파 빛(원본의 SH9 투영, `Scripts/content_baking/make_sky_hdri_prefabs.py`). CPU 는 텍스처를 읽지 않는다
        hashed_string                         _hdriRadianceMap{};                  ///< HDRI 모드의 옥타헤드럴 원본(`.radiancemap` — `OctahedralRadianceMap`). 스카이 라이트가 읽어 반사를 거른다(같은 스크립트가 쓴다)
        uint64                                _sourceID{ 0 };                      ///< 이 값을 낸 `SkyComponent` 의 번호(컴포넌트가 아니면 0). 스카이 라이트가 "다른 하늘" 과 "같은 하늘의 값이 바뀜" 을 가린다
        shared_ptr<const SkyAtmosphereTables> _pAtmosphereTables;                  ///< 대기 모드의 CPU LUT(`prepareAtmosphereTables`). 패킷 사본은 포인터만 나눈다

        /**
         * @brief 대기 모드면 `_pAtmosphereTables` 가 지금 매질 · 땅 반사율의 것인지 보고, 아니면 다시 굽습니다. 다른 모드는 아무것도 하지 않는다.
         * @details 컴포넌트가 지난 LUT 를 넘겨 두면 값이 같은 프레임은 굽지 않는다(`SkyComponent::makeGradient`).
         */
        void prepareAtmosphereTables();

        /**
         * @brief 해(방향광)를 정합니다. @p lightTravelDirection 은 빛이 나아가는 방향(방향광의 `getLightDirection`)이고 해 쪽은 그 반대다. 길이가 0 이면 해가 없다(색 0).
         */
        void setSun( const float3& lightTravelDirection, const float3& color );

        /** @brief HDRI 를 읽을 방향입니다 — 하늘을 Y 축으로 `_hdriRotation` 만큼 돌린 것은 방향 @p unit(길이 1)을 반대로 돌려 읽는 것이다(sky.hlsl evaluateHdri 와 같은 회전). */
        [[nodiscard]] float3 computeHdriLookupDirection( const float3& unit ) const;
        /** @brief 방향 @p direction(길이는 상관없다, 0 벡터는 지평선)에서 오는 하늘빛입니다. 구름과 해 원반은 넣지 않는다. */
        float3 evaluateRadiance( const float3& direction ) const;
        /**
         * @brief 볼륨 구름이 해 말고 받는 빛입니다 — 위 반구의 평균 하늘빛과 바로 아래의 땅 빛(× `_groundLight`).
         * @details 땅은 구름이 덮은 몫(덮는 비율 × 불투명도)만큼 해를 못 받는다. 언리얼 Volumetric Cloud 의 Sky Light · Ground Contribution 자리이고 프레임에 한 번 구한다.
         */
        [[nodiscard]] SkyCloudLighting computeCloudLighting() const;
        /**
         * @brief @p other 와 `evaluateRadiance` 가 모든 방향에서 같으면 true 입니다 — 구름(`_clouds`)과 출처(`_sourceID`)만 빼고 모든 값을 견준다.
         * @details 스카이 라이트가 다시 거를지 정한다(`SkyLightCache`). 색 · 방향은 `float3::operator==` 의 허용 오차로 견준다 — 그 안의 흔들림은 같은 하늘이다.
         *          하늘빛을 바꾸는 필드를 더하면 이 함수에도 더한다(SkyTest.SameRadianceComparesEveryRadianceField 가 필드마다 본다).
         */
        [[nodiscard]] bool hasSameRadiance( const SkyGradient& other ) const;
    };
} // namespace sw
