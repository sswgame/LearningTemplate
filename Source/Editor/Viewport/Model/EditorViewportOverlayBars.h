#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Base/Workspace/View/GizmoOperation.h"
#include "Editor/Viewport/Model/Visualizer/EditorVisualizerToggles.h"

#include "Engine/Rendering/Graphics/View/RenderViewMode.h"
#include "Engine/Rendering/Graphics/View/SceneViewQuery.h"

namespace sw::editor
{
    /**
     * @struct EditorViewportOverlayViewState
     * @brief 씬 뷰 오버레이 바가 이번 프레임에 보일 편집 상태 값입니다 — 카메라 북마크 칸, 씬 뷰 보기 모드, 고른 오브젝트 수.
     * @details 메인 스레드가 작업 공간 · 선택 · 렌더러를 읽어 채우고(`gather`, Model), 바(View)는 이 값만 본다. 바꾸는 것은 설정의 요청 칸(`_requestedBookmarkSlot` ·
     *          `_requestedViewMode`)에 적고 뷰포트 클라이언트가 실행한다.
     */
    struct SW_EDITOR_API EditorViewportOverlayViewState
    {
        /** @brief 북마크 칸 하나입니다(`CameraBookmark` 에서 표시에 쓰는 값만). */
        struct BookmarkRow
        {
            string _name;
            float3 _position{};
            bool   _bValid{ false };
        };

        /** @brief 렌더 표시 플래그 하나입니다(`RenderShowFlags`). */
        struct ShowFlagRow
        {
            const utf8* _pName{ nullptr };
            bool        _bShown{ true };
        };

        /** @brief 북마크 칸 수(Ctrl+1 … 9)입니다. */
        static constexpr uint32 kBookmarkSlotCount = 9;

        BookmarkRow              _arrBookmark[kBookmarkSlotCount];
        optional<RenderViewMode> _sceneViewMode;              ///< 씬 뷰 보기 모드(렌더러 상태가 원본). 렌더러가 없는 호스트면 비어 있다
        uint32                   _supportedViewModeMask{ 0 }; ///< 렌더러가 그릴 수 있는 보기 모드 비트(`FrameRenderer::supportsViewMode`). 콤보가 나머지 항목을 끈다
        uint32                   _selectedObjectCount{ 0 };   ///< 메인 씬 선택의 오브젝트 수(트랜스폼 바 · 정렬 단추)
        GizmoToolState           _gizmoTool{};                ///< 씬 뷰의 기즈모 조작 · 로컬 스페이스(트랜스폼 바)
        vector<ShowFlagRow>      _listShowFlag;               ///< 렌더 표시 플래그(표시 바의 팝업). 번호가 `RenderShowFlags` 의 항목 번호다

        /** @brief 카메라 북마크 · 기즈모 도구 · 렌더러의 보기 모드 · 메인 선택 수 · 표시 플래그를 @p outState 에 채웁니다. */
        static void gather( EditorViewportOverlayViewState& outState );
    };

    /** @brief 뷰포트 툴바 설정 데이터 */
    struct EditorViewportOverlayBars
    {
        float32 _gridSnapValue{ 1.0f };
        float32 _rotationSnapValue{ 15.0f };
        float32 _scaleSnapValue{ 0.1f };
        float32 _cameraSpeed{ 5.0f };
        /** @brief 컴포넌트 시각화의 켬/끔입니다. 등록 줄의 기본값 위에 바꾼 것만 id 로 보관합니다. */
        EditorVisualizerToggles  _visualizerToggles;
        optional<uint32>         _requestedBookmarkSlot;   ///< 툴바가 부른 북마크(카메라가 불러오면 비운다)
        optional<RenderViewMode> _requestedViewMode;       ///< 툴바가 고른 씬 뷰 보기 모드(`applyViewModeRequest` 가 렌더러에 쓰고 비운다)
        optional<RenderViewMode> _comparisonViewMode;      ///< 씬 뷰 오른쪽에 나란히 볼 보기 모드. 비면 비교하지 않는다
        optional<GizmoToolState> _requestedGizmoTool;      ///< 트랜스폼 바가 고른 기즈모 도구(`applyGizmoToolRequest` 가 뷰 상태에 쓰고 비운다)
        float32                  _comparisonSplit{ 0.5f }; ///< 비교 그림이 시작하는 가로 자리([0, 1])
        uint32                   _comparisonTargetID{ 0 }; ///< 비교 그림의 미리보기 타깃. 비교하지 않으면 0
        // 뷰 모드(Lit/Unlit/Wireframe)는 여기 없다. 원본은 `FrameRenderer` 다. 같은 값을 두 곳에
        // 두면 반드시 어긋난다(커맨드라인 `-gv_viewMode` 나 코드가 바꾸면 툴바가 틀린 값을 보인다).
        // 툴바는 프레임마다 렌더러에서 읽어 표시하고, 고르면 렌더러에 쓴다.
        bool _bGridSnap{ false };
        bool _bRotationSnap{ false };
        bool _bScaleSnap{ false };
        bool _bShowHUD{ false }; ///< 씬 뷰의 HUD 상자(`EditorViewportClient::DebugHUDView`)
        bool _bShowGrid{ true };
        bool _bShowOrientationCube{ true };
        bool _bShowRuler{ false };
        bool _bSurfaceSnap{ false };

        ViewDimension _viewDimension{ ViewDimension::Scene3D }; ///< 도구 막대의 2D/3D 고르기 — 배치 평면 · 피킹 순서 · 격자 평면을 정한다(카메라는 바꾸지 않는다)

        // 바 그리기(View)는 `EditorViewportOverlays.cpp` 에 있고 이 값을 고친다.
        /** @brief 툴바가 고른 보기 모드(`_requestedViewMode`)를 렌더러에 쓰고 비웁니다(Model — 렌더러가 없으면 버린다). */
        void applyViewModeRequest();
        /**
         * @brief 비교할 보기 모드(`_comparisonViewMode`)가 있으면 씬 뷰와 같은 눈을 그 모드로 한 번 더 그려 달라고 알리고 그 그림의 텍스처 id 를 돌려줍니다. 끄면 타깃을 놓고 nullptr 입니다.
         * @details 씬 뷰를 그리는 UI 프레임마다 한 번 부른다. 유니티 Look Dev 의 나눠 보기 자리다. 모드가 늘어도 여기는 고치지 않는다(보기 모드 열거를 그대로 쓴다).
         */
        [[nodiscard]] void* updateComparison( const float2& canvasSize );
        /** @brief 트랜스폼 바가 고른 기즈모 도구(`_requestedGizmoTool`)를 뷰 상태에 쓰고 비웁니다(Model). */
        void applyGizmoToolRequest();
    };
} // namespace sw::editor
