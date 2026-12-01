/**
 * @file PackEngineSettings.h
 * @brief 게임 팩의 `data/gamesettings.xml` 안 `<Engine>` 요소입니다 — 엔진이 읽는 게임별 설정(창 제목 · 렌더 기능 요구 · 사용자 설정과 텔레메트리 스키마 · UI 규칙)입니다.
 * @details 게임 하나의 설정 원본은 팩의 그 파일 하나다. 요소마다 읽는 계층이 하나다 — `<Engine>` 은 이 구조체(엔진), 나머지 표준 칸은 `GameSettings`(GameFramework),
 *          `<Defaults>` 는 `ComponentDefaultsSubsystem` 가 읽는다. 호스트 프리셋(`GameConfig`)은 팩을 찾는 팩 루트만 가진다.
 *          유니티 Player Settings(제품 이름) · Graphics(렌더 파이프라인 에셋), 언리얼 `DefaultGame.ini` 의 프로젝트 설정 자리다.
 *
 *          쓰는 법:
 *            <GameSettings>
 *              <Engine _windowTitle="SWEngine" _bUIPauseMenu="true" _userSettingsSchema="game/playground/data/playground.settings.xml" />
 *              <startMap>…</startMap>
 *            </GameSettings>
 */
#pragma once
#include "Core/Container/map.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Reflection/ReflectionMacros.h"
#include "Engine/Serialization/Reference/DataPath.h"

namespace sw
{
    /**
     * @brief 렌더 파이프라인이 그릴 수 있는 기능입니다. 팩이 요구하고(`PackEngineSettings::_listRequiredRenderFeature`), 받는지는 그 패스 구성이 답한다(`RenderPipelineAsset::supportsFeature`).
     * @details 파이프라인 파일마다 기능 하나하나에 패스가 있거나 일부러 뺐다고 적어야 한다(`RenderPipelineDesc::_listUnsupportedFeature`, 쿠커가 본다). 값을 더하면 모든 파일이 답할 때까지 쿠킹이 멈춘다.
     */
    ENUM()
    enum class RenderPipelineFeature : uint8
    {
        DBufferDecal,          ///< DBuffer 데칼(Decal 패스. 기본 패스보다 먼저 장면 깊이가 있어야 한다)
        DepthPrepass,          ///< 깊이 프리패스(불투명 깊이를 기본 패스 앞에 그린다)
        AmbientOcclusion,      ///< 화면 공간 가림(SSAO 패스, SSAO 또는 GTAO 셰이더)
        ContactShadow,         ///< 접촉 그림자(ContactShadow 패스, 빛의 `_contactShadowLength` 가 켠다). 씬 쿠킹이 씬의 빛에서 읽는다
        ScreenSpaceReflection, ///< 화면 공간 반사(후처리 볼륨 · 카메라의 `_screenSpaceReflectionIntensity` 가 켠다). 씬 쿠킹이 씬의 볼륨 · 카메라에서 읽는다
        ScreenSpaceGI,         ///< 화면 공간 GI(ScreenSpaceGI 패스)
        TAA,                   ///< 시간 안티에일리어싱 · 시간 업스케일(TAA 패스)
        MotionBlur,            ///< 모션 블러(MotionBlurTileMax · MotionBlurNeighborMax · MotionBlur 패스, 사용자 설정 graphics.motionBlur). 카메라가 있는 씬이 쓴다
        DepthOfField,          ///< 피사계 심도(DepthOfField 패스, 카메라 렌즈 `CameraDepthOfFieldValues` 의 조리개). 씬 쿠킹이 씬의 카메라에서 읽는다
        VolumetricClouds,      ///< 볼륨 구름(VolumetricClouds 패스, `SkyComponent` 구름이 Volumetric). 씬 쿠킹이 씬의 컴포넌트에서 읽는다
        VolumetricFog,         ///< 볼륨 안개(VolumetricFog · VolumetricFogIntegrate 패스, `FogComponent` 의 Volumetric). 씬 쿠킹이 씬의 컴포넌트에서 읽는다
        Count,
    };

    /**
     * @struct PackEngineSettings
     * @brief 팩 `gamesettings.xml` 의 `<Engine>` 요소입니다. 경로 칸은 도메인을 포함한 에셋 id(`game/<팩>/data/…`)입니다.
     * @details 경로 칸은 선택이다 — 적지 않으면 `DataPath` 가 "읽지 않음" 으로 남고, 그 뜻은 칸마다 적은 대로(엔진 기본 · 없음)다. 비었는지는 `isSet` 으로 묻는다
     *          (`get` 은 Debug 에서 어서션이 난다). 창 제목은 필수다. 모르는 속성 · 자식은 로드 오류다(`ConfigSubsystem::readConfigXMLElement`).
     */
    REFLECT()
    struct SW_API PackEngineSettings
    {
        REFLECT_BODY();

