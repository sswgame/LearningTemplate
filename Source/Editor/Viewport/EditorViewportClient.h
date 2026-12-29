#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Time/Duration.h"

#include "Editor/Viewport/EditorViewportGizmo.h"
#include "Editor/Viewport/EditorViewportGuides.h"
#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/EditorDebugHUDViewModel.h"
#include "Editor/Viewport/Model/EditorPlacementDrag.h"
#include "Editor/Viewport/Model/EditorViewportCamera.h"
#include "Editor/Viewport/Model/EditorViewportOverlayBars.h"
#include "Editor/Viewport/Model/EditorViewportOverlayLayout.h"
#include "Editor/Viewport/Model/EditorViewportPickViewModel.h"
#include "Editor/Viewport/Model/Visualizer/EditorVisualizerDrawList.h"

#include "Foundation/Reflection/ReflectionMacros.h"

struct ImDrawList;

namespace sw
{
    struct float4x4;
} // namespace sw

namespace sw::editor
{
    struct EditorViewportOverlayViewState;
    struct EditorViewportOverlayBars;
    class EditorDebugHUDViewModel;

    /**
     * @class EditorViewportClient
     * @brief 씬 뷰 캔버스 한 장을 조정하는 클라이언트입니다. 일은 책임마다의 값 멤버가 하고, 이 클래스는 순서와 입력 분배만 정합니다.
     * @details 카메라는 `EditorViewportCamera`, 피킹과 호버는 `EditorViewportClient::Picker`, 기즈모는 `EditorViewportGizmo`, 격자 · 자 · 방향 큐브는
     *          `EditorViewportGuides`, 애셋 배치(고스트 · 표면 · 스냅)는 `EditorViewportClient::AssetPlacement` 입니다. 모두 비가상으로 직접 부릅니다.
     *          그리는 순서(격자 → 시각화 → 자 → 피킹 · 호버 → 기즈모 → HUD · 방향 큐브 → 드롭)는 ImGui 의 "마지막 항목" 과 ImGuizmo 상태에 기대므로 `draw` 한곳에 둡니다.
     */
    REFLECT( DevReflect )
    class EditorViewportClient
    {
    public:
        /**
         * @class Overlays
         * @brief 씬 뷰의 오버레이 바 네 개(보기 · 표시 · 도구 · 트랜스폼)을 뷰포트 이미지 위에 그립니다.
         * @details 바마다 손잡이를 끌어 뷰포트 안 어디든 옮기고, 놓은 위치가 가장자리에서 16 px(× DPI) 안이면 그 쪽에 붙입니다(왼쪽 · 오른쪽이면 세로로 쌓는다).
         *          손잡이 오른쪽 클릭 · 씬 뷰 툴바의 Overlays 메뉴로 바마다 보이기/숨기기와 기본 위치 복원을 합니다. 위치 · 붙은 쪽 · 접힘 · 보임(배치)은
         *          `SceneViewOverlayLayoutSubsystem`(에디터 서브시스템)가 들고 저장한다 — 여기는 그리기 · 끌기 런타임만 든다(게임 뷰에는 바가 없다). 바는 자식 창이라 그 위의 마우스는 뷰포트
         *          조작(피킹 · 호버 · 궤도)으로 새지 않는다 — 캔버스의 `IsItemHovered` 가 거짓이 된다.
         */
        class SW_EDITOR_API Overlays
        {
        public:
            /** @brief 오버레이 바 하나의 이번 실행 상태(저장하지 않는다)입니다. */
            struct BarInstance
            {
                string _id;
                float2 _lastPosition{}; ///< 지난 프레임에 그린 왼쪽 위(뷰포트 기준 픽셀)
                float2 _lastSize{};     ///< 지난 프레임의 바 크기(픽셀)
                float2 _dragPosition{}; ///< 끄는 중의 왼쪽 위
                bool   _bDragging{ SW_FALSE };
            };

            Overlays();

            /** @brief 바들을 뷰포트 이미지(@p canvasMin, @p canvasSize — 화면 픽셀) 위에 그립니다. 이미지를 그린 뒤 부릅니다. */
            void draw( const float2& canvasMin, const float2& canvasSize, EditorViewportOverlayBars& overlayBars, const EditorViewportOverlayViewState& state );
            /** @brief 씬 뷰 툴바에 둘 Overlays 메뉴(바마다 보이기 · 기본 위치)입니다. */
            void drawOverlaysMenu();
            /**
             * @brief 오른쪽 위 구석을 가리는 바의 안쪽 여백(픽셀, 지난 프레임 위치)입니다 — x 는 오른쪽에 붙은 바의 폭, y 는 위에 붙은 바의 아래 끝.
             *        씬 뷰 HUD 상자 · 방향 큐브가 바 아래에 놓이게 한다.
             */
            float2 computeTopRightInset() const;
            /** @brief 바의 이번 실행 상태입니다(감시 값). 없으면 nullptr 입니다. */
            const BarInstance* findBarInstance( string_view barID ) const;

