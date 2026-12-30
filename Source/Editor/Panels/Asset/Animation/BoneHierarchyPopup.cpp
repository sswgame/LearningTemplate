/**
 * @file BoneHierarchyPopup.cpp
 * @brief 본 계층을 보여 주는 플로팅 팝업입니다(EditorPopup 구현). 줄은 `BoneHierarchyViewModel::gather` 가 모으고 이 팝업은 그리기만 합니다(MVVM 계약).
 * @details 열기 · 닫기는 팝업 관리자(`EditorPopupSubsystem::openPopup( kPopupID )`)가 한다 — 팝업마다 같은 일을 하는 정적 창구를 두지 않는다.
 */
#include "pch.h"

#include "Editor/Panels/Asset/Animation/Model/BoneHierarchyViewModel.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/EditorPopup.h"
#include "Editor/Shell/GUI/Popup/EditorPopupSubsystem.h"
#include "Editor/Shell/GUI/Theme/EditorThemeUtil.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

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
        void drawContent( bool& inoutbKeepOpen ) override;

    private:
        /** @brief 펴 둔 줄 가운데 화면에 보이는 것만 그립니다. 접은 것은 ViewModel 에 알립니다. */
        void drawTree();

    private:
        static constexpr float32 kRootIndent = 0.001f; ///< 들여쓰기 0 은 ImGui 가 기본 폭으로 읽어 깊이 0 에도 주는 값

        BoneHierarchyViewModel        _viewModel;
        BoneHierarchyViewModel::State _viewState; ///< 프레임마다 `gather` 가 채운다
    };

    SW_EDITOR_REGISTER( EditorPopupRegistration, BoneHierarchyPopup, { BoneHierarchyPopup::kPopupID, 300 }, &EditorExtensionRegistration::makeExtension<BoneHierarchyPopup> );

    BoneHierarchyPopup::BoneHierarchyPopup()
        : EditorPopup{ false }
        , _viewModel{}
        , _viewState{}
    {
    }

    void BoneHierarchyPopup::drawContent( bool& inoutbKeepOpen )
    {
        const ScopedEditorChrome panel = EditorChrome::beginPanel( getPopupTitle(), &inoutbKeepOpen );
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
        const float32     indentWidth = SW_THEME_METRIC( "Spacing", "Indent" ) * SW_THEME_METRIC( "Layout", "Density" ); // 논리 px(스타일 IndentSpacing 의 DPI 곱하기 전 값)
        EditorVirtualList list( static_cast<int32>( _viewState._listRow.size() ) );
        while ( list.step() )
        {
            for ( int32 rowIndex = list.getBegin(); rowIndex < list.getEnd(); ++rowIndex )
            {
                const BoneHierarchyRow&  row         = _viewState._listRow[static_cast<size_t>( rowIndex )];
                const ScopedEditorChrome indentScope = EditorChrome::beginIndent( EditorPx{ indentWidth * static_cast<float32>( row._depth ) + kRootIndent } );

                // 컴포넌트 id 와 오브젝트 id 는 겹칠 수 있어 노드 id 글을 나눈다
                const ScopedEditorID        idScope( reinterpret_cast<void*>( static_cast<uintptr_t>( row._id ) ) );
                const bool                  bComponent = row._bComponent != SW_FALSE;
                EditorWidgets::TreeNodeDesc desc{ EditorTreeNodeType::Node, row._name.c_str(), EditorTreeNodeFlags::SpanAvailWidth | EditorTreeNodeFlags::NoPushOnOpen, bComponent ? "##component" : "##object" };
                desc._bLeaf = bComponent || row._bHasChildren == SW_FALSE;
                if ( desc._bLeaf == false )
                {
                    desc._flags   = desc._flags | EditorTreeNodeFlags::OpenOnArrow;
                    desc._setOpen = row._bExpanded != SW_FALSE;
                }
                const ScopedEditorTreeNode node = EditorWidgets::drawTreeNode( desc );
                if ( desc._bLeaf == false && node.isOpen() != ( row._bExpanded != SW_FALSE ) )
                    _viewModel.setExpanded( row._id, node.isOpen() ); // 줄은 다음 `gather` 가 다시 편다
            }
        }
    }
} // namespace sw::editor
