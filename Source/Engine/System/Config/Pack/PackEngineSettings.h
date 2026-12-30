/**
 * @file PackEngineSettings.h
 * @brief 게임 팩의 `*.gamesettings.xml` 안 `<Engine>` 요소입니다 — 엔진이 읽는 게임별 설정(창 제목 · 렌더 기능 요구 · 사용자 설정과 텔레메트리 스키마 · UI 규칙)입니다.
 * @details 게임 하나의 설정 원본은 팩의 그 파일 하나다. 요소마다 읽는 계층이 하나다 — `<Engine>` 은 이 구조체(엔진), 나머지 표준 칸은 `GameSettings`(GameFramework)가 읽는다.
 *          호스트 프리셋(`GameConfig`)은 팩을 찾는 팩 루트만 가진다.
 *          유니티 Player Settings(제품 이름) · Graphics(렌더 파이프라인 에셋), 언리얼 `DefaultGame.ini` 의 프로젝트 설정 자리다.
 *
 *          쓰는 법:
 *            <GameSettings startMap="…" defaultLanguage="ko_kr">
 *              <Engine _windowTitle="SWEngine" _uiScaleSettings="engine/settings/ui_scale.xml" _uiThemes="engine/settings/ui_themes.xml" _uiOptionsMenu="engine/ui/screens/options.ui.xml"
 *                      _uiPauseMenu="engine/ui/screens/pause.ui.xml" _userSettingsSchema="game/settings/hub/hub.settings.xml" />
 *            </GameSettings>
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/map.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Data/Serialization/Reference/DataPath.h"

#include "Foundation/Reflection/ReflectionMacros.h"

// 렌더 파이프라인 기능의 목록이다. 열거자(`RenderPipelineFeature`)와 기능이 요구하는 뷰 패스 종류 표(`RenderPipelineAsset::supportsFeature`)가 여기서 나온다 — 기능을 더하면 여기 한 줄이다.
// 칸은 이름, 그 기능이 돌려면 파이프라인에 모두 있어야 하는 패스 종류 이름(하나 이상, 셋까지)이다. 구름 그림자(CloudShadow)는 프레임 설정이 끄는 덧붙임이라 VolumetricClouds 가 묻지 않는다.
// 층이 끄는 칸이 있는 기능은 `RenderSettings::findFeatureEnabledFlag`, 씬에서 모으는 기능은 `SceneCooker::collectRenderFeatures` 가 그 기능만 적는다.
// - DBufferDecal: 기본 패스보다 먼저 장면 깊이가 있어야 한다. DepthPrepass: 불투명 깊이를 기본 패스 앞에 그린다. AmbientOcclusion: SSAO 또는 GTAO 셰이더.
// - ContactShadow: 빛의 `_contactShadowLength` 가 켠다. ScreenSpaceReflection: 후처리 볼륨 · 카메라의 `_screenSpaceReflectionIntensity` 가 켠다. TAA: 시간 안티에일리어싱 · 시간 업스케일.
// - MotionBlur: 사용자 설정 graphics.motionBlur, 카메라가 있는 씬이 쓴다. DepthOfField: 카메라 렌즈 `DepthOfFieldSettings` 의 조리개. VolumetricClouds: `SkyComponent` 구름이 Volumetric.
// - VolumetricFog: `FogComponent` 의 Volumetric. PostProcessMaterial: 카메라 · 볼륨의 `_listBlendable`, 지원하는 파이프라인은 BeforeTonemap 자리를 둔다.
// clang-format off
#define SW_RENDER_PIPELINE_FEATURE_LIST( X )                                         \
    X( DBufferDecal,          "Decal" )                                              \
    X( DepthPrepass,          "DepthPrepass" )                                       \
    X( AmbientOcclusion,      "SSAO" )                                               \
    X( ContactShadow,         "ContactShadow" )                                      \
    X( ScreenSpaceReflection, "ScreenSpaceReflection" )                              \
    X( ScreenSpaceGI,         "ScreenSpaceGI" )                                      \
    X( TAA,                   "TAA" )                                                \
    X( MotionBlur,            "MotionBlurTileMax", "MotionBlurNeighborMax", "MotionBlur" ) \
    X( DepthOfField,          "DepthOfField" )                                       \
    X( VolumetricClouds,      "VolumetricClouds" )                                   \
    X( VolumetricFog,         "VolumetricFog", "VolumetricFogIntegrate" )            \
    X( PostProcessMaterial,   "PostProcessMaterial" )
// clang-format on

namespace sw
{
#define SW_RENDER_PIPELINE_FEATURE_ENUMERATOR( id, ... ) id,
    /**
     * @brief 렌더 파이프라인이 그릴 수 있는 기능입니다(`SW_RENDER_PIPELINE_FEATURE_LIST`). 팩이 요구하고(`PackEngineSettings::_listRequiredRenderFeature`), 받는지는 그 패스 구성이 답한다(`RenderPipelineAsset::supportsFeature`).
     * @details 파이프라인 파일마다 기능 하나하나에 패스가 있거나 일부러 뺐다고 적어야 한다(`RenderPipelineDesc::_listUnsupportedFeature`, 쿠커가 본다). 값을 더하면 모든 파일이 답할 때까지 쿠킹이 멈춘다.
     */
    ENUM()
    enum class RenderPipelineFeature : uint8
    {
        SW_RENDER_PIPELINE_FEATURE_LIST( SW_RENDER_PIPELINE_FEATURE_ENUMERATOR )
        Count,
    };