        private:
            /** @brief 이번 프레임에 놓인 바 하나(겹침 피하기)입니다. */
            struct PlacedBar
            {
                EditorOverlayDock _dock{ EditorOverlayDock::Free };
                float2            _position;
                float2            _size;
            };
            BarInstance& getBarInstance( string_view barID );
            /** @brief 바 하나를 그립니다. @p state 는 이번 프레임에 모은 사본(`_listBarState`)이다 — 그리는 중의 명령(리셋 · 놓기)은 다음 프레임에 보인다. */
            void drawBar( const EditorOverlayBarState& state, const float2& canvasMin, const float2& canvasSize, EditorViewportOverlayBars& overlayBars, const EditorViewportOverlayViewState& toolbarState );
            void drawBarMenuItems();
            /**
             * @brief 바의 손잡이를 그리고 끌기 · 놓기 · 오른쪽 클릭 메뉴를 처리합니다. 놓으면 가까운 가장자리에 붙이고 저장합니다.
             * @param position 이번 프레임의 바 위치(캔버스 기준), @param innerSize 여백을 뺀 캔버스 크기, @param margin 가장자리 여백(DPI 반영)
             */
            void drawBarGrip( const EditorOverlayBarState& state, BarInstance& instance, const float2& position, const float2& canvasSize, const float2& innerSize,
                              float32 margin );
            /** @brief 이번 프레임에 먼저 놓인 바와 겹치면 가장자리에서 먼 쪽으로 밀어 낸 위치입니다. */
            float2 moveOutOfPlacedBars( EditorOverlayDock dock, const float2& position, const float2& size ) const;

        private:
            vector<EditorOverlayBarState> _listBarState; ///< 이번 프레임에 모은 배치 사본(`EditorViewportOverlaysViewModel::gather`)
            vector<BarInstance>           _listBarInstance;
            vector<PlacedBar>             _listPlaced; ///< 이번 프레임에 놓인 바
        };

        /**
         * @class DebugHUDView
         * @brief 씬 뷰의 HUD 상자입니다. 섹션 줄 · 그래프는 `EditorDebugHUDViewModel` 이 4 Hz 로 적어 두고, 이 상자는 그 값을 그린다. 상자를 켜고 끄는 것은 뷰마다다(툴바 `HUD`).
         */
        class DebugHUDView
        {
        public:
            /** @brief 캔버스 오른쪽 위(@p topRightInset 만큼 안 — 붙은 오버레이 바 아래)에 @p model 의 섹션을 그립니다. 상자 아래 끝(캔버스 위 기준 픽셀)을 돌려줍니다. */
            float32 draw( ImDrawList* pDrawList, const float2& canvasPosition, const float2& canvasSize, const float2& topRightInset, const EditorDebugHUDViewModel& model );
            /** @brief 지난 그리기에 담은 섹션 수입니다(감시 값 `Editor.SceneViewHUDSections`). */
            uint32 getDrawnSectionCount() const { return _drawnSectionCount; }

        private:
            uint32 _drawnSectionCount{ 0 };
        };

        REFLECT_BODY( DevReflect );
        EditorViewportClient();
        ~EditorViewportClient() = default;

        /** @brief 뷰포트를 한 프레임 진행하고 입력을 처리합니다. */
        void update( float32 deltaTime, bool bWindowFocused, bool bWindowHovered );

        /** @brief 뷰포트 UI 와 ImGuizmo 를 그립니다. */
        void draw( const void* pTextureID, const float2& canvasSize );

