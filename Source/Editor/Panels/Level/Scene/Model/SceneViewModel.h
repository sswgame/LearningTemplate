/**
 * @file SceneViewModel.h
 * @brief 씬 뷰 창의 ViewModel — 카메라 비행이 쓰는 프레임 경과와 디버그 그리기 범주 켜고 끄기입니다. ImGui 를 모릅니다.
 * @details 렌더 타깃은 `EditorViewSurface`, 카메라 · 오버레이는 뷰포트 클라이언트가 든다. 범주 켜기는 보기 설정이라 되돌리기에 남지 않는다. `docs/agents/EditorUI.md` MVVM 계약.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    struct float3;
    enum class RenderViewMode : uint8;
} // namespace sw

namespace sw::editor
{
    enum class EditorViewType : uint8;
    enum class GizmoOperation : uint8;

    /** @brief 디버그 그리기 범주 하나입니다(값만). */
    struct SceneViewDebugCategoryRow
    {
        hashed_string _name;
        bool          _bEnabled{ false };
        bool          _bOccluded{ false }; ///< 장면에 가려진 부분을 그리지 않는다
    };

    /** @brief 개발 명령이 씬 뷰 창에 넣는 요청의 종류입니다. 카메라는 뷰포트 클라이언트(View)가 들어 창이 그릴 때 꺼내 적용한다(오버레이 배치는 `SceneViewOverlayLayoutSubsystem` 를 바로 고친다). */
    ENUM()
    enum class SceneViewRequestType : uint8
    {
        CameraReset,
        CameraSet,
        CameraFocus,
    };

    /** @brief 씬 뷰 창 요청 하나입니다(값만). */
    struct SceneViewRequest
    {
        SceneViewRequestType _type{ SceneViewRequestType::CameraReset };
        float32              _arrPose[5]{}; ///< `CameraSet` — x · y · z · 피치 · 요(도). `CameraFocus` — x · y · z · 담을 반지름(m)
    };

    /** @brief 씬 뷰 창의 ViewModel 입니다(상태 없음 — 개발 명령의 요청은 `SceneViewSubsystem` 에 쌓인다). */
    struct SceneViewModel
    {
        /** @brief 엔진 프레임의 실제 경과(초 — 시간 배율 · 정지와 무관)입니다. 고정 프레임 시간(`-gv_fixedFrameDelta`)으로 도는 시나리오에서 카메라 비행이 결정적이다. */
        static float32 getUnscaledDeltaTime();
        /** @brief 디버그 그리기 큐에 나온 범주와 켜짐을 채웁니다(@p outListRow 를 비우고 채운다). */
        static void gatherDebugCategories( vector<SceneViewDebugCategoryRow>& outListRow );
        /** @brief 디버그 그리기 범주 @p category 를 켜거나 끕니다. */
        static void setDebugCategoryEnabled( const hashed_string& category, bool bEnabled );
        /** @brief 디버그 그리기 범주 @p category 를 장면에 가려지게 할지 정합니다. */
        static void setDebugCategoryOccluded( const hashed_string& category, bool bOccluded );
        /** @brief 씬 뷰 카메라(에디터 카메라 — 플레이 중에도)의 월드 위치를 @p outPosition 에 담습니다. 활성 씬에 에디터 카메라가 없으면 false 입니다(감시 값이 읽는다). */
        [[nodiscard]] static bool tryGetCameraPosition( float3& outPosition );
        /** @brief 뷰 @p type 의 보기 모드(씬 뷰는 툴바 값, 게임 뷰는 주 출력 값)를 @p outMode 에 담습니다. 렌더러가 없으면(필수 서비스 — 버그) 오류를 남기고 false 입니다. */
        [[nodiscard]] static bool tryGetViewMode( EditorViewType type, RenderViewMode& outMode );
        /** @brief 씬 뷰의 기즈모 조작을 @p outOperation 에 담습니다. 뷰 상태가 없으면(에디터를 켜지 않은 실행) false 입니다. */
        [[nodiscard]] static bool tryGetGizmoOperation( GizmoOperation& outOperation );
        /**
         * @brief 에디터 카메라가 @p target 을 반지름 @p radius 의 물체처럼 담게 옮기는 요청을 쌓습니다. 씬 뷰 패널이 없으면 쌓지 않고 false 입니다.
         * @details 다른 패널의 ViewModel · 확장 모듈이 View 헤더(`SceneViewPanel.h`)를 보지 않고 씬 뷰 카메라를 움직이는 진입점이다. 창이 다음에 그릴 때 적용한다.
         */
        SW_EDITOR_API static bool requestFocus( const float3& target, float32 radius );
        /** @brief 쌓인 요청 하나를 앞에서 꺼냅니다. 없으면 false 입니다. */
        [[nodiscard]] static bool takeRequest( SceneViewRequest& outRequest );
    };
} // namespace sw::editor
