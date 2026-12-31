/**
 * @file EngineDefaultAssets.h
 * @brief *.defaultassets.xml 에서 읽는 엔진 셸 경로입니다(Scene / App / FrameRenderer / RHI).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/PassKey.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Memory/Memory.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    // ------------------------------------------------------------------------------
    // 1) EngineDefaultAssets — 씬 폴백 머티리얼 · 셸 InputMap · 파이프라인 · 셰이더 폴백
    //    게임플레이 경로는 GameSettings, 에디터 도구 경로는 EditorToolDefaults
    // ------------------------------------------------------------------------------
    /**
     * @brief *.defaultassets.xml 의 엔진 셸 경로입니다.
     * @details 읽기는 `XMLSerializer` 가 PROPERTY 그래프로 합니다. 필드를 하나 추가하면 읽기가 저절로
     *          따라옵니다(필드마다 손으로 읽으면 한 줄을 빠뜨릴 때 값이 조용히 기본값으로 남습니다).
     *          값의 기준은 `*.defaultassets.xml` 하나다 — 칸은 `DataPath` 라 헤더에 값을 적을 수 없고, 모든 칸이 `Required` 다.
     *          표는 데이터에서 읽어서만 얻는다(`load` · `EngineDefaultAssetsSubsystem`). 기본 생성한 표를 기준처럼 쓰는 길이 없다.
     *          `Abstract` 는 리플렉션이 생성자를 등록하지 않게 한다 — 리플렉션으로도 만들 수 없다.
     */
    REFLECT( Abstract )
    struct SW_API EngineDefaultAssets
    {
        REFLECT_BODY();
        PROPERTY( Required )
        DataPath _defaultMaterial; ///< 씬 폴백 머티리얼
        PROPERTY( Required )
        DataPath _missingMaterial; ///< 못 읽은 머티리얼 대신 쓰는 마젠타 체커
        PROPERTY( Required )
        DataPath _missingTexture; ///< 못 읽은 텍스처 대신 샘플하는 마젠타 체커
        PROPERTY( Required )
        DataPath _materialGlobals; ///< 셰이더 전역 값(날씨 · 비)을 먹이는 머티리얼 파라미터 묶음(`MaterialGlobals`) — 모든 전역 칸을 적는다
        PROPERTY( Required )
        DataPath _loadingTexture; ///< 비동기로 읽는 텍스처가 도착하기 전에 샘플하는 중간 회색(실패 표시가 아니라 정해진 로드 중 상태)
        PROPERTY( Required )
        DataPath _debugKeyInputMap; ///< App 셸 InputMap
        PROPERTY( Required )
        DataPath _uiInputMap; ///< 런타임 UI 의 행동 맵 — 탐색 · 확인 · 뒤로 · 탭(`UISubsystem`, Shipping 에도 있다)
        PROPERTY( Required )
        DataPath _photoModeInputMap; ///< 포토 모드 자유 카메라의 행동 맵 — 이동 · 오르내림 · 둘러보기 · 기울이기 · 줌 · 노출(`CameraDirectorComponent`, 포토 모드 동안만 읽는다)
        PROPERTY( Required )
        DataPath _cutsceneInputMap; ///< 컷씬 레이어(`Cutscene`)의 행동 맵 — 건너뛰기 · 빨리감기(`SequencePlayerComponent` 가 처음 쓸 때 플레이어 맵에 더한다)
        PROPERTY( Required )
        DataPath _userSettingsSchema; ///< 플레이어 옵션 메뉴의 엔진 설정 스키마(`UserSettingsSubsystem`)
        PROPERTY( Required )
        DataPath _telemetrySchema; ///< 엔진 텔레메트리 사건 스키마(`TelemetrySubsystem`)
        PROPERTY( Required )
        DataPath _packStorage; ///< 팩 항목의 저장 방식 — 압축하지 않고 담는 확장자(`PackStorageSettings`, 쿠커 · 모드 팩 빌더)
        PROPERTY( Required )
        DataPath _cultureTable; ///< 문화권 표 — 복수형 규칙 · 숫자 · 날짜 형식 · 쓰기 방향 · 글꼴 대체(`LocalizationSubsystem`)
        PROPERTY( Required )
        DataPath _timeZoneTable; ///< 시간대 표 — IANA 이름 → 표준 오프셋 · 일광 절약 규칙(`LocalizationSubsystem::tryGetTimeZone`)
        PROPERTY( Required )
        DataPath _localizationProject; ///< 엔진 문자열(설정 메뉴 등)의 로컬라이제이션 프로젝트
        PROPERTY( Required )
        DataPath _fontCatalog; ///< 글꼴 카탈로그 — 저장소 글꼴 가족 · 시스템 글꼴 가족(`FontSubsystem`)
        PROPERTY( Required )
        DataPath _uiWidgetSkin; ///< 엔진 위젯의 기본 겉모습 스타일 시트(`UIWidgetSkin` — 칸이 빠지면 기동이 멈춘다)

        // 엔진 UI 문서 — 옵션 메뉴의 행 견본 · 확인 창, 알림 · 자막 화면, 디버그 HUD(UI 시스템은 `UISubsystem::getEngineDefaultAssets` 로 이 표를 그대로 읽는다)
        PROPERTY( Required )
        DataPath _uiOptionsRowBool; ///< 옵션 메뉴 행 견본: 불리언 설정(체크 상자)
        PROPERTY( Required )
        DataPath _uiOptionsRowNumber; ///< 옵션 메뉴 행 견본: 정수 · 실수 설정(슬라이더)
        PROPERTY( Required )
        DataPath _uiOptionsRowEnum; ///< 옵션 메뉴 행 견본: 고르기 설정(마우스 · 키보드 — 콤보 상자)
        PROPERTY( Required )
        DataPath _uiOptionsRowEnumPad; ///< 옵션 메뉴 행 견본: 고르기 설정(패드 탐색 — 좌우로 넘기기)
        PROPERTY( Required )
        DataPath _uiOptionsRowKeyBinding; ///< 옵션 메뉴 행 견본: 키 바인딩 설정(단추)
        PROPERTY( Required )
        DataPath _uiOptionsRowString; ///< 옵션 메뉴 행 견본: 글 설정
        PROPERTY( Required )
        DataPath _uiSettingsConfirm; ///< 바꾼 설정을 되돌리기 전 카운트다운 확인 창
        PROPERTY( Required )
        DataPath _uiSettingsUnsaved; ///< 저장하지 않은 설정을 두고 닫을 때의 확인 창
        PROPERTY( Required )
        DataPath _uiConfirmDialog; ///< 공통 확인 대화 상자(`ConfirmDialogScreen` — 제목 · 본문 · 확인 · 취소)
        PROPERTY( Required )
        DataPath _uiScreenFade; ///< 씬 이동 페이드가 덮는 전체 화면 판(`LoadingScreenSubsystem` — 불투명도만 코드가 정한다)
        PROPERTY( Required )
        DataPath _uiObjectiveMarker; ///< 목표 마커의 내용(`ObjectiveMarkerComponent` — 방향 막대 · 이름 · 거리)
        PROPERTY( Required )
        DataPath _uiQuantityDialog; ///< 수량 대화 상자(`QuantityDialogScreen` — 나누기 · 여러 개 사기)
        PROPERTY( Required )
        DataPath _uiMainMenu; ///< 타이틀 씬의 메인 메뉴(`MainMenuScreen` — 시작 · 옵션 · 끝내기, `TitleMenuComponent` 가 연다)
        PROPERTY( Required )
        DataPath _uiKeyRebind; ///< 키 바인딩을 받는 창
        PROPERTY( Required )
        DataPath _uiNotifications; ///< 알림 화면(`UINotificationSubsystem`)
        PROPERTY( Required )
        DataPath _uiNotificationEntry; ///< 알림 한 줄 견본
        PROPERTY( Required )
        DataPath _uiSubtitles; ///< 자막 화면(`UISubtitleSubsystem`)
        PROPERTY( Required )
        DataPath _uiTooltip; ///< 툴팁 화면(`UITooltipSubsystem`)
        PROPERTY( Required )
        DataPath _uiReplayBar; ///< 리플레이 재생 막대(`ReplayBar`, 재생이 시작되면 `ReplayBarHostSubsystem` 이 연다)
        PROPERTY( Required )
        DataPath _uiDebugHUD; ///< 디버그 HUD 설정 창(`DebugHUDSubsystem`, 개발 빌드)
        PROPERTY( Required )
        DataPath _debugHUDSettingsSchema; ///< 디버그 HUD 설정 스키마(`DebugHUDSubsystem`, 개발 빌드)

        // 엔진 설정 표
        PROPERTY( Required )
        DataPath _netEmulationPresets; ///< 네트워크 에뮬레이션 프리셋 표(`NetEmulationPresetTable`)
        PROPERTY( Required )
        DataPath _defaultSocketTypes; ///< 소켓 종류 표(`SocketTypeTable`) — 소켓 세트가 종류 이름을 검사한다
        PROPERTY( Required )
        DataPath _surfaceTypes; ///< 표면 종류 표(`SurfaceTypeCatalog`) — 발소리 분류 · 이동 계수 · 발자국. 이름은 물리 재질 이름과 같다
        PROPERTY( Required )
        DataPath _animationCrowdSettings; ///< 애니메이션 군중 설정 표(`AnimationSubsystem`, `AnimationCrowdSettings`)
        PROPERTY( Required )
        DataPath _animationLODSettings; ///< 애니메이션 LOD 표(`AnimationSubsystem`, `AnimationLODSettings`)
        PROPERTY( Required )
        DataPath _characterLODSettings; ///< 조립한 캐릭터 메시의 LOD 표(`CharacterLODSettings`, `CharacterLODSettings`)
        PROPERTY( Required )
        DataPath _meshLODSettings; ///< 메시 LOD · 경계 정책(`MeshLODSubsystem` · `SkeletalMeshComponent`, `MeshLODSettings`)
        PROPERTY( Required )
        DataPath _lipSyncSettings; ///< 립싱크 표(`FacialAnimationComponent`, `LipSyncSettings`)
        PROPERTY( Required )
        DataPath _navMeshSettings; ///< 내비메시 설정 표(`SceneNavigationSubsystem`, `NavMeshSettings`)
        PROPERTY( Required )
        DataPath _audioMixer; ///< 기본 믹서 그래프(`AudioSubsystem`, `AudioMixerDef`)
        PROPERTY( Required )
        DataPath _physicsSettings; ///< 물리 설정 표 — 충돌 채널 · 프로필 · 물리 재질(`PhysicsSubsystem`, `PhysicsSettings`)
        PROPERTY( Required )
        DataPath _render2DSettings; ///< 2D 렌더 설정 — 정렬 레이어 · 투명 정렬 축(`Render2DSettingsSubsystem`, `Render2DSettings`)
        PROPERTY( Required )
        DataPath _blendPresets; ///< 블렌드 프리셋 표 — 파이프라인 · 머티리얼이 이름으로 고른다(`RenderBlendPresetTable`)
        PROPERTY( Required )
        DataPath _passTypes; ///< 패스 종류 표 — 파이프라인 XML 의 `_type` 이 고르는 종류마다 한 줄(`RenderPassTypeTable`). 줄의 `_defaultShader` 는 아래 셰이더 칸의 이름이다

        // 엔진이 고르는 머티리얼 — 컴포넌트에 칸이 없는 자리다. 지형 · 물 · 식생 층 · 타일맵 · 파괴 프로필은 컴포넌트의 필수 칸에 적는다
        PROPERTY( Required )
        DataPath _impostorMaterial; ///< 식생 먼 셀의 팔면체 임포스터(`FoliageComponent`, impostor.hlsl) — 아틀라스는 메시마다 인스턴스에 싣는다
        PROPERTY( Required )
        DataPath _spriteMaterial; ///< 엔진 · 에디터가 코드로 만드는 스프라이트(월드 위젯 · 레터박스 띠 · 외형 조각 · 드롭한 텍스처)에 적는 머티리얼(`SpriteRenderUtil`). 씬의 스프라이트는 제 칸에 적는다
        PROPERTY( Required )
        DataPath _toonMaterialTemplate; ///< VRM 임포트가 MToon 재질마다 복사하는 툰 머티리얼 견본(`ToonMaterialDef`)
        PROPERTY( Required )
        DataPath _pbrMaterialTemplate; ///< 일반 glTF 임포트가 금속도 · 거칠기 머티리얼마다 복사하는 PBR 머티리얼 견본(`ModelImportMaterial::writePBRMaterial`)

        PROPERTY( Required )
        DataPath _defaultForwardPipeline; ///< 포워드 렌더 파이프라인(프레임 그래프)
        PROPERTY( Required )
        DataPath _defaultDeferredPipeline; ///< 디퍼드 렌더 파이프라인
        PROPERTY( Required )
        DataPath _shaderShadowDepth; ///< 그림자 깊이 패스
        PROPERTY( Required )
        DataPath _shaderForwardLit; ///< 포워드 조명
        PROPERTY( Required )
        DataPath _shaderGBuffer; ///< 디퍼드 G 버퍼 채우기
        PROPERTY( Required )
        DataPath _shaderDeferredLighting; ///< 디퍼드 조명
        PROPERTY( Required )
        DataPath _shaderPostBloom; ///< 후처리 블룸
        PROPERTY( Required )
        DataPath _shaderPostOutline; ///< 후처리 외곽선
        PROPERTY( Required )
        DataPath _shaderFullscreenBlit; ///< 전체 화면 복사
        PROPERTY( Required )
        DataPath _shaderLayerBake; ///< UV 공간 층 굽기(피부 화장 · 문신 · 번짐 — `TextureLayerBakeRequest`)
        PROPERTY( Required )
        DataPath _shaderGPUCull; ///< GPU 컬링 · 드로우 커맨드 생성(컴퓨트)
        PROPERTY( Required )
        DataPath _shaderMeshletCull; ///< 메시렛 컬링 · 메시렛마다의 간접 인자(컴퓨트)
        PROPERTY( Required )
        DataPath _shaderInstanceAnimation; ///< 인스턴스 애니메이션(컴퓨트)
        PROPERTY( Required )
        DataPath _shaderMeshMorph; ///< 모프 타깃(컴퓨트)
        PROPERTY( Required )
        DataPath _shaderSkinPalette; ///< 스킨 팔레트(역 바인드 × 모델 공간, 컴퓨트)
        PROPERTY( Required )
        DataPath _shaderMeshSkin; ///< 스키닝(컴퓨트)
        PROPERTY( Required )
        DataPath _shaderStrandHairSimulate; ///< 가닥 머리카락 시뮬레이션(컴퓨트)
        PROPERTY( Required )
        DataPath _shaderWaterRippleSimulate; ///< 물 잔물결 층(항적 · 물거품) 시뮬레이션(컴퓨트)
        PROPERTY( Required )
        DataPath _shaderSurfaceDeformSimulate; ///< 표면 변형 층(발자국 · 젖은 자국 · 수면 물결) 시뮬레이션(컴퓨트)
        PROPERTY( Required )
        DataPath _shaderInstanceSort; ///< 투명 인스턴스 바이토닉 정렬(컴퓨트)
        PROPERTY( Required )
        DataPath _shaderLightGrid; ///< 라이트 그리드 생산(컴퓨트) — 클러스터드 라이팅의 빛 목록
        PROPERTY( Required )
        DataPath _shaderVFXSimulation; ///< GPU 방출기의 입자 시뮬레이션(컴퓨트)
        PROPERTY( Required )
        DataPath _shaderVFXMeshInstance; ///< GPU 메시 입자의 인스턴스 쓰기(컴퓨트)
        PROPERTY( Required )
        DataPath _shaderVFXParticleSort; ///< GPU 방출기 안 입자의 그리는 순서(컴퓨트, `VFXSortMode`)
        PROPERTY( Required )
        DataPath _shaderDepthHistory; ///< 뷰의 깊이 히스토리 복사(풀스크린) — GPU 입자의 깊이 충돌이 읽는다
        PROPERTY( Required )
        DataPath _shaderAutoExposure; ///< 자동 노출 측정 · 적응(풀스크린 1x1) — 톤맵이 그 EV 를 읽는다
        PROPERTY( Required )
        DataPath _shaderUpscale; ///< FSR 1 업스케일(EASU · RCAS) — Present 가 배율 크기 뷰를 출력 크기로 키울 때(graphics.upscaler)
        PROPERTY( Required )
        DataPath _shaderDisplayEncode; ///< HDR 화면 출력의 마지막 두 패스(풀스크린) — UI 합성(SDR UI RT → 장면 출력 RT)과 인코딩(장면 출력 RT → HDR10 PQ · scRGB 백버퍼)
        PROPERTY( Required )
        DataPath _shaderHZBBuild; ///< HZB 짓기(컴퓨트) — 장면 깊이를 최소 · 최대 깊이 밉 사슬로 줄인다. GPU 컬링의 가림 판정과 화면 공간 반사의 hi-z trace 가 읽는다
        PROPERTY( Required )
        DataPath _shaderDeferredTileClassify; ///< 디퍼드 조명 타일 분류(컴퓨트) — 8² 타일마다 셰이딩 모델 종류를 골라 조명의 간접 그리기 목록을 쓴다
        PROPERTY( Required )
        DataPath _shaderSSAO; ///< SSAO
        PROPERTY( Required )
        DataPath _shaderShadowCacheRestore; ///< 그림자 캐시 복원(풀스크린, 픽셀 깊이) — 캐시 층의 정적 메시 깊이를 점광 · 스폿 칸에 옮긴다
        PROPERTY( Required )
        DataPath _shaderVirtualShadowPageClear; ///< 가상 그림자 페이지 칸 지우기(풀스크린, 픽셀 깊이 1)
        PROPERTY( Required )
        DataPath _shaderContactShadow; ///< 접촉 그림자(풀스크린) — 장면 깊이에서 접촉 그림자를 켠 빛 쪽으로 화면 공간에서 걷는다(채널 = 빛)
        PROPERTY( Required )
        DataPath _shaderShadowMoment; ///< 그림자 모멘트(풀스크린) — 방향광 그림자 맵을 지수 · 분산 그림자의 값으로 바꾸고 흐린다
        PROPERTY( Required )
        DataPath _shaderScreenSpaceGI; ///< 화면 공간 간접 확산광(SSGI) — 장면 색 사본을 반구로 걸어 가까운 튐을 조명 첨부에 더한다
        PROPERTY( Required )
        DataPath _shaderLensFlare; ///< 빛마다의 렌즈 플레어 스프라이트(가림 · 가장자리 감쇠)
        PROPERTY( Required )
        DataPath _shaderDecal; ///< 디퍼드 데칼(풀스크린 — 장면 깊이로 상자 안 픽셀의 G버퍼 칸을 덮는다)
        PROPERTY( Required )
        DataPath _shaderTAA; ///< TAA
        PROPERTY( Required )
        DataPath _shaderSceneDepthCopy; ///< 반투명 앞의 장면 깊이 사본(풀스크린) — 물의 화면 공간 두께가 읽는다
        PROPERTY( Required )
        DataPath _shaderMotionBlur; ///< 카메라 모션 블러(지난 프레임 뷰-투영으로 구한 화면 속도)
        PROPERTY( Required )
        DataPath _shaderMotionBlurTileMax; ///< 모션 블러 타일 최대 속도(16² 픽셀 타일)
        PROPERTY( Required )
        DataPath _shaderMotionBlurNeighborMax; ///< 모션 블러 이웃 최대 속도(타일 3x3)
        PROPERTY( Required )
        DataPath _shaderTonemap; ///< 톤 매핑
        PROPERTY( Required )
        DataPath _shaderDepthOfField; ///< 피사계 심도 — 장면 깊이에서 착란원을 구해 HDR 색을 흐린다
        PROPERTY( Required )
        DataPath _shaderSky; ///< 하늘 그러데이션(스카이 패스) — 깊이 1 의 풀스크린 삼각형
        PROPERTY( Required )
        DataPath _shaderVolumetricClouds; ///< 볼륨 구름 — 저해상도 레이마치 + 시간 누적(스카이 패스가 얹는다)
        PROPERTY( Required )
        DataPath _shaderFog; ///< 높이 · 거리 지수 안개(안개 패스) — 장면 깊이로 광학 두께를 구해 장면 색 위에 블렌드한다
        PROPERTY( Required )
        DataPath _shaderDistortion; ///< 화면 왜곡 머티리얼 셰이더 — 왜곡 누적 패스의 기본 셰이더이기도 하다(배치는 자기 머티리얼 셰이더로 그린다)
        PROPERTY( Required )
        DataPath _shaderDistortionApply; ///< 화면 왜곡 적용(풀스크린) — 장면 색 사본을 왜곡 오프셋만큼 비껴 읽는다
        PROPERTY( Required )
        DataPath _shaderScreenSpaceReflection; ///< 화면 공간 반사(디퍼드) — G버퍼 노멀로 반사한 광선을 장면 깊이에 대고 나아가 장면 색 위에 블렌드한다
        PROPERTY( Required )
        DataPath _shaderVolumetricFog; ///< 볼륨 안개(컴퓨트) — froxel 마다 라이트 산란을 구해 깊이 방향으로 누적한다
        PROPERTY( Required )
        DataPath _shaderSceneVoxelize; ///< 실시간 프로브의 점유 복셀 칠하기(컴퓨트) — 메시의 GPU 원본 정점을 삼각형마다 3 축 투영으로 칠한다
        PROPERTY( Required )
        DataPath _shaderProbeUpdate; ///< 실시간 라이트 프로브 갱신(컴퓨트) — 프로브마다 복셀로 광선을 쏘아 SH9 를 갱신한다
        PROPERTY( Required )
        DataPath _shaderReflectionFilter; ///< 스카이 라이트 · 실시간 반사 프로브의 거칠기 단계 거르기(컴퓨트)
        PROPERTY( Required )
        DataPath _shaderNanCheck; ///< 패스 출력 NaN · Inf 감시(컴퓨트, `-gv_nanCheck`) — 부동소수 출력 텍스처를 훑어 슬롯별로 센다
        PROPERTY( Required )
        DataPath _shaderCanvasMarker; ///< 화면 마커 투영(컴퓨트) — 마커마다 월드 점을 화면 앵커로 투영해 캔버스 사각형 버퍼의 앵커 원소에 쓴다
        PROPERTY( Required )
        DataPath _shaderToon; ///< 셀 셰이딩 머티리얼 셰이더 — 메시 외곽선 패스의 기본 셰이더이기도 하다
        PROPERTY( Required )
        DataPath _shaderHighlightOutline; ///< 인스턴스 강조 외곽선(상호작용 대상 · 감각 모드) — 강조 패스 둘의 셰이더
        PROPERTY( Required )
        DataPath _shaderCanvas; ///< 화면 2D(UI · 월드 글자) 사각형 — 사각형 하나 = 인스턴스 하나, SDF 모양 · 글리프
        PROPERTY( Required )
        DataPath _shaderSprite2D; ///< 스프라이트(2D) 머티리얼 셰이더 — 머티리얼 없이 쿠킹 목록에도 든다
        PROPERTY( Required )
        DataPath _shaderSprite2DLit; ///< 빛 받는 스프라이트(2D 빛 · 그림자) 머티리얼 셰이더 — 머티리얼 없이 쿠킹 목록에도 든다
        PROPERTY( Required )
        DataPath _shaderParticle; ///< 파티클 빌보드(VFX) — 방출기 하나 = 그리기 하나, 입자 하나 = 인스턴스 하나. 투명 패스 PSO 를 물려받는다
        PROPERTY( Required )
        DataPath _shaderStrandHair; ///< 가닥 머리카락 그리기 — 가닥 하나 = 인스턴스 하나. 불투명 패스 PSO 를 물려받는다
        PROPERTY( Required )
        DataPath _shaderStrandHairDepth; ///< 가닥 머리카락의 깊이 프리패스 · 그림자. 그 패스 PSO 를 물려받는다

        // RHI · 렌더 테스트의 프로브 셰이더 — 런타임은 쓰지 않지만 Shipping 테스트가 쿠킹된 바이너리를 읽으므로 쿠킹 목록에 든다.
        PROPERTY( Required )
        DataPath _shaderProbeSampleCompute; ///< 프로브: 컴퓨트 쿠킹 · 리플렉션(ShaderTest)
        PROPERTY( Required )
        DataPath _shaderProbeComputeTextureWrite; ///< 프로브: 컴퓨트 RW 텍스처 쓰기 · 기본이 아닌 진입점(RHIDeviceTest)
        PROPERTY( Required )
        DataPath _shaderProbeWaterWave; ///< 프로브: 거스트너 파도 셰이더 식이 CPU 와 같은가. 읽던 GPU 테스트(옛 RenderPassGPUTest)는 지워져 지금은 쿠커만 굽는다

        /** @brief 만드는 열쇠입니다 — 읽기(`load`)와 소유 서브시스템만 만든다. 그래서 `EngineDefaultAssets{}` 는 컴파일되지 않는다. */
        class ConstructKey : public PassKey
        {
            friend struct EngineDefaultAssets;
            friend class EngineDefaultAssetsSubsystem;
            explicit ConstructKey() = default;
        };

        /** @brief 읽지 않은 표입니다. 값은 `loadFromAsset` 만 넣는다. */
        explicit EngineDefaultAssets( const ConstructKey& ) {}

        /**
         * @brief 에셋(XML)에서 읽은 표를 만듭니다. 빈 경로면 constant::path::kEngineDefaultAssets 를 씁니다.
         * @return 읽지 못했으면 nullptr 입니다(이유는 오류 로그) — 대신 쓸 내장 값은 없다. 테스트 · 쿠커가 데이터에서 읽는 창구다.
         */
        [[nodiscard]] static unique_ptr<EngineDefaultAssets> load( const AssetID& assetID = {} );

        /**
         * @brief 에셋 경로(XML)에서 이 표를 채웁니다. 빈 경로면 constant::path::kEngineDefaultAssets 를 씁니다.
         * @return 파일을 못 읽었거나 `Required` 칸이 빠졌거나 (개발 빌드에서) 그 칸이 가리키는 파일이 없으면 false 입니다. 대신 쓸 내장 값은 없습니다.
         */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID = {} );

        SW_SUBSYSTEM_SLOT_WITH( EngineDefaultAssets, const EngineDefaultAssets, SubsystemSlot, Required, GameVisible );

    private:
        // 읽기는 빈 표에 읽고 다 읽었을 때만 옮긴다(`StagedRead`). 그 빈 표만 이 생성자로 만든다.
        friend struct StagedRead;
        EngineDefaultAssets() = default;
    };
} // namespace sw
