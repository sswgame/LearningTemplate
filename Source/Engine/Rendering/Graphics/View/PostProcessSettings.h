/**
 * @file PostProcessSettings.h
 * @brief 화면 후처리 값과 칸마다의 덮어쓰기 표시입니다. 카메라 · 후처리 볼륨이 갖고, 렌더 뷰가 섞은 값을 렌더러로 나릅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Material;
    struct PostProcessOverrides;

    /**
     * @enum PostProcessBlendableLocation
     * @brief 후처리 머티리얼이 그려지는 자리입니다(언리얼 Blendable Location). 파이프라인 XML 의 `PostProcessMaterial` 패스가 자리 하나를 맡는다(`_blendableLocation`).
     * @details None 은 패스 칸의 "적지 않음" 이다 — 그 값의 블렌더블은 그려지지 않는다(검증이 PostProcessMaterial 패스의 None 을 막는다).
     */
    ENUM()
    enum class PostProcessBlendableLocation : uint8
    {
        None,             ///< 패스 칸을 적지 않았다
        BeforeTonemap,    ///< 톤맵 앞 HDR 장면 색(언리얼 Before Tonemapping — 기본, 후처리 머티리얼을 지원하는 파이프라인이 모두 그린다)
        AfterTonemap,     ///< 톤맵 뒤 LDR 색(언리얼 After Tonemapping)
        ReplacingTonemap, ///< 톤맵 결과를 무게만큼 덮는다 — HDR 원본을 읽어 자기 곡선으로 낸다(언리얼 Replacing the Tonemapper)
    };

    /** @brief `PostProcessBlendableLocation` 열거자 수입니다(번호로 칸을 두는 표의 길이). 열거자를 끝에 더하면 이 값도 함께 고친다. */
    inline constexpr uint32 kPostProcessBlendableLocationCount = static_cast<uint32>( PostProcessBlendableLocation::ReplacingTonemap ) + 1u;

    /**
     * @enum ToneCurve
     * @brief 톤맵 곡선입니다(유니티 HDRP Tonemapping 볼륨의 Mode, Godot Environment 의 Tonemap Mode 자리). 값은 셰이더 `g_DisplayOutput.y` 로 가고 binding_slots.hlsli `SW_TONE_CURVE_*` 와 같다(FrameRecorder.cpp 가 static_assert 로 맞춘다).
     * @details 기본은 Reinhard 다. 언리얼 기본은 ACES 계열 필름 곡선이고 Godot 4.4 는 AgX 를 더했지만, 기존 장면 · 골든이 Reinhard 에 맞춰져 있어 다른 곡선은 볼륨 · 카메라가 고른다.
     *          HDR 출력은 세 곡선 모두 같은 어깨로 입력을 나눈다(`f(x / 어깨)`, Reinhard 는 지금 식 `x / (x + 어깨)` 와 같다).
     */
    ENUM()
    enum class ToneCurve : uint8
    {
        Reinhard, ///< x / (x + 1)
        ACES,     ///< ACES 필름 곡선 근사(Narkowicz 2015 피팅)
        Agx,      ///< AgX 기본 곡선(Troy Sobotka 의 기본 행렬, 6차 다항 근사). 이름 철자는 Godot `TONE_MAPPER_AGX` 처럼 한 낱말로 쓴다
        /**
         * LUT 한 장이 곡선이다(Tony McMapface · 언리얼 CombineLUTs 처럼). 곡선 단계는 `x / (x + 1)` 로 [0,1) 에 담기만 하고, 컬러 그레이딩 LUT(`_colorGradingLUT`, 세기 1)가 선형 출력을 준다.
         * LUT 는 sRGB 텍스처(`lut_tone_*`)여야 하고, 없거나 선형 텍스처면 데이터 오류다. `py -3 -m Scripts bake-tone-lut` 이 공개 식이나 Tony McMapface 3D LUT 에서 굽는다
         * (common 팩의 `raw/common/textures/h3r2tic/tony_mc_mapface/lut_tone_tonymcmapface`)
         */
        LUT,
    };

    /**
     * @struct PostProcessBlendable
     * @brief 후처리 머티리얼 하나와 그 무게 · 자리입니다(언리얼 FWeightedBlendable). 카메라 · 볼륨의 `PostProcessSettings::_listBlendable` 에 든다.
     * @details 머티리얼은 PostProcess 영역(그래프의 `PostProcessOutput` · 손으로 쓴 `post_process_material.hlsli` 셰이더, define `MATERIAL_DOMAIN_POST_PROCESS`)이다.
     *          무게 0 은 그리지 않고, 1 미만은 아래 색과 무게만큼 섞는다(프리멀티플라이 블렌드 — `post_process_material_main.hlsli`). 같은 자리의 블렌더블은 목록 차례로 그린다.
     */
    REFLECT()
    struct SW_API PostProcessBlendable
    {
        REFLECT_BODY();

        /** @brief 머티리얼 참조입니다 — 저장 꼴은 GUID 참조(`AssetRefBase`). `DataPath` 였을 때는 다른 칸의 `AssetRef<T>` `_materialPath` 와 이름이 같아 GUID 이전 도구가 칸 꼴을 가르지 못했다. */
        PROPERTY( Tooltip = "Post process material (PostProcess domain)" )
        AssetRef<Material> _materialPath;
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "How much of the material result covers the colour below; 0 is off" )
        float32 _weight{ 1.0f };
        PROPERTY( Tooltip = "Where in the post process chain the material is drawn" )
        PostProcessBlendableLocation _location{ PostProcessBlendableLocation::BeforeTonemap };

        /** @brief 빈 항목입니다. 정의는 .cpp 에 둔다 — `AssetRef<Material>` 의 생성이 `Material` 을 완전한 형식으로 요구해 이 헤더가 머티리얼 헤더를 읽지 않게 한다. */
        PostProcessBlendable();

        /** @brief 그려질 수 있는 항목인지(경로가 있고 무게가 0 보다 크고 자리가 있다) 반환합니다. */
        bool isActive() const { return _materialPath.empty() == false && _weight > 0.0f && _location != PostProcessBlendableLocation::None; }
        /** @brief 같은 머티리얼 · 같은 자리의 항목인지 반환합니다(목록 섞기의 열쇠). */
        bool isSameSlot( const PostProcessBlendable& other ) const;
        /** @brief @p location 자리에 그려질 항목이 하나라도 있으면 true 입니다. */
        static bool hasActive( const vector<PostProcessBlendable>& listBlendable, PostProcessBlendableLocation location );
        /**
         * @brief @p inoutList 를 @p listTarget 쪽으로 @p alpha 만큼 섞습니다 — 같은 (경로, 자리) 의 무게는 직선으로 섞고, @p listTarget 에만 있는 항목은 무게 0 에서 섞여 들어온다.
         * @param bFadeMissing @p listTarget 에 없는 항목의 무게를 1 - @p alpha 배로 줄인다(포즈 블렌드. 다른 카메라로 넘어가면 사라진다). 볼륨은 false 다(언리얼처럼 더하기만 한다).
         * @details 무게가 0 이 된 항목은 지운다(목록이 프레임마다 자라지 않게).
         */
        static void blendList( vector<PostProcessBlendable>& inoutList, const vector<PostProcessBlendable>& listTarget, float32 alpha, bool bFadeMissing );
    };

    /**
     * @struct PostProcessSettings
     * @brief 뷰 하나가 화면 후처리에 적용하는 값입니다. 모든 값의 기본은 "바꾸지 않음"(중립)입니다.
     * @details 언리얼 FPostProcessSettings 의 값 칸, Cinemachine Volume Settings 에 해당한다. 카메라 컴포넌트(`CameraComponent::setPostProcess`)의 값이 바탕이고,
     *          카메라가 선 자리의 후처리 볼륨(`PostProcessVolumeComponent`)들이 우선순위 순으로 덮어쓴 칸만 섞인다(`blendOverrides`).
     *          게임 프레임워크의 프리셋 `<PostProcess>` 섹션과 포즈 블렌드(`blend`)도 이 값을 쓴다.
     *          렌더러는 뷰마다(`RenderViewSettings::_postProcess`) 읽는다 — 노출은 톤맵 앞, 채도 · 대비 · 비네트 · 레터박스는 톤맵 뒤(`post_grade.hlsli`),
     *          블룸 배율은 블룸 세기(`g_BloomParams.y`)에 곱한다. 후처리를 끈 뷰와 표면 값을 보이는 보기 모드는 적용하지 않는다.
     *          칸을 더하면 `PostProcessOverrides` 에 같은 차례로 `_b<칸 이름>` 비트를 하나 더한다 — 섞기는 리플렉션으로 두 목록을 나란히 돈다(단위 테스트가 짝을 대조한다).
     */
    REFLECT()
    struct SW_API PostProcessSettings
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Exposure compensation; 0 keeps the global exposure", Meta = "Units=EV" )
        float32 _exposureCompensation{ 0.0f };
        PROPERTY( Min = 0.0, Tooltip = "Bloom intensity multiplier; 1 keeps the global bloom" )
        float32 _bloomScale{ 1.0f };
        /// 기본 0.55 는 톤맵 앞 선형 색 기준이다(언리얼 Bloom Threshold 의 자리, 무릎 0.25 는 고정).
        PROPERTY( Min = 0.0, Max = 64.0, Tooltip = "Only colour brighter than this blooms (soft knee below it)" )
        float32 _bloomThreshold{ 0.55f };
        /// 피라미드 업 단계마다 아래 단계를 섞는 비율이다(유니티 URP Bloom Scatter, 기본 0.7). 클수록 번짐이 넓다.
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "How far the bloom spreads; 0 keeps only the finest level, 1 only the widest" )
        float32 _bloomScatter{ 0.7f };
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Vignette intensity; 0 is none" )
        float32 _vignetteIntensity{ 0.0f };
        PROPERTY( Min = 0.0, Tooltip = "Saturation multiplier; 1 keeps the colour" )
        float32 _saturation{ 1.0f };
        PROPERTY( Min = 0.0, Tooltip = "Contrast multiplier; 1 keeps the contrast" )
        float32 _contrast{ 1.0f };
        PROPERTY( Min = 0.0, Tooltip = "Aspect ratio left visible between letterbox bars (e.g. 2.39); 0 is no letterbox" )
        float32 _letterboxAspectRatio{ 0.0f };
        /**
         * @brief 자동 노출이 고를 수 있는 가장 어두운 장면 밝기(EV, 0 = 평균 휘도가 중간 회색 0.18)입니다. 최대와 같으면 측정하지 않는 고정 노출 2^-EV 입니다.
         * @details 언리얼 PostProcessSettings 의 AutoExposureMinBrightness · MaxBrightness(EV100)에 해당한다. 기본 0 · 0 은 노출 1(중립)이라 자동 노출을 쓰지 않는
         *          카메라의 화면이 그대로다. 두 값 사이를 섞으면 범위가 직선으로 섞인다. 측정 · 적응은 렌더러가 뷰마다 한다(`FrameAutoExposure::prepareAutoExposure`).
         */
        PROPERTY( Tooltip = "Darkest scene brightness auto exposure adapts to (EV, 0 = mean luminance 0.18); equal to the maximum is a fixed exposure", Meta = "Units=EV" )
        float32 _autoExposureMinEv{ 0.0f };
        PROPERTY( Tooltip = "Brightest scene brightness auto exposure adapts to (EV, 0 = mean luminance 0.18)", Meta = "Units=EV" )
        float32 _autoExposureMaxEv{ 0.0f };
        PROPERTY( Min = 0.0, Tooltip = "Adaptation speed when the scene gets brighter (1/s, exponential)" )
        float32 _autoExposureSpeedUp{ 3.0f };
        PROPERTY( Min = 0.0, Tooltip = "Adaptation speed when the scene gets darker (1/s, exponential)" )
        float32 _autoExposureSpeedDown{ 1.0f };

        /**
         * @brief 컬러 그레이딩(언리얼 Color Grading · White Balance)입니다. 노출 뒤 · 톤맵 앞의 선형 HDR 색에 화이트 밸런스, 범위별 채도 · 대비 · 감마 · 게인 · 오프셋을 걸고,
         *        톤맵 뒤에 LUT 를 섞는다(`post_grade.hlsli` 의 `CameraGrade::applyColorGrading` · `applyLUT`). 범위 값은 rgb 와 w(모든 채널에 곱하거나 더하는 값)이고
         *        전역(`_color*`)이 범위(`_shadows*` · `_midtones*` · `_highlights*`)에 곱해진다(오프셋은 더해진다). 모든 기본값은 중립이다.
         */
        PROPERTY( Min = 1500.0, Max = 15000.0, Tooltip = "White balance temperature of the scene light; 6500 is neutral, lower makes the image cooler", Units = K )
        float32 _whiteTemperature{ 6500.0f };
        PROPERTY( Min = -1.0, Max = 1.0, Tooltip = "White balance tint; 0 is neutral, positive compensates a green cast (more magenta)" )
        float32 _whiteTint{ 0.0f };
        PROPERTY( Tooltip = "Global Saturation (rgb per channel, w all channels); 1 keeps the colour" )
        float4 _colorSaturation{ 1.0f, 1.0f, 1.0f, 1.0f };
        PROPERTY( Tooltip = "Global Contrast around mid grey 0.18 (rgb, w); 1 keeps the contrast" )
        float4 _colorContrast{ 1.0f, 1.0f, 1.0f, 1.0f };
        PROPERTY( Tooltip = "Global Gamma (rgb, w); 1 keeps the curve" )
        float4 _colorGamma{ 1.0f, 1.0f, 1.0f, 1.0f };
        PROPERTY( Tooltip = "Global Gain multiplier (rgb, w); 1 keeps the colour" )
        float4 _colorGain{ 1.0f, 1.0f, 1.0f, 1.0f };
        PROPERTY( Tooltip = "Global Offset added (rgb, w added to all channels); 0 keeps the colour" )
        float4 _colorOffset{ 0.0f, 0.0f, 0.0f, 0.0f };
        PROPERTY( Tooltip = "Shadows Saturation (rgb per channel, w all channels); 1 keeps the colour" )
        float4 _shadowsSaturation{ 1.0f, 1.0f, 1.0f, 1.0f };
        PROPERTY( Tooltip = "Shadows Contrast around mid grey 0.18 (rgb, w); 1 keeps the contrast" )
        float4 _shadowsContrast{ 1.0f, 1.0f, 1.0f, 1.0f };
        PROPERTY( Tooltip = "Shadows Gamma (rgb, w); 1 keeps the curve" )
        float4 _shadowsGamma{ 1.0f, 1.0f, 1.0f, 1.0f };
        PROPERTY( Tooltip = "Shadows Gain multiplier (rgb, w); 1 keeps the colour" )
        float4 _shadowsGain{ 1.0f, 1.0f, 1.0f, 1.0f };
        PROPERTY( Tooltip = "Shadows Offset added (rgb, w added to all channels); 0 keeps the colour" )
        float4 _shadowsOffset{ 0.0f, 0.0f, 0.0f, 0.0f };
        PROPERTY( Tooltip = "Midtones Saturation (rgb per channel, w all channels); 1 keeps the colour" )
        float4 _midtonesSaturation{ 1.0f, 1.0f, 1.0f, 1.0f };
        PROPERTY( Tooltip = "Midtones Contrast around mid grey 0.18 (rgb, w); 1 keeps the contrast" )
        float4 _midtonesContrast{ 1.0f, 1.0f, 1.0f, 1.0f };
        PROPERTY( Tooltip = "Midtones Gamma (rgb, w); 1 keeps the curve" )
        float4 _midtonesGamma{ 1.0f, 1.0f, 1.0f, 1.0f };
        PROPERTY( Tooltip = "Midtones Gain multiplier (rgb, w); 1 keeps the colour" )
        float4 _midtonesGain{ 1.0f, 1.0f, 1.0f, 1.0f };
        PROPERTY( Tooltip = "Midtones Offset added (rgb, w added to all channels); 0 keeps the colour" )
        float4 _midtonesOffset{ 0.0f, 0.0f, 0.0f, 0.0f };
        PROPERTY( Tooltip = "Highlights Saturation (rgb per channel, w all channels); 1 keeps the colour" )
        float4 _highlightsSaturation{ 1.0f, 1.0f, 1.0f, 1.0f };
        PROPERTY( Tooltip = "Highlights Contrast around mid grey 0.18 (rgb, w); 1 keeps the contrast" )
        float4 _highlightsContrast{ 1.0f, 1.0f, 1.0f, 1.0f };
        PROPERTY( Tooltip = "Highlights Gamma (rgb, w); 1 keeps the curve" )
        float4 _highlightsGamma{ 1.0f, 1.0f, 1.0f, 1.0f };
        PROPERTY( Tooltip = "Highlights Gain multiplier (rgb, w); 1 keeps the colour" )
        float4 _highlightsGain{ 1.0f, 1.0f, 1.0f, 1.0f };
        PROPERTY( Tooltip = "Highlights Offset added (rgb, w added to all channels); 0 keeps the colour" )
        float4 _highlightsOffset{ 0.0f, 0.0f, 0.0f, 0.0f };
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Scene luminance where the shadow range has faded out (linear, before tonemapping)" )
        float32 _shadowsMax{ 0.09f };
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Scene luminance where the highlight range starts (linear, before tonemapping)" )
        float32 _highlightsMin{ 0.5f };
        PROPERTY( Tooltip = "Tone curve that maps the exposed scene colour to the display (Reinhard, ACES fit, AgX, or the colour grading LUT as the curve)" )
        ToneCurve _toneCurve{ ToneCurve::Reinhard };
        /// @brief 컬러 그레이딩 LUT 텍스처(가로 N² × 세로 N 띠, 언리얼 256 × 16 과 같은 배치)입니다. 비면 LUT 가 없다. 톤맵한 [0,1] 색을 주소로 읽는다.
        PROPERTY( Tooltip = "Colour grading LUT texture (N*N wide, N tall strip, e.g. 256 x 16); empty is none" )
        DataPath _colorGradingLUT;
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "How much of the LUT result replaces the colour; 0 is off" )
        float32 _colorGradingLUTIntensity{ 0.0f };
        /// @brief 겹친 볼륨이 섞는 둘째 LUT 입니다 — 섞기(`blendColorGradingLUT`)만 채우는 칸이라 저작 칸(PROPERTY)이 아니다. 비면 항등 LUT 다.
        DataPath _colorGradingLUTBlend;
        /// @brief 둘째 LUT 의 무게(0..1)입니다. 색 = lerp( 첫 LUT, 둘째 LUT, 무게 ) 를 세기만큼. 0 이면 첫 LUT 만이다.
        float32 _colorGradingLUTBlendWeight{ 0.0f };

        /**
         * @brief 렌즈 · 필름 효과입니다(언리얼 Lens · Film Grain 칸). 모두 톤맵하는 셰이더 안에서 돈다(`CameraGrade::applyLens` · `applyFilmGrain`) — 원본을 읽는 자리에서
         *        왜곡 · 색수차 · 선명화를 하고, 톤맵 뒤에 그레인을 더한다. 따로 패스를 두면 720p 왕복 하나(약 57 us)가 늘어난다. 세기가 모두 0 이면 셰이더가 건너뛴다.
         */
        PROPERTY( Min = 0.0, Max = 5.0, Tooltip = "Chromatic aberration (colour fringing towards the screen edges); 0 is off" )
        float32 _chromaticAberrationIntensity{ 0.0f };
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Distance from the centre (0 centre, 1 corner) where chromatic aberration starts" )
        float32 _chromaticAberrationStart{ 0.0f };
        PROPERTY( Min = -1.0, Max = 1.0, Tooltip = "Lens distortion; positive is barrel, negative is pincushion, 0 is off" )
        float32 _lensDistortion{ 0.0f };
        PROPERTY( Min = 0.0, Max = 2.0, Tooltip = "Sharpen (unsharp mask on the source colour); 0 is off" )
        float32 _sharpen{ 0.0f };
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Film grain intensity; 0 is off" )
        float32 _filmGrainIntensity{ 0.0f };
        PROPERTY( Min = 1.0, Max = 8.0, Tooltip = "Film grain size in pixels" )
        float32 _filmGrainSize{ 1.0f };

        /**
         * @brief 블룸 먼지 마스크와 렌즈 플레어입니다(언리얼 Bloom Dirt Mask · Lens Flares). 블룸을 더하는 함수 안에서 돈다(`post_bloom.hlsli` 의 `Bloom::computeLensFlare` · `applyDirt`).
         *        플레어는 블룸의 밝은 부분을 화면 가운데에 대해 뒤집은 자리(고스트 넷)와 고리(헤일로)에서 다시 읽는다. 세기가 0 이면 읽지 않는다.
         */
        PROPERTY( Tooltip = "Bloom dirt mask texture (multiplies the bloom, e.g. lens smudges); empty is none" )
        DataPath _bloomDirtMask;
        PROPERTY( Min = 0.0, Max = 10.0, Tooltip = "How much the dirt mask brightens the bloom; 0 is off" )
        float32 _bloomDirtMaskIntensity{ 0.0f };
        PROPERTY( Min = 0.0, Max = 4.0, Tooltip = "Lens flare intensity (ghosts and halo from the bloom); 0 is off" )
        float32 _lensFlareIntensity{ 0.0f };
        /// 언리얼 LensFlareThreshold 와 같은 자리다 — 블룸 문턱(1 언저리)으로 고스트를 만들면 빛을 받은 바닥 전체가 화면 전체의 고스트가 되어 하얗게 덮는다.
        PROPERTY( Min = 0.0, Max = 64.0, Tooltip = "Only bloom brighter than this makes lens flare ghosts and halo (Unreal Lens Flare Threshold)" )
        float32 _lensFlareThreshold{ 8.0f };
        PROPERTY( Tooltip = "Lens flare tint (rgb; w is ignored - the engine constant carries the threshold there)" )
        float4 _lensFlareTint{ 1.0f, 1.0f, 1.0f, 1.0f };
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Spacing between lens flare ghosts along the line through the screen centre" )
        float32 _lensFlareGhostSpacing{ 0.3f };
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Radius of the lens flare halo ring (fraction of the screen height)" )
        float32 _lensFlareHaloWidth{ 0.4f };

        /**
         * @brief 화면 공간 반사입니다(언리얼 Screen Space Reflections — Intensity · Max Roughness). 디퍼드 파이프라인의 ScreenSpaceReflection 패스가 읽고
         *        세기 0 이면 그 패스를 그리지 않는다(screen_space_reflection.hlsl). 포워드 파이프라인에는 G버퍼 노멀이 없어 패스가 없다.
         */
        PROPERTY( Min = 0.0, Max = 1.0, Tooltip = "Screen space reflection intensity (deferred pipeline); 0 is off" )
        float32 _screenSpaceReflectionIntensity{ 0.0f };
        PROPERTY( Min = 0.1, Tooltip = "How far a reflection ray travels", Units = m )
        float32 _screenSpaceReflectionMaxDistance{ 20.0f };
        PROPERTY( Min = 0.01, Tooltip = "Depth a ray may go behind the scene and still count as a hit", Units = m )
        float32 _screenSpaceReflectionThickness{ 0.3f };
        PROPERTY( Min = 0.01, Max = 1.0, Tooltip = "Surfaces at or above this roughness get no screen space reflection" )
        float32 _screenSpaceReflectionMaxRoughness{ 0.6f };

        /**
         * @brief 후처리 머티리얼 목록입니다(언리얼 WeightedBlendables). 볼륨은 켠 볼륨의 항목을 자기 무게로 더하고(`PostProcessBlendable::blendList`), 렌더러는 자리마다의 `PostProcessMaterial` 패스가 그린다.
         * @details 경로는 게임 스레드가 머티리얼로 풀어 뷰에 싣는다(`PostProcessMaterialManager` — 읽기를 마친 것만). 후처리를 끈 뷰 · 표면 값 보기에서는 그리지 않는다.
         */
        PROPERTY( SkipIfEmpty, Tooltip = "Post process materials with their weight and location" )
        vector<PostProcessBlendable> _listBlendable;

        /** @brief 자동 노출이 장면을 측정하는지(최소 EV 가 최대보다 작다) 나타냅니다. 같으면 고정 노출 2^-최소 EV 입니다. */
        bool usesAutoExposure() const { return _autoExposureMinEv < _autoExposureMaxEv; }

        /**
         * @brief 두 값 사이를 모든 칸에서 섞습니다(카메라 포즈 블렌드). 섞을 수 없는 칸(경로)은 절반에서 바꿉니다.
         * @param weight 0 이면 from, 1 이면 to
         */
        static PostProcessSettings blend( const PostProcessSettings& from, const PostProcessSettings& to, float32 weight );
        /**
         * @brief @p inoutValues 의 칸 가운데 @p overrides 가 켠 칸만 @p target 쪽으로 @p weight 만큼 섞습니다(언리얼 볼륨 블렌드의 bOverride_* 칸).
         * @details 컬러 그레이딩 LUT 는 두 장을 무게로 섞는다(`blendColorGradingLUT`). 먼지 마스크 경로는 @p weight 가 0.5 이상일 때 바꾼다.
         *          레터박스는 양쪽에 있을 때만 비율을 섞고, 한쪽에만 있으면 절반에서 바꾼다(0 은 없음이라 섞을 비율이 없다).
         */
        static void blendOverrides( PostProcessSettings& inoutValues, const PostProcessSettings& target, const PostProcessOverrides& overrides, float32 weight );
        /**
         * @brief 지금의 LUT 짝(첫 LUT · 둘째 LUT · 둘째 무게)을 @p target 경로 쪽으로 @p alpha 만큼 섞습니다(빈 경로는 항등 LUT 다).
         * @details 언리얼 CombineLUTs 의 무게 붙은 LUT 목록과 같은 셈을 두 장으로 한다 — 셋째 LUT 가 들어오면 무게가 가장 작은 것을 버리고 둘을 다시 정규화한다.
         *          @p target 이 이미 짝을 가졌으면(포즈 블렌드의 반대편이 볼륨 사이) 그 첫 LUT 만 본다.
         */
        static void blendColorGradingLUT( PostProcessSettings& inoutValues, const DataPath& target, float32 alpha );
    };

    /**
     * @struct PostProcessOverrides
     * @brief `PostProcessSettings` 의 칸마다 "이 볼륨이 덮어쓴다" 표시입니다. 칸 하나에 비트 하나, 이름은 `_b` + 값 칸 이름(첫 글자 대문자), 차례는 값 칸과 같습니다.
     * @details 언리얼 FPostProcessSettings 의 bOverride_* 와 같다 — 볼륨은 켠 칸만 바꾸고 나머지는 아래(카메라 · 낮은 우선순위 볼륨)의 값이 남는다.
     *          기본은 모두 꺼짐이라 칸을 켜지 않은 볼륨은 화면을 바꾸지 않는다.
     */
    REFLECT()
    struct SW_API PostProcessOverrides
    {
        REFLECT_BODY();

        /** @brief 모든 칸을 켠 표시입니다(포즈 블렌드처럼 모든 칸을 섞을 때). */
        static PostProcessOverrides makeAll();

        PROPERTY()
        uint8 _bExposureCompensation : 1;
        PROPERTY()
        uint8 _bBloomScale : 1;
        PROPERTY()
        uint8 _bBloomThreshold : 1;
        PROPERTY()
        uint8 _bBloomScatter : 1;
        PROPERTY()
        uint8 _bVignetteIntensity : 1;
        PROPERTY()
        uint8 _bSaturation : 1;
        PROPERTY()
        uint8 _bContrast : 1;
        PROPERTY()
        uint8 _bLetterboxAspectRatio : 1;
        PROPERTY()
        uint8 _bAutoExposureMinEv : 1;
        PROPERTY()
        uint8 _bAutoExposureMaxEv : 1;
        PROPERTY()
        uint8 _bAutoExposureSpeedUp : 1;
        PROPERTY()
        uint8 _bAutoExposureSpeedDown : 1;
        PROPERTY()
        uint8 _bWhiteTemperature : 1;
        PROPERTY()
        uint8 _bWhiteTint : 1;
        PROPERTY()
        uint8 _bColorSaturation : 1;
        PROPERTY()
        uint8 _bColorContrast : 1;
        PROPERTY()
        uint8 _bColorGamma : 1;
        PROPERTY()
        uint8 _bColorGain : 1;
        PROPERTY()
        uint8 _bColorOffset : 1;
        PROPERTY()
        uint8 _bShadowsSaturation : 1;
        PROPERTY()
        uint8 _bShadowsContrast : 1;
        PROPERTY()
        uint8 _bShadowsGamma : 1;
        PROPERTY()
        uint8 _bShadowsGain : 1;
        PROPERTY()
        uint8 _bShadowsOffset : 1;
        PROPERTY()
        uint8 _bMidtonesSaturation : 1;
        PROPERTY()
        uint8 _bMidtonesContrast : 1;
        PROPERTY()
        uint8 _bMidtonesGamma : 1;
        PROPERTY()
        uint8 _bMidtonesGain : 1;
        PROPERTY()
        uint8 _bMidtonesOffset : 1;
        PROPERTY()
        uint8 _bHighlightsSaturation : 1;
        PROPERTY()
        uint8 _bHighlightsContrast : 1;
        PROPERTY()
        uint8 _bHighlightsGamma : 1;
        PROPERTY()
        uint8 _bHighlightsGain : 1;
        PROPERTY()
        uint8 _bHighlightsOffset : 1;
        PROPERTY()
        uint8 _bShadowsMax : 1;
        PROPERTY()
        uint8 _bHighlightsMin : 1;
        PROPERTY()
        uint8 _bToneCurve : 1;
        PROPERTY()
        uint8 _bColorGradingLUT : 1;
        PROPERTY()
        uint8 _bColorGradingLUTIntensity : 1;
        PROPERTY()
        uint8 _bChromaticAberrationIntensity : 1;
        PROPERTY()
        uint8 _bChromaticAberrationStart : 1;
        PROPERTY()
        uint8 _bLensDistortion : 1;
        PROPERTY()
        uint8 _bSharpen : 1;
        PROPERTY()
        uint8 _bFilmGrainIntensity : 1;
        PROPERTY()
        uint8 _bFilmGrainSize : 1;
        PROPERTY()
        uint8 _bBloomDirtMask : 1;
        PROPERTY()
        uint8 _bBloomDirtMaskIntensity : 1;
        PROPERTY()
        uint8 _bLensFlareIntensity : 1;
        PROPERTY()
        uint8 _bLensFlareThreshold : 1;
        PROPERTY()
        uint8 _bLensFlareTint : 1;
        PROPERTY()
        uint8 _bLensFlareGhostSpacing : 1;
        PROPERTY()
        uint8 _bLensFlareHaloWidth : 1;
        PROPERTY()
        uint8 _bScreenSpaceReflectionIntensity : 1;
        PROPERTY()
        uint8 _bScreenSpaceReflectionMaxDistance : 1;
        PROPERTY()
        uint8 _bScreenSpaceReflectionThickness : 1;
        PROPERTY()
        uint8 _bScreenSpaceReflectionMaxRoughness : 1;
        PROPERTY()
        uint8 _bListBlendable : 1;

        /** @brief 모든 칸을 끈 표시로 만듭니다. */
        PostProcessOverrides();
    };
} // namespace sw
