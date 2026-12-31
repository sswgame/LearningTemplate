/**
 * @file EditorDockLayout.h
 * @brief 에디터의 도크스페이스, 기본 레이아웃, imgui.ini 와 패널 가시성(windows.json)의 저장과 복원을 담당합니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Base/Job/EditorBackgroundJob.h"
#include "Editor/Base/Workspace/Layout/EditorPanelVisibility.h"

#include "Foundation/Reflection/ReflectionMacros.h"

struct ImGuiDockNode;

namespace sw
{
    struct float2;
} // namespace sw

namespace sw::editor
{
    /** @brief 기본 배치가 도크스페이스를 나누는 비율입니다(`ImGui::DockBuilderSplitNode` 에 차례로 넘긴다). */
    struct EditorDefaultDockSplit
    {
        float32 _leftRatio{ 0.0f };   ///< 작업 영역 폭 가운데 왼쪽 도크
        float32 _rightRatio{ 0.0f };  ///< 왼쪽을 뺀 나머지 폭 가운데 오른쪽 도크
        float32 _bottomRatio{ 0.0f }; ///< 좌우를 뺀 가운데 높이 가운데 아래 도크
    };

    /** @brief 메인 도크 레이아웃과 패널 가시성을 저장합니다. */
    REFLECT( DevReflect )
    class EditorDockLayout
    {
    public:
        REFLECT_BODY( DevReflect );
        EditorDockLayout();

        /** @brief State/Editor 아래의 imgui.ini 와 windows.json 경로를 정합니다. */
        void initializePersistencePaths();
        /**
         * @brief 저장된 imgui.ini 를 읽고 ImGui 의 자동 파일 저장을 끕니다. 첫 `NewFrame` 앞에서 한 번 부릅니다.
         * @details ImGui 에 파일 이름을 주면 창을 옮기거나 여닫은 뒤 `IniSavingRate`(5 초)마다 `NewFrame` 안에서 파일을 쓴다. 쓰기는 `saveChangedImGuiLayout` 이 워커에 낸다.
         */
        void loadImGuiLayout() const;
        /** @brief ImGui 가 배치를 저장할 때라고 알렸으면(`WantSaveIniSettings`) 그 글을 워커 잡으로 imgui.ini 에 씁니다. `NewFrame` 뒤에 프레임마다 부릅니다. */
        void saveChangedImGuiLayout();
        /** @brief windows.json 에서 패널 열림 상태를 복원합니다. */
        void loadPanelVisibility();
        /** @brief 패널 가시성과 ImGui 도크 레이아웃을 저장합니다. */
        void save();
        /** @brief 메인 도크스페이스를 열고, 비어 있으면 기본 레이아웃을 적용합니다. */
        void beginDockspace();
        /** @brief 다음 프레임에 기본 도크 레이아웃을 다시 적용합니다. */
        void requestResetDefault();
        /** @brief 적용할 배치(첫 적용 · 기본 배치 다시 만들기 · 이름 붙인 레이아웃 · 앞 탭 고르기)가 아직 남았으면 true 입니다(`EditorWaitStable`). */
        [[nodiscard]] bool isApplyPending() const { return _bApplied == SW_FALSE || _bLayoutPending == SW_TRUE || _bFrontTabPending == SW_TRUE; }
        /**
         * @brief 기본 배치를 막 만들었으면 가운데 영역의 Scene 탭을 앞으로 가져옵니다. 패널을 모두 그린 뒤 프레임마다 호출합니다.
         * @details ImGui 는 새로 붙은 탭 중 마지막 것을 고르고, 처음 나타난 창에 포커스를 준다. 그래서 열린 채 시작하는 도구 패널(Prefab Overrides)이
         *          같은 영역에 붙으면 그 탭이 앞에 서고 씬 뷰는 그려지지 않는다. Scene 탭이 실제로 선택될 때까지 최대 몇 프레임 동안 포커스를 준다.
         */
        void updateDefaultTabSelection();

        /**
         * @brief 현재 도킹 배치와 패널 가시성을 이름 붙인 레이아웃으로 저장합니다(`EditorLayoutStore`).
         * @param folder 비우면 기본 폴더(`State/Editor/Layouts`)를 씁니다.
         */
        [[nodiscard]] bool saveNamedLayout( string_view name, const AbsolutePath& folder = {} );
        /**
         * @brief 이름 붙인 레이아웃을 다음 프레임 시작에 적용하도록 요청합니다. 파일이 없으면 false 입니다.
         * @details ImGui 설정은 프레임 밖(`NewFrame` 앞)에서 읽어야 이미 있는 창과 도킹 노드에 적용되므로 `applyPendingNamedLayout` 이 한다.
         */
        [[nodiscard]] bool requestLoadNamedLayout( string_view name, const AbsolutePath& folder = {} );
        /** @brief 요청된 레이아웃을 적용합니다. `ImGui::NewFrame` 앞에서 호출합니다. */
        void applyPendingNamedLayout();

        /** @brief `-gv_editorOpenPanel=all` 로 등록된 패널을 전부 떠 있는 창으로 여는 중이면 true 입니다. */
        static bool isOpeningAllPanels();

        /** @brief 메인 뷰포트를 덮는 도크스페이스의 루트 노드입니다. 없으면 nullptr 입니다(배치 검사 — 시나리오 단계 `EditorExpectDockLayout` · 자체 테스트가 읽는다). */
        [[nodiscard]] static const ImGuiDockNode* findMainDockspace();
        /** @brief @p pNode 아래의 보이는 잎 노드(패널이 붙는 영역)를 @p outListLeaf 에 더합니다. 보이지 않는 가지는 건너뜁니다. */
        static void collectVisibleLeaves( const ImGuiDockNode* pNode, vector<const ImGuiDockNode*>& outListLeaf );

    private:
        /** @brief imgui.ini 한 번 쓰기의 입력입니다. 글은 UI 스레드가 뜬 사본이라 워커가 ImGui 를 보지 않는다. */
        struct ImGuiLayoutWrite
        {
            AbsolutePath _path{};
            string       _text{};
        };

        /** @brief 워커 잡의 본문이자 종료 저장의 쓰기입니다. 종료 신호가 와도 쓴다(쓰지 않으면 마지막 배치를 잃는다). */
        [[nodiscard]] static optional<bool> writeImGuiLayout( const ImGuiLayoutWrite& write, const StopToken& stopToken );
        /** @brief 저장된 배치를 읽고 쓰는 실행이면 true 입니다. 헤드리스(경로 없음)와 `isPanelOverrideActive` 는 아니다. */
        [[nodiscard]] bool isImGuiLayoutPersistent() const;
        /** @brief 지금 패널 가시성과 ImGui 설정 글 @p imguiINIText 를 이름 붙인 레이아웃으로 씁니다(`saveNamedLayout` 의 파일 절반). */
        [[nodiscard]] bool storeNamedLayout( string_view name, const AbsolutePath& folder, string_view imguiINIText ) const;
        /** @brief 패널 가시성을 windows.json 에 씁니다(`save` 의 절반). 시작 스위치가 정한 가시성은 쓰지 않는다. */
        void savePanelVisibility() const;
        /** @brief 기본 배치를 짓습니다. 작업 영역이 나눌 수 없게 작으면 아무것도 하지 않고 false 입니다(`computeDefaultDockSplit`). */
        [[nodiscard]] bool applyDefaultDockLayout( uint32 dockspaceID );
        /**
         * @brief 메인 뷰포트 크기가 바뀌었으면 도크 트리의 기준 크기(SizeRef)를 같은 비율로 맞춥니다. `DockSpaceOverViewport` 앞에서 호출합니다.
         * @details ImGui 는 중앙 노드 옆 노드에 마지막 픽셀 크기(SizeRef)를 그대로 주고 나머지를 중앙에 준다. 그대로 두면 창을 줄일 때 옆 패널은
         *          그대로이고 중앙(게임 뷰) 쪽이 최소 폭으로 눌린다.
         */
        void scaleDockSizeToViewport( uint32 dockspaceID );
        /**
         * @brief `-gv_editorOpenPanel` 이 시작할 때 열 패널을 정하고 있으면 true 입니다. 값은 `all` 이거나 패널 id 입니다.
         * @details 그동안은 저장된 레이아웃을 읽지도 쓰지도 않는다. 한 번 준 스위치가 다음 실행의 레이아웃으로 굳지 않게 하기 위해서다.
         *          헤드리스 셸은 저장 경로를 정하지 않아(`initializePersistencePaths` 를 부르지 않는다) 이 스위치와 무관하게 저장소가 없다.
         */
        bool isPanelOverrideActive() const;
        /**
         * @brief 도크스페이스 크기 @p dockspaceSize(화면 픽셀)를 기본 배치로 나눌 비율입니다. 글자 칸 @p textCellSize(숫자 "0" 의 폭 · 줄 높이)가 도크의 최소 폭 · 아래 도크 높이를 정한다.
         * @details 최소화한 창처럼 나눌 수 없게 작은 영역은 없음이다 — 0 으로 나누면 NaN 비율이 도크 트리에 굳고 첫 적용이 끝난 것으로 남았다. 부르는 쪽은 적용을 다음 프레임으로 미룬다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static optional<EditorDefaultDockSplit> computeDefaultDockSplit( const float2& dockspaceSize, const float2& textCellSize );

    private:
        PROPERTY( NoSave )
        AbsolutePath                                _imguiINIPath;
        AbsolutePath                                _panelVisibilityPath;
        string                                      _pendingLayoutINI; ///< 다음 프레임 시작에 적용할 레이아웃의 ImGui 설정 문자열
        EditorPanelVisibility                       _pendingLayoutVisibility;
        EditorBackgroundJob<ImGuiLayoutWrite, bool> _layoutWriteJob;      ///< 도는 imgui.ini 쓰기. 하나가 끝나야 다음을 낸다(같은 파일)
        float32                                     _lastDockspaceWidth;  ///< 마지막으로 비율을 맞춘 도크스페이스 크기다. 0 이면 다음 프레임이 저장된 크기에서 시작한다
        float32                                     _lastDockspaceHeight; ///< 위와 같다(세로)
        uint8                                       _frontTabFrameCount;  ///< 기본 배치 뒤에 영역마다의 앞 탭(Scene · Output Log)을 앞으로 가져오려고 포커스를 준 프레임 수
        uint8                                       _bLayoutPending   : 1;
        uint8                                       _bApplied         : 1;
        uint8                                       _bResetDefault    : 1; ///< 다음 적용이 저장된 배치가 있어도 기본 배치로 다시 만든다(Reset Default Layout)
        uint8                                       _bFrontTabPending : 1; ///< 기본 배치를 만들었고 영역마다의 앞 탭이 아직 선택되지 않았다(`updateDefaultTabSelection`)
        [[maybe_unused]] uint8                      _reserved         : 4;
    };
} // namespace sw::editor
