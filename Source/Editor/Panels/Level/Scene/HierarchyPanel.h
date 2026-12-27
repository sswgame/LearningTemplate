/**
 * @file HierarchyPanel.h
 * @brief 씬 GameObject / Component 계층 창입니다(View — 값은 `HierarchyViewModel` 이 모은다, `docs/agents/EditorUI.md` MVVM).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/String/fixed_string.h"

#include "Editor/Common/GUI/Panel/EditorPanel.h"
#include "Editor/Panels/Level/Scene/Model/HierarchyViewModel.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    class ScopedEditorTreeNode;

    /** @brief 활성 씬의 오브젝트 아웃라이너 */
    REFLECT( DevOnly )
    class HierarchyPanel : public EditorPanel
    {
    public:
        REFLECT_BODY( DevOnly );
        /** @brief 패널 id 입니다. 등록(`SW_EDITOR_PANEL`)과 조회(`EditorPanelCollectionSubsystem::findPanel<…>` · `setPanelOpen<…>`)가 모두 이 상수에서 온다. */
        static constexpr const utf8* kPanelID = "hierarchy";
        /** @brief 창 제목입니다(ImGui 창 이름 — 자체 테스트가 창을 찾을 때 이 상수를 쓴다). */
        static constexpr const utf8* kPanelTitle = "Hierarchy";

        HierarchyPanel();
        ~HierarchyPanel() override; ///< .cpp 에 둔다 — 멤버 `vector<ScopedEditorTreeNode>` 의 형식은 거기서만 온전하다

        // ------------------------------------------------------------------------------
        // 1) EditorPanel — 제목/그리기
        // ------------------------------------------------------------------------------
        /** @brief 창 제목을 반환합니다. */
        const utf8*    getPanelTitle() const override { return kPanelTitle; }
        EditorDockSlot getDefaultDockSlot() const override { return EditorDockSlot::Left; }

        /** @brief 검색 필드의 글을 바꿉니다. 다음 프레임의 트리가 이 필터로 그려집니다(에디터 자체 테스트가 사람 대신 칩니다). */
        void setFilterText( string_view filterText ) { _filterBuffer = filterText; }
        /** @brief 마지막으로 그린 프레임에 필터를 지난 루트 오브젝트 수입니다(서브트리 중 하나라도 맞으면 그 루트가 보인다). */
        uint32 getVisibleRootCount() const { return _state._visibleRootCount; }
        /** @brief 검색 필드의 지금 글입니다(에디터 자체 테스트가 타이핑이 닿았는지 본다). */
        string_view getFilterText() const { return _filterBuffer.view(); }
        /** @brief 마지막 프레임에 실제로 그린 루트 수입니다(화면 밖의 행은 빈 공간만 두고 세지 않는다). */
        uint32 getDrawnRootCount() const { return _drawnRootCount; }
        /** @brief 마지막 프레임에 그린 마지막 루트의 오브젝트 id 입니다(없으면 0). */
        uint64 getLastDrawnRootID() const { return _lastDrawnRootID; }

        /** @brief 이 창이 든 ViewModel 입니다(맥락 메뉴 · 단축키 명령이 창을 찾아 고친다). */
        HierarchyViewModel& editViewModel() { return _viewModel; }
        /** @brief 이 창이 든 ViewModel 입니다(감시 값이 읽는다). */
        const HierarchyViewModel& getViewModel() const { return _viewModel; }

    protected:
        /** @brief Hierarchy UI를 그립니다. */
        void drawContent() override;

    private:
        /** @brief 생성 버튼과 검색창이 있는 위쪽 막대를 그립니다. */
        void drawToolbar();
        /** @brief 모은 행을 그립니다. 화면 밖의 행은 같은 높이의 빈 공간으로 합치고, 펼친 행은 트리 깊이를 엽니다. */
        void drawRows( const HierarchyRowMetrics& stride );
        /** @brief 오브젝트 행 하나(눈 · 자물쇠 토글, 트리 노드, 배지, 이름 바꾸기, 맥락 메뉴, 끌어 놓기)를 그립니다. 돌려준 범위가 열린 노드의 깊이를 든다. */
        ScopedEditorTreeNode drawObjectRow( const HierarchyRowEntry& entry );
        /** @brief 씬 컴포넌트 행 하나를 그립니다. 돌려준 범위가 열린 노드의 깊이를 든다. */
        ScopedEditorTreeNode drawSceneComponentRow( const HierarchyRowEntry& entry );
        /** @brief 씬 컴포넌트가 아닌 컴포넌트 행 하나를 그립니다. */
        void drawComponentRow( const HierarchyRowEntry& entry );
        /** @brief 이 행에서 이름을 바꾸는 입력 칸입니다. 엔터나 포커스를 잃으면 확정하고 Esc 는 취소합니다. */
        void drawInlineRename( const HierarchyRowEntry& entry );
        /** @brief 트리 아래 빈 영역의 드래그 앤 드롭 대상, 단축키, 우클릭 메뉴를 처리합니다. */
        void drawTreeEmptyArea();
        /** @brief 모두 선택 · 위아래 이동 단축키를 처리합니다(행 목록을 아는 이 창만의 액션). */
        void handleHierarchyShortcuts();

    private:
        HierarchyViewModel                      _viewModel;
        HierarchyViewState                      _state;              ///< 이번 프레임의 값(`HierarchyViewModel::gather` — 벡터 저장소를 재사용한다)
        vector<ScopedEditorTreeNode>            _listOpenNode;       ///< `drawRows` 가 지금 연 트리 노드(깊이만큼, 프레임 사이에 저장 공간을 다시 쓴다). 빼면 그 노드가 닫힌다
        vector<string>                          _listTypeFilterName; ///< 형식 필터 메뉴의 종류(메뉴를 열 때 모은다)
        uint64                                  _lastDrawnRootID;    ///< 마지막 프레임에 그린 마지막 루트(`getLastDrawnRootID`)
        fixed_string<constant::buffer::kMax128> _filterBuffer;
        string                                  _renameBuffer;          ///< 칸을 떠나기만 해도 확정하므로 이름 전체를 담는다(길이 상한 없음)
        uint32                                  _drawnRootCount;        ///< 마지막 프레임에 실제로 그린 루트 수(`getDrawnRootCount`)
        uint8                                   _bFocusRenameInput : 1; ///< 이름 바꾸기 칸에 다음 그리기에서 초점을 둔다(한 번)
        PROPERTY( Transient )
        uint8 _bSkipOffscreenRows : 1; ///< 화면 밖의 행을 빈 공간으로 둔다(기본 켬, 테스트가 개발 구성 칸으로 끈다)
    };
} // namespace sw::editor
