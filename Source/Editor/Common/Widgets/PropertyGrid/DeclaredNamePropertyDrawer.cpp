/**
 * @file DeclaredNamePropertyDrawer.cpp
 * @brief 선언된 이름 칸(`TagID` · `FlagName`)의 그리기 확장과, 그 칸 · CallInEditor 인자 입력란이 함께 쓰는 콤보(`DeclaredNameCombo`)입니다.
 * @details 글로 치는 칸은 표에 없는 이름을 넣어 볼 수 있어 읽기에서야 오류가 났다. 고르는 목록이 곧 표라서 선언되지 않은 이름은 칸에 들어가지 않는다.
 *          속성 칸의 값은 모델에 글로 넣어(`setPropertyText`) 직렬화 처리기가 표로 다시 풀고 되돌리기 한 단계가 된다.
 */
#include "pch.h"

#include "Core/String/Name/TagID.h"
#include "Core/String/Name/TagRegistry.h"

#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/Model/EditorListFilter.h"
#include "Editor/Common/Widgets/PropertyGrid/DeclaredNameCombo.h"
#include "Editor/Common/Widgets/PropertyGrid/IPropertyDrawer.h"
#include "Editor/Common/Widgets/PropertyGrid/Model/PropertyGridLayout.h"
#include "Editor/Common/Widgets/PropertyGrid/Model/PropertyGridViewModel.h"
#include "Editor/Common/Widgets/PropertyGrid/Model/PropertyGridViewState.h"

#include "Engine/Behavior/FlagName.h"
#include "Engine/Behavior/FlagRegistry.h"

#include <imgui.h>

namespace sw::editor
{
    template <typename TName>
    bool DeclaredNameCombo<TName>::draw( const utf8* pID, string_view current, TName& outPicked )
    {
        const uint32 comboID = ImGui::GetID( pID );
        const string currentText{ current };
        ImGui::SetNextItemWidth( -1.0f );
        const EditorMenuScope combo = EditorWidgets::beginCombo( pID, current.empty() ? "(none)" : currentText.c_str() );
        if ( combo.isOpen() == false )
        {
            if ( _openID == comboID )
                _openID = constant::invalid_index::kUint32;
            return false;
        }
        if ( _openID != comboID )
        {
            _openID = comboID;
            _search.clear();
            TName::Registry::collectAll( _listName );
        }
        (void)EditorWidgets::drawSearchField( "##search", _search );
        bool bPicked = false;
        if ( EditorWidgets::drawSelectable( { "(none)", current.empty() } ) && current.empty() == false )
        {
            outPicked = TName{};
            bPicked   = true;
        }
        if ( _listName.empty() )
            EditorWidgets::drawEmptyHint( "Nothing is declared - add names to <pack>/data/tags.xml or data/flags.xml" );
        const EditorListFilter filter{ _search.c_str() };
        for ( const TName& name : _listName )
        {
            const utf8* pName = name.getString();
            if ( filter.matches( pName ) == false )
                continue;
            const bool bSelected = current == string_view( pName );
            if ( EditorWidgets::drawSelectable( { pName, bSelected } ) && bSelected == false )
            {
                outPicked = name;
                bPicked   = true;
            }
            EditorAutomationMarks::recordFormat( "inspector.declaredname.choice.%#", pName );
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
                const EditorIDScope idScope( row._propName.c_str() );
                const string        current = findCurrentName( row );
                if ( row._bReadOnly != SW_FALSE )
                {
                    ImGui::TextUnformatted( current.c_str() );
                    return true;
                }
                TName picked{};
                if ( _combo.draw( "##name", current, picked ) == false )
                    return true;
                const string undoLabel = PropertyGridLayout::makeUndoLabel( row._label.c_str() );
                model.setPropertyText( row._rowID, picked.isValid() ? string{ picked.getString() } : string{}, undoLabel.c_str() );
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
            DeclaredNameCombo<TName> _combo{};
        };
    } // namespace

    SW_EDITOR_PROPERTY_DRAWER( TagID, "TagID", DeclaredNamePropertyDrawer<TagID> );
    SW_EDITOR_PROPERTY_DRAWER( FlagName, FlagName::kTypeName, DeclaredNamePropertyDrawer<FlagName> );
} // namespace sw::editor