        static constexpr const utf8* kPackRelativePath = "data/gamesettings.xml"; ///< 팩 루트 기준 설정 파일
        static constexpr const utf8* kRootElementName  = "GameSettings";          ///< 설정 파일의 루트 요소
        static constexpr const utf8* kElementName      = "Engine";                ///< 이 구조체가 읽는 요소 — `GameSettings` 는 건너뛴다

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

        PROPERTY()
        DataPath _uiScaleSettings; ///< 런타임 UI 배율 규칙입니다. 없으면 엔진 기본(`EngineDefaultAssets::_uiScaleSettings`)입니다

        PROPERTY()
        DataPath _uiThemes; ///< 런타임 UI 테마 목록입니다. 없으면 엔진 기본(`EngineDefaultAssets::_uiThemes`)입니다

        PROPERTY()
        DataPath _uiOptionsMenu; ///< 옵션 메뉴 문서입니다. 없으면 엔진 기본(`EngineDefaultAssets::_uiOptionsMenu`)입니다

        PROPERTY()
        DataPath _uiPauseMenu; ///< 일시정지 메뉴 문서입니다. 없으면 엔진 기본(`EngineDefaultAssets::_uiPauseMenu`)이고, `_bUIPauseMenu` 가 켜졌을 때만 씁니다

        /**
         * @brief 이 게임의 덮어쓰기 층 뿌리(에셋 id 폴더, 아래 층이 먼저)입니다(`AssetLayers`). 에셋 `X` 를 읽을 때 `<뿌리>/X` 가 있으면 원본 위에 얹는다.
         * @details 공용 도메인(`common` · `engine`)의 에셋을 게임마다 다르게 쓰면서 파일을 베끼지 않는 자리다(언리얼 팩 우선순위 · Composite Data Table). 비면 층이 없다.
         */
        PROPERTY()
        vector<string> _listAssetLayer{};

        PROPERTY()
        DataPath _assetRemap; ///< 조건에 따라 다른 파일을 읽는 경로 교체 표(`AssetRemap`)입니다. 없으면 바꾸지 않습니다

        /** @brief 화면이 없을 때 Esc · 패드 Start(`UI.Pause`)로 일시정지 메뉴를 연다. 게임 흐름(타이틀 · 경영 화면)이 Esc 를 따로 쓰면 끈다. */
        PROPERTY()
        bool _bUIPauseMenu{ false };

        /**
         * @brief 게임마다 다른 사용자 설정 기본값입니다(설정 id → 값). 엔진 스키마의 기본값을 덮어씁니다.
         * @details 플레이어가 바꾸지 않은 값만 따라갑니다. 모르는 id · 받을 수 없는 값은 기동 오류로 알립니다(`UserSettingsSubsystem::setGameDefault`).
         */
        PROPERTY()
        map<string, string> _mapUserSettingDefault{};

        /**
         * @brief 팩 루트 @p packRoot 의 `data/gamesettings.xml` 에서 `<Engine>` 요소를 읽습니다.
         * @return 파일 · 요소가 없거나, 필수 칸이 빠졌거나, 모르는 칸이 있거나, (개발 빌드에서) 경로 칸이 가리키는 파일이 없으면 false 입니다(이유는 오류 로그). 대신 쓸 값은 없습니다.
         */
        [[nodiscard]] bool loadFromPack( const DataPath& packRoot );
        /** @brief `loadFromPack` 의 XML 문자열 버전입니다(테스트가 씁니다). @p sourceName 은 오류 로그에 씁니다. */
        [[nodiscard]] bool loadFromDetachedText( string_view xmlText, string_view sourceName );

        /**
         * @brief 팩이 적은 @p packValue 가 있으면 그것, 없으면 엔진이 가진 @p engineValue 의 경로입니다. 팩이 엔진 기본을 덮어쓰는 경로 칸은 모두 이 함수 하나로 고른다.
         * @details 차례는 엔진 기본 → 팩 → 플랫폼이다(언리얼 BaseEngine.ini → DefaultEngine.ini → 플랫폼 ini 와 같은 차례). 플랫폼별 파일은 고른 경로를 읽을 때
         *          팩의 경로 교체 표(`_assetRemap`, `when="platform.android"`)가 바꾸므로 팩 값 위에 얹힌다. 팩 칸이 플랫폼 층을 가리지 않는다.
         */
        [[nodiscard]] static const string& resolve( const DataPath& packValue, const DataPath& engineValue );

        SW_SUBSYSTEM_SLOT_CONST( PackEngineSettings, Required );
    };
} // namespace sw