        /** @brief 씬 뷰 오버레이 바(보기, 표시, 도구, 트랜스폼)를 뷰포트 이미지 위에 그립니다. 이미지를 그린 뒤 호출합니다. */
        void drawOverlays( const float2& canvasMin, const float2& canvasSize );
        /** @brief 씬 뷰 툴바의 Overlays 메뉴를 그립니다. */
        void            drawOverlaysMenu() { _overlays.drawOverlaysMenu(); }
        const Overlays& getOverlays() const { return _overlays; }
        /** @brief 씬 뷰 HUD 박스를 반환합니다. 감시 값이 읽습니다. */
        const DebugHUDView& getHUDView() const { return _hudView; }
        /** @brief 격자가 마지막으로 그린 결과입니다. 감시 값 `Editor.Grid*` 와 자체 테스트가 읽습니다. */
        const EditorGridStats& getGridStats() const { return _canvasOverlay.getGridStats(); }
        /** @brief 시각화(`debug_draw` · 물리 셰이프 · 내비메시)가 마지막으로 그린 양입니다. 감시 값과 자체 테스트가 읽습니다. */
        const EditorVisualizerStats& getVisualizerStats() const { return _visualizerStats; }
        /** @brief 마지막 그리기에 모은 시각화 도형 값입니다. */
        const EditorVisualizerDrawList& getVisualizerDrawList() const { return _visualizerDrawList; }
        /** @brief 애셋 배치가 마지막으로 한 일(고스트 · 놓은 자리 · 거절)입니다. 감시 값 `Editor.Placement*` 가 읽습니다. */
        const EditorPlacementStats& getPlacementStats() const { return _assetPlacement.getStats(); }

        /** @brief 에디터 카메라가 @p target 을 반지름 @p radius 의 물체처럼 화면에 담도록 현재 방향 그대로 물러납니다. `frameSelected` 의 위치 버전입니다. */
        void framePoint( const float3& target, float32 radius ) { _camera.framePoint( target, radius ); }

        /** @brief 씬 뷰 카메라의 궤도 거리(m)입니다. 감시 값 `Editor.SceneViewOrbitDistance` 가 읽습니다. */
        float32 getCameraOrbitDistance() const { return _camera.getOrbitDistance(); }
        /** @brief 씬 뷰 카메라(위치 · 회전 · 직교 · 속도)를 새 에디터 세션이 시작하는 값으로 되돌립니다. 씬을 다시 열어도 카메라 값은 이어지므로 따로 되돌린다. */
        void resetCameraToDefault();
        /** @brief 씬 뷰 카메라를 위치 @p position, 회전 @p rotation(도, 피치 · 요 · 롤)에 놓습니다(개발 명령 `camera.set`). */
        void setCameraPose( const float3& position, const float3& rotation ) { _camera.setPose( position, rotation ); }
        /** @brief 툴바 설정을 반환합니다. 스냅, 시각화 켬과 끔 등이 있습니다. */
        const EditorViewportOverlayBars& getOverlayBars() const { return _overlayBars; }
        /** @brief 직교 보기이면 true 입니다. 키패드 7 은 위, 1 은 앞, 3 은 오른쪽이고, 5 는 직교와 원근을 전환합니다. */
        bool isOrthographicView() const { return _camera.isOrthographicView(); }
        /** @brief 씬 뷰를 최대화했으면 true 입니다(Shift+Space). */
        bool isMaximized() const { return _bMaximized == SW_TRUE; }
        /**
         * @brief 지난 그리기에서 오브젝트 @p objectID 의 아이콘 배지에 넘긴 글리프의 코드 포인트입니다(감시 값 `Editor.BillboardIcon`).
         *        그리지 않았거나 글이 한 글자가 아니면(무효 메모리를 읽은 쓰레기 문자열) 0 입니다.
         */
        [[nodiscard]] uint32 findDrawnBillboardGlyph( uint64 objectID ) const;

    private:
        /**
         * @class Picker
         * @brief 씬 뷰 캔버스의 피킹입니다. 이번 프레임에 그은 아이콘 배지를 먼저 보고 레이 피킹을 한다(`EditorViewportPickViewModel::tryGetUnderMouse`).
         * @details `EditorViewportClient` 가 값 멤버로 들고 시각화 그리기 뒤에 부릅니다(배지 화면 자리가 이번 프레임 값이다). 입력은 값(`EditorViewportPickInput`)만 받는다.
         */
        class Picker
        {
        public:
            Picker();