#undef SW_RENDER_PIPELINE_FEATURE_ENUMERATOR

    /**
     * @struct RequiredDataParams
     * @brief 팩 `*.gamesettings.xml` 의 필수 데이터 한 줄(`<RequiredData type pack/>`)입니다 — 종류 하나를 게임 팩 밖의 팩에서 읽는다. 종류 하나에 팩 하나다.
     * @details 런타임(`GameSettings::readRequiredData`)과 팩 쿠커(`PackDependencySet`)가 이 형식 하나로 읽는다(GameFramework 를 볼 수 없는 쿠커가 요소 · 속성 이름을 따로 적지 않게 여기 둔다).
     */
    REFLECT()
    struct SW_API RequiredDataParams
    {
        REFLECT_BODY();

        static constexpr const utf8* kElementName = "RequiredData"; ///< 이 구조체가 읽는 요소

        PROPERTY( Required )
        string _type{};
        PROPERTY( Required )
        string _pack{};
    };

    /**
     * @struct PackEngineSettings
     * @brief 팩 `*.gamesettings.xml` 의 `<Engine>` 요소입니다. 경로 칸은 도메인을 포함한 에셋 id(`game/definitions/<팩>/…`)입니다.
     * @details 창 제목과 UI 규칙 파일은 필수다. 나머지 경로 칸은 적지 않으면 `DataPath` 가 "읽지 않음" 으로 남고 그 기능을 쓰지 않는다(엔진 파일로 대신하지 않는다).
     *          비었는지는 `isSet` 으로 묻는다(`get` 은 Debug 에서 어서션이 난다). 모르는 속성 · 자식은 로드 오류다(`ConfigSubsystem::readConfigXMLElement`).
     *          플랫폼별 파일은 팩의 경로 교체 표(`_assetRemap`, `when="platform.android"`)가 읽을 때 바꾼다(언리얼 DefaultEngine.ini → 플랫폼 ini 차례).
     */
    REFLECT()
    struct SW_API PackEngineSettings
    {
        REFLECT_BODY();

        static constexpr const utf8* kRootElementName = "GameSettings"; ///< 설정 파일의 루트 요소
        static constexpr const utf8* kElementName     = "Engine";       ///< 이 구조체가 읽는 요소 — `GameSettings` 는 건너뛴다

        PROPERTY( Required )
        string _windowTitle{}; ///< 주 창 제목(언리얼 ProjectName · 유니티 productName 자리). 창은 이 설정을 읽은 뒤에 만들어진다(`RHISubsystem`)

        /**
         * @brief 이 게임이 렌더 파이프라인에 요구하는 기능입니다(탄흔 데칼이면 `DBufferDecal`). 팩은 파이프라인 파일을 고르지 않습니다.
         * @details 계열은 엔진 렌더 설정(`RenderSettings::_listRenderPipeline`, 플랫폼 · 품질 단계)이 정하고, 그 가운데 이 기능을 모두 받는 첫 파일을 그립니다.
         *          받는 파일이 없으면 기동 오류입니다(`RenderPipelineRequest::choose`). 언리얼 프로젝트 설정 r.DBuffer + 플랫폼 DeviceProfile, 유니티 URP Renderer Feature + 플랫폼별 Quality 자리다.
         *          팩이 파일을 고르면 플랫폼 층(Android 모바일 파이프라인)이 닿지 못하므로 팩은 기능만 적는다.
         */
        PROPERTY()
        vector<RenderPipelineFeature> _listRequiredRenderFeature{};

        PROPERTY()
        DataPath _userSettingsSchema; ///< 엔진 스키마에 덧붙이는 게임의 사용자 설정 스키마입니다. 없으면 덧붙이지 않습니다

        PROPERTY()
        DataPath _telemetrySchema; ///< 엔진 스키마에 덧붙이는 게임의 텔레메트리 사건 스키마입니다. 없으면 덧붙이지 않습니다

        // UI 규칙 파일은 팩이 적는다. 엔진 파일을 쓰는 게임도 그 경로를 적어 gamesettings 만 보고 어느 파일인지 알게 한다(빠지면 로드 오류).
        PROPERTY( Required )
        DataPath _uiScaleSettings; ///< 런타임 UI 배율 규칙 — 해상도 → 배율(`UIScaleSettings`)

        PROPERTY( Required )
        DataPath _uiThemes; ///< 런타임 UI 테마 목록 — 테마 이름 → 스타일 시트들(`UIThemeCatalog`)

        PROPERTY( Required )
        DataPath _uiOptionsMenu; ///< 옵션 메뉴 문서. 설정 스키마에서 탭과 행을 만드는 화면(`OptionsMenuScreen`)

        /** @brief 일시정지 메뉴 문서입니다(`PauseMenuScreen`). 적으면 화면이 없을 때 Esc · 패드 Start(`UI.Pause`)가 연다. 게임 흐름(타이틀 · 경영 화면)이 Esc 를 따로 쓰면 적지 않는다. */
        PROPERTY()
        DataPath _uiPauseMenu;

        /**
         * @brief 이 게임의 덮어쓰기 층 뿌리(에셋 id 폴더, 아래 층이 먼저)입니다(`AssetLayers`). 에셋 `X` 를 읽을 때 `<뿌리>/X` 가 있으면 원본 위에 얹는다.
         * @details 공용 도메인(`common` · `engine`)의 에셋을 게임마다 다르게 쓰면서 파일을 베끼지 않는 자리다(언리얼 팩 우선순위 · Composite Data Table). 비면 층이 없다.
         */
        PROPERTY()
        vector<DataPath> _listAssetLayer{}; ///< 경로 형식이라 참조 검사(`lint assets`)가 옛 위치를 잡는다

        PROPERTY()
        DataPath _assetRemap; ///< 조건에 따라 다른 파일을 읽는 경로 교체 표(`AssetRemap`)입니다. 없으면 바꾸지 않습니다

        /**
         * @brief 게임마다 다른 사용자 설정 기본값입니다(설정 id → 값). 엔진 스키마의 기본값을 덮어씁니다.
         * @details 플레이어가 바꾸지 않은 값만 따라갑니다. 모르는 id · 받을 수 없는 값은 기동 오류로 알립니다(`UserSettingsSubsystem::setGameDefault`).
         */
        PROPERTY()
        map<string, string> _mapUserSettingDefault{};

        /**
         * @brief 팩 루트 @p packRoot 의 매니페스트가 적은 설정 파일(`constant::path::kGameSettingsType`)에서 `<Engine>` 요소를 읽습니다.
         * @return 매니페스트 줄 · 파일 · 요소가 없거나, 필수 칸이 빠졌거나, 모르는 칸이 있거나, (개발 빌드에서) 경로 칸이 가리키는 파일이 없으면 false 입니다(이유는 오류 로그). 대신 쓸 값은 없습니다.
         */
        [[nodiscard]] bool loadFromPack( const DataPath& packRoot );
        /** @brief `loadFromPack` 의 XML 문자열 버전입니다(테스트가 씁니다). @p sourceName 은 오류 로그에 씁니다. */
        [[nodiscard]] bool loadFromDetachedText( string_view xmlText, string_view sourceName );

        SW_SUBSYSTEM_SLOT_WITH( PackEngineSettings, const PackEngineSettings, SubsystemSlot, Required, HostOnly );
    };
} // namespace sw
