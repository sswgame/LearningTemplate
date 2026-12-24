/**
 * @file UserSettingsVariables.h
 * @brief 사용자 설정이 값을 넣는 전역 변수(`target="gv:…"`)입니다. 소비자(렌더러, 카메라, UI, 자막)는 이 변수를 읽습니다.
 * @details 값은 `UserSettingsSubsystem` 가 넣는다. 에디터의 전역 변수 패널이나 `-gv_*` 로 바꿔 볼 수도 있지만 그 값은 사용자 파일에 남지 않는다.
 *          "읽는 곳" 이 아직 없는 변수는 각 줄의 설명에 적었다. 그 기능을 만드는 쪽이 이 변수를 읽으면 메뉴가 바로 반영된다.
 * @note 이 `extern` 은 Engine.dll 안의 코드만 링크됩니다. 게임 · 키트 모듈은 `game::getSubsystem<GlobalVariableManager>().findVariable( "gv_…" )` 로 읽습니다.
 *       프레임마다 읽는 값은 이름 찾기(공유 잠금 + 해시)를 매번 하지 않도록 Engine 이 읽어 주는 값 묶음을 둔다(`CameraUserSettingVariables`).
 */
#pragma once
#include "Core/GlobalVariable/GlobalVariableManager.h"

// 그래픽: 품질 번들(`graphics.quality`)이 함께 바꾸는 값
SW_EXTERN_GLOBAL_VARIABLE( float32, gv_renderScale ); ///< 3D 렌더 해상도 배율(0.5~1). 화면 출력 뷰의 내부 해상도에 곱하고(`RenderViewCollector`) Present 가 출력 크기로 키운다 — 업스케일러(`gv_upscaler`)가 그 필터를 고른다.
// 렌더 스레드가 쓰는 그래픽 설정(업스케일 필터 · 그림자 맵 크기 · 그림자 필터 · 후처리 품질 · 모션 블러)은 여기 없다 — `RenderFrameSettings.cpp` 의 익명 이름공간에 두고
// 게임 스레드가 프레임마다 뜬 사본(`RenderFrameSettings`)으로만 렌더러에 간다(렌더 쪽이 변수를 직접 읽을 수 없게).
// 아래 층이 읽는 설정 변수는 읽는 쪽에 있다(그 층은 이 헤더를 include 하지 못한다): 시야 거리 `gv_viewDistanceScale`(CameraComponent.cpp),
// 텍스처 품질 `gv_textureMipDrop`(TextureCache.cpp — `TextureCache` 가 뜬 사본을 로드 · 렌더 스레드가 읽는다), 이펙트 품질 `gv_effectsSpawnScale`(VFXComponent.cpp). 단계마다의 값은 스키마 선택지의 `targetValue` 다.

// 게임플레이와 카메라
SW_EXTERN_GLOBAL_VARIABLE( float32, gv_cameraFieldOfView );     ///< 1 인칭과 3 인칭 카메라 시야각(도)입니다. 카메라가 읽습니다.
SW_EXTERN_GLOBAL_VARIABLE( float32, gv_cameraShakeScale );      ///< 카메라 흔들림 배율(0 이면 끔). 카메라 흔들림이 곱한다.
SW_EXTERN_GLOBAL_VARIABLE( bool, gv_cameraHeadBob );            ///< 걷기 머리 흔들림입니다.
SW_EXTERN_GLOBAL_VARIABLE( float32, gv_flashIntensityScale );   ///< 섬광 화면 세기 배율 0~1 입니다(광과민 설정). AI 와 소리에는 닿지 않습니다.
SW_EXTERN_GLOBAL_VARIABLE( sw::GlobalString, gv_cameraPreset ); ///< 플레이어가 순환 키로 고른 카메라 프리셋 id 입니다(순환 액션이 있는 카메라 디렉터가 시작할 때 읽고 순환할 때 쓴다). 비면 장면의 시작 프리셋입니다.
SW_EXTERN_GLOBAL_VARIABLE( bool, gv_gore );                     ///< 신체 절단 · 훼손 모습입니다(연령에 맞춰 끈다). 절단 컴포넌트가 읽고, 끄면 몸이 온전하게 남습니다.