            /**
             * @brief 캔버스를 왼쪽 단추로 눌렀으면 마우스 아래 오브젝트를 선택하고, 빈 곳이면 선택을 비우고 상자 선택을 시작합니다. 기즈모 위나 Alt 중이면 하지 않습니다.
             * @details Ctrl 은 그 오브젝트를 넣고 빼고(Toggle), Shift 는 더한다(Add) — 언리얼 뷰포트와 같다. 수정 키가 있으면 빈 곳을 눌러도 선택을 비우지 않는다.
             */
            void processClick( const EditorViewportPickInput& input, bool bCanvasClicked, bool bGizmoBusy );
            /**
             * @brief 호버 오브젝트를 정합니다. 마우스가 움직였을 때만 피킹하며 프레임당 많아야 한 번입니다.
             * @param bGizmoBusy `EditorViewportGizmo::isMouseOverDrawnGizmo` 입니다.
             */
            void processHover( const EditorViewportPickInput& input, bool bCanvasHovered, bool bGizmoBusy );

            /**
             * @brief 빈 곳에서 시작한 왼쪽 끌기를 상자 선택으로 다룹니다. 끄는 동안 상자를 그리고, 떼면 상자에 걸친 오브젝트를 고릅니다(`EditorViewportPickViewModel::selectInRect`).
             * @details 유니티 씬 뷰 · Godot 3D 뷰의 끌기 선택과 같다(언리얼은 Ctrl+Alt 끌기).
             */
            void processMarquee( const EditorViewportPickInput& input, ImDrawList* pDrawList );

            /** @brief 마우스 아래의 오브젝트 id 입니다. 호버 강조에 쓰며, 없거나 막혀 있으면 0 입니다. */
            uint64 getHoveredObjectID() const { return _hoveredObjectID; }

            /** @brief 마우스 아래 오브젝트를 찾습니다. 클릭 선택 · 호버 · 우클릭 메뉴가 함께 씁니다. 마우스가 캔버스 밖이면 false 입니다. */
            [[nodiscard]] static bool tryGetObjectUnderMouse( const EditorViewportPickInput& input, EditorViewportPickHit& outHit );

        private:
            uint64        _hoveredObjectID;    ///< 마우스 아래 오브젝트. 0 이면 없다
            Duration      _hoverPickDuration;  ///< 마지막 호버 피킹에 걸린 시간
            float64       _lastHoverPickTime;  ///< 그 피킹을 한 ImGui 시각(초)
            float2        _hoverMousePosition; ///< 마지막으로 호버 피킹한 마우스 위치. 그대로이면 다시 찾지 않는다
            float2        _marqueeStart;       ///< 상자 선택을 시작한 화면 위치
            SelectionMode _marqueeMode;        ///< 상자 선택의 모드(누를 때의 수정 키)
            uint8         _bMarqueeArmed : 1;  ///< 빈 곳을 눌러 상자 선택을 기다리는 중(끌기 문턱을 넘으면 상자가 보인다)
        };

        /**
         * @class AssetPlacement
         * @brief 씬 뷰에 끌어 온 애셋을 표면 위에 놓습니다. 표면 찾기 · 놓기 · 열기는 `EditorPlacementDrag`(Model), 이 클래스는 끌기 페이로드 · 회전 키 · 고스트 그리기 · 통계다.
         * @details 놓을 수 없는 종류(씬 · 머티리얼 …)는 고스트가 "놓으면 연다" 고 알리고 놓을 때 연다. Play 중에는 배치를 거절한다. 놓을 자리 강조는 이 캔버스 하나뿐이다.
         *          끄는 동안 회전 키로 위 축 둘레를 돌려 놓을 수 있다(하우징 · 건설 게임의 놓기 전 회전 — 언리얼 · 유니티는 놓은 뒤 기즈모로 돌린다). 고스트가 앞쪽 화살표와 각도를 보인다.
         */
        class AssetPlacement
        {
        public:
            AssetPlacement();

            /**
             * @brief 이번 프레임의 끌기를 처리합니다. 캔버스 위로 끌려 온 애셋은 고스트를 그리고, 놓였으면 만들거나 엽니다. 캔버스 이미지를 그린 창 안에서 부른다.
             * @param viewProj 캔버스 이미지를 그린 카메라의 뷰-투영 행렬입니다.
             */
            void process( ImDrawList* pDrawList, const float2& canvasPosition, const float2& canvasSize, const float4x4& viewProj, const EditorViewportOverlayBars& overlayBars );
            /** @brief 마지막으로 한 일입니다. */
            const EditorPlacementStats& getStats() const { return _stats; }

        private:
            /** @brief 놓일 자리 고리 · 법선 · 글을 그립니다. */
            void drawGhost( ImDrawList* pDrawList, const float2& canvasPosition, const float2& canvasSize, const float4x4& viewProj, const string& assetPath, const EditorPlacementGhost& ghost ) const;
            /** @brief 회전 키(입력 맵 `viewport.placementRotate` · `viewport.placementRotateBack`)를 읽어 끄는 동안의 회전(`_stats._yaw`)을 돌립니다. */
            void updateDragYaw();

