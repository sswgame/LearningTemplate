/**
 * @file DeclaredNamePropertyDrawer.cpp
 * @brief 선언된 이름 칸(`TagID` · `FlagName`)의 그리기 확장입니다. 등록 표에 선언된 이름 목록을 검색해 고른다(언리얼 GameplayTag 선택기 자리).
 * @details 글로 치는 칸은 표에 없는 이름을 넣어 볼 수 있어 읽기에서야 오류가 났다. 고르는 목록이 곧 표라서 선언되지 않은 이름은 칸에 들어가지 않는다.
 *          값은 모델에 글로 넣어(`setPropertyText`) 직렬화 처리기가 표로 다시 풀고 되돌리기 한 단계가 된다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/String/fixed_string.h"

#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/Model/EditorListFilter.h"
#include "Editor/Common/Widgets/PropertyGrid/IPropertyDrawer.h"
#include "Editor/Common/Widgets/PropertyGrid/Model/PropertyGridLayout.h"
#include "Editor/Common/Widgets/PropertyGrid/Model/PropertyGridViewModel.h"
#include "Editor/Common/Widgets/PropertyGrid/Model/PropertyGridViewState.h"

#include "Engine/Behavior/FlagName.h"
#include "Engine/Behavior/FlagRegistry.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        /**
         * @class DeclaredNamePropertyDrawer
         * @brief 선언 표 `TName::Registry` 의 이름을 콤보에서 고릅니다. 목록은 콤보를 연 프레임에 한 번 모은다(열려 있는 동안 표가 바뀌지 않는다).
         * @details 위젯 하나가 그 형식의 행을 모두 그리므로 연 행을 기억한다(`CatalogKeyProperty` 와 같은 꼴).
         */
        template <typename TName>
        class DeclaredNamePropertyDrawer final : public IPropertyDrawer
        {
        public:
            bool draw( const PropertyValueRow& row, PropertyGridViewModel& model ) override
            {
                const EditorIDScope idScope( row._propName.c_str() );
                const string        current = findCurrentName( row );
                if ( row._bReadOnly != SW_FALSE )
                {
                    ImGui::TextUnformatted( current.c_str() );
                    return true;
                }
                const string undoLabel = PropertyGridLayout::makeUndoLabel( row._label.c_str() );
                ImGui::SetNextItemWidth( -1.0f );
                const EditorMenuScope combo = EditorWidgets::beginCombo( "##name", current.empty() ? "(none)" : current.c_str() );
                if ( combo.isOpen() == false )
                {
                    if ( _openRowID == row._rowID )
                        _openRowID = constant::invalid_index::kUint32;
                    return true;
                }
                if ( _openRowID != row._rowID )
                {
                    _openRowID = row._rowID;
                    _search.clear();
                    TName::Registry::collectAll( _listName );
                }
                (void)EditorWidgets::drawSearchField( "##search", _search );
                if ( EditorWidgets::drawSelectable( { "(none)", current.empty() } ) && current.empty() == false )
                    model.setPropertyText( row._rowID, string{}, undoLabel.c_str() );
                if ( _listName.empty() )
                    EditorWidgets::drawEmptyHint( "Nothing is declared - add names to <pack>/data/tags.xml or data/flags.xml" );
                const EditorListFilter filter{ _search.c_str() };
                for ( const TName& name : _listName )
                {
                    const utf8* pName = name.getString();
                    if ( filter.matches( pName ) == false )
                        continue;
                    const bool bSelected = string_view( current ) == string_view( pName );
                    if ( EditorWidgets::drawSelectable( { pName, bSelected } ) && bSelected == false )
                        model.setPropertyText( row._rowID, string{ pName }, undoLabel.c_str() );
                    EditorAutomationMarks::recordFormat( "inspector.declaredname.choice.%#", pName );
                }
                return true;
            }

        private:
            /** @brief 지금 값의 철자입니다. 내장 값 행(`TagID`)은 값 사본을, 글 행(`FlagName`)은 값 글을 읽는다. 빈 이름이면 빈 글입니다. */
            static string findCurrentName( const PropertyValueRow& row )
            {
                const TName* pValue = row._value.getStoredSize() == sizeof( TName ) ? row._value.getPointer<TName>() : nullptr;
                if ( pValue == nullptr )
                    return row._valueText;
                return pValue->isValid() ? string{ pValue->getString() } : string{};
            }

        private:
            vector<TName>                          _listName{};                                    ///< 연 콤보의 선언된 이름(이름순)
            fixed_string<constant::buffer::kMax64> _search{};                                      ///< 연 콤보의 검색 글
            uint32                                 _openRowID{ constant::invalid_index::kUint32 }; ///< 콤보가 열린 행 — 바뀌면 다시 모은다
        };
    } // namespace

    SW_EDITOR_PROPERTY_DRAWER( TagID, "TagID", DeclaredNamePropertyDrawer<TagID> );
    SW_EDITOR_PROPERTY_DRAWER( FlagName, FlagName::kTypeName, DeclaredNamePropertyDrawer<FlagName> );
} // namespace sw::editor