// 접근성, UI, 자막
SW_EXTERN_GLOBAL_VARIABLE_RANGE( int32, gv_colorVisionMode );             ///< 색각 보정입니다(0 끔, 1 적색약, 2 녹색약, 3 청색약). 캔버스(UI)가 겁니다. 렌더러는 화면 출력 뷰의 `g_CameraFrame.z` 에 방식을 싣고, 톤맵 쪽 셰이더(`post_grade.hlsli`)는 쿠킹과 함께 들어온다(UserSettingsConsumers U3).
SW_EXTERN_GLOBAL_VARIABLE( float32, gv_uiScale );                         ///< 게임 UI 배율.
SW_EXTERN_GLOBAL_VARIABLE( sw::GlobalString, gv_uiTheme );                ///< 게임 UI 테마 이름입니다(UISubsystem 이 테마 목록에서 고르며, 목록에 없으면 목록의 기본 테마를 씁니다).
SW_EXTERN_GLOBAL_VARIABLE( float32, gv_uiTextScale );                     ///< 게임 UI 글자 크기 배율입니다(줄여도 글은 12 UI 단위 밑으로 가지 않습니다. UIScaleSettings).
SW_EXTERN_GLOBAL_VARIABLE( bool, gv_uiReduceMotion );                     ///< UI 움직임 줄이기입니다. UI 애니메이션, 트윈, 스타일 전환의 길이를 0 으로 만듭니다.
SW_EXTERN_GLOBAL_VARIABLE( bool, gv_subtitles );                          ///< 자막 표시입니다(UISubtitleSubsystem 가 읽으며, 끄면 줄은 받되 화면을 닫습니다).
SW_EXTERN_GLOBAL_VARIABLE( int32, gv_subtitleSize );                      ///< 자막 크기입니다(0 작게, 1 보통, 2 크게).
SW_EXTERN_GLOBAL_VARIABLE_RANGE( float32, gv_subtitleBackgroundOpacity ); ///< 자막 배경 불투명도 0~1.

namespace sw
{
    /**
     * @brief 카메라 사용자 설정 변수(`gv_cameraFieldOfView` · `gv_cameraShakeScale` · `gv_cameraHeadBob` · `gv_flashIntensityScale`)의 지금 값입니다.
     * @details 게임 모듈은 위 `extern` 을 링크할 수 없어 Engine 이 변수를 읽어 준다. 변수 칸 읽기 넷뿐이라 이름 찾기 · 잠금이 없고, 엔진을 다시 세워도 변수는 정적이라 낡은 포인터가 없다.
     */
    struct SW_API CameraUserSettingVariables
    {
        static constexpr float32 kDefaultFieldOfViewDegrees = 70.0f; ///< `gv_cameraFieldOfView` 의 기본값입니다. 시야각 비율의 기준이다(스키마의 기본값과 같게 둔다)

        float32 _fieldOfViewDegrees{ kDefaultFieldOfViewDegrees };
        float32 _shakeScale{ 1.0f };
        bool    _bHeadBob{ true };
        float32 _flashIntensityScale{ 1.0f };

        /** @brief 네 변수의 지금 값입니다. */
        [[nodiscard]] static CameraUserSettingVariables read();
    };
} // namespace sw

namespace sw
{
    /** @brief 게임플레이 사용자 설정 변수의 지금 값입니다. 게임 모듈이 위 `extern` 대신 읽습니다(`CameraUserSettingVariables` 와 같은 이유). */
    struct SW_API GameplayUserSettingVariables
    {
        /** @brief `gv_gore` 의 지금 값입니다. */
        [[nodiscard]] static bool isGoreEnabled();
    };
} // namespace sw