        private:
            EditorPlacementDrag  _drag; ///< 끌기 한 번의 놓기(Model — 끄는 동안 정적 물리 사본을 든다)
            EditorPlacementStats _stats;
        };

        /** @brief 비행 중이 아닐 때의 단축키를 처리합니다. W, E, R 은 기즈모 모드(Q 와 Space 는 순환), 키패드는 직교 보기, Shift+Space 는 최대화입니다. */
        void processShortcutKeys();
        /** @brief 씬 뷰 최대화를 켜고 끕니다. 다른 패널을 닫았다가 직전 배치를 복원하며, 유니티의 Shift+Space 에 해당합니다. */
        void toggleMaximize();
        /**
         * @brief 우클릭 메뉴를 엽니다. 캔버스를 오른쪽 단추로 누르고 끌지 않고 놓았을 때, 등록된 Viewport 항목이 있을 때만 엽니다.
         * @details 오른쪽 단추를 끌면 비행 · 궤도 줌이므로 메뉴를 열지 않는다(언리얼 뷰포트와 같다). 연 순간의 맞은 오브젝트와 바닥 교점을 담아 둔다.
         */
        void processContextMenu( const EditorViewportPickInput& pickInput, bool bCanvasHovered );

    private:
        EditorViewportOverlayBars      _overlayBars;
        EditorViewportOverlayViewState _toolbarState;            ///< 오버레이 바가 이번 프레임에 보일 편집 상태 값(`drawOverlays` 가 모은다)
        float32                        _canvasHeight;            ///< 지난 `draw` 의 캔버스 높이(픽셀). 아직 그리지 않았으면 0 이고 팬은 쉰다
        float32                        _orientationCubeTopInset; ///< 지난 `draw` 에서 방향 큐브를 놓은 위 여백(HUD 높이) — 클릭 선택 전에 손잡이를 맞출 때 쓴다
        EditorViewportCamera           _camera;                  ///< 씬 뷰 카메라 값과 비행 · 궤도 · 북마크 입력
        Picker                         _picker;                  ///< 클릭 선택과 호버
        PROPERTY( NoSave )
        EditorViewportGizmo                     _gizmo;                    ///< 트랜스폼 기즈모(View — 스냅샷을 그리고 명령을 낸다. 자체 테스트가 개발 구성 칸으로 읽는다)
        EditorGizmoViewModel                    _gizmoViewModel;           ///< 기즈모 명령의 적용과 그 되돌리기(Model)
        EditorGizmoViewState                    _gizmoState;               ///< 기즈모가 이번 프레임에 그릴 대상 스냅샷
        EditorViewportGuides                    _canvasOverlay;            ///< 격자, 자, 방향 큐브
        Overlays                                _overlays;                 ///< 씬 뷰 위의 오버레이 바 목록
        EditorDebugHUDViewModel                 _hudModel;                 ///< HUD 박스의 섹션 줄(4 Hz 로 다시 적는다)
        DebugHUDView                            _hudView;                  ///< 오른쪽 위의 HUD 박스(그 줄을 그린다)
        EditorVisualizerStats                   _visualizerStats;          ///< 시각화가 마지막으로 그린 양(그리기 인자로 시각화에 넘긴다)
        EditorVisualizerDrawList                _visualizerDrawList;       ///< 이번 프레임에 모은 시각화 도형 값(모으기 → 그리기, 프레임마다 다시 쓴다)
        vector<EditorVisualizerScreenBillboard> _listScreenBillboard;      ///< 이번 프레임에 그은 아이콘 배지의 화면 자리(피커가 레이 피킹보다 먼저 본다)
        AssetPlacement                          _assetPlacement;           ///< 끌어 온 애셋의 고스트 · 표면 배치(끄는 동안 정적 물리 사본을 든다)
        uint64                                  _contextMenuObjectID;      ///< 우클릭 메뉴를 연 순간 맞은 오브젝트 id. 0 이면 빈 곳. 메뉴가 열린 동안 프레임마다 다시 찾는다
        float3                                  _contextMenuWorldPosition; ///< 우클릭 메뉴를 연 순간의 바닥 평면 교점
        uint8                                   _bContextMenuHasWorldPosition : 1;
        uint8                                   _bMaximized                   : 1;
        [[maybe_unused]] uint8                  _reserved                     : 7;
    };
} // namespace sw::editor
