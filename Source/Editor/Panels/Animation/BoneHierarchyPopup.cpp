/**
 * @file BoneHierarchyPopup.cpp
 * @brief 본 계층을 보여 주는 플로팅 팝업입니다(EditorPopup 구현). 줄은 `BoneHierarchyViewModel::gather` 가 모으고 이 팝업은 그리기만 합니다(MVVM 계약).
 * @details 열기 · 닫기는 팝업 관리자(`EditorPopupSubsystem::openPopup( kPopupID )`)가 한다 — 팝업마다 같은 일을 하는 정적 창구를 두지 않는다.
 */
#include "pch.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/GUI/EditorPopup.h"
#include "Editor/Common/GUI/Popup/EditorPopupSubsystem.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Panels/Animation/Model/BoneHierarchyViewModel.h"

#include "Engine/Localization/LocalizedText.h"
#include "Engine/Localization/TextFormatter.h"

#include <imgui.h>

namespace sw::editor
{
    /**
     * @class BoneHierarchyPopup
     * @brief 선택한 오브젝트의 본 · 계층 구조를 확인하는 플로팅 팝업입니다.
     */
    class BoneHierarchyPopup : public EditorPopup
    {
    public:
        /** @brief 팝업 매니저에서 이 팝업을 찾는 id 입니다. */
        static constexpr const utf8* kPopupID = "BoneHierarchy";

        BoneHierarchyPopup();
        ~BoneHierarchyPopup() override = default;

        // ------------------------------------------------------------------------------
        // EditorPopup 구현
        // ------------------------------------------------------------------------------
        const utf8* getPopupID() const override { return kPopupID; }
        const utf8* getPopupTitle() const override { return "Hierarchy / Skeleton View"; }

    protected:
        void drawContent( bool& inoutKeepOpen ) override;

    private:
        /** @brief 펴 둔 줄로 트리를 그립니다. 접힌 오브젝트 아래 줄은 건너뜁니다. */
        void drawTree();

    private:
        BoneHierarchyViewModel _viewModel;
        BoneHierarchyViewState _viewState; ///< 프레임마다 `gather` 가 채운다
    };

    SW_EDITOR_POPUP( BoneHierarchyPopup, 300 );

    BoneHierarchyPopup::BoneHierarchyPopup()
        : EditorPopup{ false }
        , _viewModel{}
        , _viewState{}
    {
    }

    void BoneHierarchyPopup::drawContent( bool& inoutKeepOpen )
    {
        const EditorChromeScope panel = EditorChrome::beginPanel( getPopupTitle(), &inoutKeepOpen );
        if ( panel.isVisible() == false )
            return;

        _viewModel.gather( _viewState );
        if ( _viewState._content == BoneHierarchyContent::NothingSelected )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdCommon", "NothingSelected" ) );
            return;
        }

        ImGui::TextUnformatted( SW_LOCKEYFORMAT( "EdFormat", "SelectedObject", TextArgumentList().addText( "name", _viewState._selectedName.c_str() ) ).c_str() );
        ImGui::Separator();

        switch ( _viewState._content )
        {
            case BoneHierarchyContent::Tree:
                drawTree();
                break;
            case BoneHierarchyContent::ObjectNotFound:
                EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdCommon", "BoneObjectNotFound" ) );
                break;
            case BoneHierarchyContent::NoActiveScene:
            case BoneHierarchyContent::NothingSelected:
                EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdCommon", "NoActiveScene" ) );
                break;
        }
    }

    void BoneHierarchyPopup::drawTree()
    {
        constexpr uint32            kNoSkip = UINT32_MAX;
        vector<EditorTreeNodeScope> listOpenNode;        // 연 오브젝트 노드(깊이만큼). 빼면 그 노드가 닫힌다
        uint32                      skipDepth = kNoSkip; // 접힌 오브젝트의 깊이 — 그보다 깊은 줄은 건너뛴다
        for ( const BoneHierarchyRow& row : _viewState._listRow )
        {
            if ( skipDepth != kNoSkip && row._depth > skipDepth )
                continue;
            skipDepth = kNoSkip;
            while ( listOpenNode.size() > row._depth )
            {
                listOpenNode.pop_back();
            }

            // 펼침은 ImGui 가 오브젝트 id 아래의 노드 id 로 기억한다.
            const void* const pRowID = reinterpret_cast<void*>( static_cast<uintptr_t>( row._id ) );
            if ( row._bComponent != SW_FALSE )
            {
                const EditorIDScope idScope( pRowID );
                EditorTreeNodeDesc  desc{ EditorTreeNodeShape::Node, row._name.c_str(), EditorTreeNodeFlags::SpanAvailWidth, "##row" };
                desc._bLeaf = true;
                (void)EditorWidgets::drawTreeNode( desc );
                continue;
            }
            EditorTreeNodeDesc desc{ EditorTreeNodeShape::Node, row._name.c_str(), EditorTreeNodeFlags::OpenOnArrow | EditorTreeNodeFlags::DefaultOpen, "##row" };
            desc._bLeaf = row._bHasChildren == SW_FALSE;
            // id 범위는 노드를 그린 직후에 끝난다(전부터 이 차례다) — 자식 줄의 id 가 바뀌지 않게 그대로 둔다.
            EditorTreeNodeScope node = [&desc, pRowID]()
            {
                const EditorIDScope idScope( pRowID );
                return EditorWidgets::drawTreeNode( desc );
            }();
            if ( node.isOpen() )
                listOpenNode.push_back( std::move( node ) ); // 잎도 쌓는다(깊이를 넣지 않아 빼도 닫을 것이 없다) — 형제 줄이 같은 깊이로 맞는다
            else
                skipDepth = row._depth;
        }
    }
} // namespace sw::editor
