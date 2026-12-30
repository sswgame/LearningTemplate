/**
 * @file DeclaredNameCombo.cpp
 * @brief 선언된 이름 칸(`TagID` · `FlagName`)의 그리기 확장과, 그 칸 · CallInEditor 인자 입력란이 함께 쓰는 콤보(`DeclaredNameCombo`)입니다. 태그는 나무, 플래그는 목록이다.
 * @details 글로 치는 칸은 표에 없는 이름을 넣어 볼 수 있어 읽기에서야 오류가 났다. 고르는 목록이 곧 표라서 선언되지 않은 이름은 칸에 들어가지 않는다.
 *          속성 칸의 값은 모델에 글로 넣어(`setPropertyText`) 직렬화 처리기가 표로 다시 풀고 되돌리기 한 단계가 된다.
 */
#include "pch.h"

#include "Editor/Shell/Widget/PropertyGrid/DeclaredNameCombo.h"

#include "Core/Container/unordered_map.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/TagRegistry.h"

#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorVirtualList.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Shell/Widget/Model/EditorListFilter.h"
#include "Editor/Shell/Widget/PropertyGrid/IPropertyDrawer.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridLayout.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridViewModel.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridViewState.h"

#include "Engine/Gameplay/Behavior/FlagName.h"
#include "Engine/Gameplay/Behavior/FlagRegistry.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    template <typename TName>
    bool DeclaredNameCombo<TName>::draw( const utf8* pID, string_view current, TName& outPicked )
    {
        const uint32                           comboID = ImGui::GetID( pID );
        fixed_string<constant::buffer::kMax64> currentText; // 표시 글이라 길면 잘려도 된다(칸마다 프레임마다 힙 글을 짓지 않는다)
        currentText.assignTruncated( current );
        ImGui::SetNextItemWidth( -1.0f );
        const EditorWidgets::ScopedMenu combo = EditorWidgets::beginCombo( pID, current.empty() ? SW_LOCKEY( "EdCommon", "NoneChoice" ) : currentText.c_str() );
        if ( combo.isOpen() == false )
        {
            if ( _openID == comboID )
                _openID = constant::InvalidIndex::kUint32;
            return false;
        }
        const bool bOpenedNow = _openID != comboID;
        if ( bOpenedNow )
        {
            _openID = comboID;
            _search.clear();
            TName::Registry::collectAll( _listName );
            collectTree();
        }
        (void)EditorWidgets::drawSearchField( "##search", _search );
        bool bPicked = false;
        if ( EditorWidgets::drawSelectable( { SW_LOCKEY( "EdCommon", "NoneChoice" ), current.empty() } ) && current.empty() == false )
        {
            outPicked = TName{};
            bPicked   = true;
        }
        if ( _listName.empty() )
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EditorInspector", "NoDeclaredNames" ) );
        // 검색 글이 있으면 맞는 전체 이름의 목록이다 — 나무로 거르면 맞는 이름의 조상을 모두 펴야 하고, 목록은 `Ammo.Arrow` 처럼 자리까지 보인다.
        if ( _listTreeRow.empty() == false && _search.empty() )
        {
            const bool bTreePicked = drawTree( current, bOpenedNow, outPicked );
            return bPicked || bTreePicked;
        }
        const EditorListFilter filter{ _search.c_str() };
        _listShownIndex.clear();
        for ( uint32 index = 0; index < static_cast<uint32>( _listName.size() ); ++index )
        {
            if ( filter.matches( _listName[index].getString() ) )
                _listShownIndex.push_back( index );
        }
        EditorVirtualList virtualList( static_cast<int32>( _listShownIndex.size() ) ); // 선언 표는 수백 줄이 될 수 있다 — 보이는 줄만 그린다
        while ( virtualList.step() )
        {
            for ( int32 shownIndex = virtualList.getBegin(); shownIndex < virtualList.getEnd(); ++shownIndex )
            {
                const TName& name      = _listName[_listShownIndex[static_cast<size_t>( shownIndex )]];
                const utf8*  pName     = name.getString();
                const bool   bSelected = current == string_view( pName );
                if ( EditorWidgets::drawSelectable( { pName, bSelected } ) && bSelected == false )
                {
                    outPicked = name;
                    bPicked   = true;
                }
                EditorAutomationTags::recordFormat( "inspector.declaredname.choice.%#", pName );
            }
        }
        return bPicked;
    }

    template <typename TName>
    void DeclaredNameCombo<TName>::collectTree()
    {
        _listTreeRow.clear();
        if constexpr ( std::is_same_v<TName, TagID> )
        {
            const uint32                  count = static_cast<uint32>( _listName.size() );
            unordered_map<uint64, uint32> mapIndex; // 이름 id → `_listName` 자리
            mapIndex.reserve( count );
            for ( uint32 index = 0; index < count; ++index )
            {
                mapIndex.emplace( _listName[index].getID(), index );
            }
            // 뒤에서부터 넣어 자식 목록 · 뿌리 더미가 이름 역순이다 — 더미에서 꺼내면 이름순이 된다.
            vector<vector<uint32>> listChild( count );
            vector<uint32>         listDepth( count, 0 );
            vector<uint32>         listStack;
            for ( uint32 index = count; index > 0; --index )
            {
                const TName parent  = TName::Registry::getParent( _listName[index - 1] );
                const auto  itFound = parent.isValid() ? mapIndex.find( parent.getID() ) : mapIndex.end();
                if ( itFound == mapIndex.end() )
                    listStack.push_back( index - 1 ); // 뿌리(부모가 목록에 없으면 뿌리로 보인다)
                else
                    listChild[itFound->second].push_back( index - 1 );
            }
            _listTreeRow.reserve( count );
            while ( listStack.empty() == false )
            {
                const uint32 index = listStack.back();
                listStack.pop_back();
                const string_view fullName{ _listName[index].getString() };
                const size_t      lastDot = fullName.rfind( '.' );
                _listTreeRow.push_back( TreeRow{ _listName[index], listDepth[index], lastDot == string_view::npos ? 0u : static_cast<uint32>( lastDot + 1 ),
                                                 listChild[index].empty() == false } );
                for ( const uint32 child : listChild[index] )
                {
                    listDepth[child] = listDepth[index] + 1;
                    listStack.push_back( child );
                }
            }
        }
    }

    template <typename TName>
    bool DeclaredNameCombo<TName>::drawTree( string_view current, bool bRevealCurrent, TName& outPicked )
    {
        bool bPicked = false;
        if constexpr ( std::is_same_v<TName, TagID> )
        {
            const optional<TName>        currentName = bRevealCurrent ? TName::Registry::find( current ) : nullopt;
            constexpr uint32             kNoSkip     = constant::InvalidIndex::kUint32;
            vector<ScopedEditorTreeNode> listOpenNode;        // 연 노드(깊이만큼). 빼면 그 노드가 닫힌다
            uint32                       skipDepth = kNoSkip; // 접힌 노드의 깊이 — 그보다 깊은 줄은 건너뛴다
            for ( const TreeRow& row : _listTreeRow )
            {
                if ( skipDepth != kNoSkip && row._depth > skipDepth )
                    continue;
                skipDepth = kNoSkip;
                while ( listOpenNode.size() > row._depth )
                {
                    listOpenNode.pop_back();
                }
                // 노드는 화살표만 그리고(이름표 없음, 펼침은 ImGui 가 전체 이름 id 로 기억한다) 이름은 그 뒤의 고르기 줄이다.
                // 화살표 누름은 펴고 접기만 하고, 이름 누름은 고르고 콤보를 닫는다.
                const utf8*                 pName = row._name.getString();
                EditorWidgets::TreeNodeDesc desc{ EditorTreeNodeType::Node, "", EditorTreeNodeFlags::None, pName };
                desc._bLeaf                   = row._bHasChildren == false;
                const bool bAncestorOfCurrent = currentName.has_value() && currentName->getID() != row._name.getID() && currentName->isSubtagOf( row._name );
                if ( desc._bLeaf == false && bAncestorOfCurrent )
                    desc._setOpen = true; // 연 프레임에 한 번 — 지금 값까지 펴 보인다
                ScopedEditorTreeNode node = EditorWidgets::drawTreeNode( desc );
                ImGui::SameLine();
                const bool bSelected = current == string_view( pName );
                {
                    const ScopedEditorID rowID( pName ); // 부모와 자식의 마지막 마디가 같아도(`Ammo.Ammo`) 고르기 줄 id 가 겹치지 않게
                    if ( EditorWidgets::drawSelectable( { pName + row._leafOffset, bSelected } ) && bSelected == false )
                    {
                        outPicked = row._name;
                        bPicked   = true;
                    }
                }
                EditorAutomationTags::recordFormat( "inspector.declaredname.choice.%#", pName );
                if ( node.isOpen() )
                    listOpenNode.push_back( std::move( node ) ); // 잎도 쌓는다(깊이를 넣지 않아 빼도 닫을 것이 없다) — 형제 줄이 같은 깊이로 맞는다
                else
                    skipDepth = row._depth;
            }
        }
        return bPicked;
    }

    template class DeclaredNameCombo<TagID>;
    template class DeclaredNameCombo<FlagName>;

    namespace
    {
        /** @brief 선언된 이름 칸입니다. 위젯 하나가 그 형식의 행을 모두 그린다(콤보는 한 번에 하나만 열린다). */
        template <typename TName>
        class DeclaredNamePropertyDrawer final : public IPropertyDrawer
        {
        public:
            bool draw( const PropertyValueRow& row, PropertyGridViewModel& model ) override
            {
                const ScopedEditorID idScope( row._propName.c_str() );
                const utf8*          pCurrent = findCurrentName( row );
                if ( row._bReadOnly != SW_FALSE )
                {
                    ImGui::TextUnformatted( pCurrent );
                    return true;
                }
                TName picked{};
                if ( _combo.draw( "##name", string_view{ pCurrent }, picked ) == false )
                    return true;
                const string undoLabel = PropertyGridLayout::makeUndoLabel( row._label.c_str() );
                model.setPropertyText( row._rowID, picked.isValid() ? string{ picked.getString() } : string{}, undoLabel.c_str() );
                return true;
            }

        private:
            /** @brief 지금 값의 철자입니다. 내장 값 행(`TagID`)은 값 사본을, 글 행(`FlagName`)은 값 글을 읽는다. 빈 이름이면 빈 글입니다. 글은 선언 표나 행이 쥐어 이 프레임 동안 산다(칸마다 프레임마다 복사하지 않는다). */
            static const utf8* findCurrentName( const PropertyValueRow& row )
            {
                const TName* pValue = row._value.getStoredSize() == sizeof( TName ) ? row._value.getPointer<TName>() : nullptr;
                if ( pValue == nullptr )
                    return row._valueText.c_str();
                return pValue->isValid() ? pValue->getString() : "";
            }

        private:
            DeclaredNameCombo<TName> _combo{};
        };
    } // namespace

    SW_EDITOR_REGISTER( EditorPropertyDrawerRegistration, TagID, { "TagID", 0 }, &EditorExtensionRegistration::makeExtension<DeclaredNamePropertyDrawer<TagID>> );
    SW_EDITOR_REGISTER( EditorPropertyDrawerRegistration, FlagName, { FlagName::kTypeName, 0 }, &EditorExtensionRegistration::makeExtension<DeclaredNamePropertyDrawer<FlagName>> );
} // namespace sw::editor
