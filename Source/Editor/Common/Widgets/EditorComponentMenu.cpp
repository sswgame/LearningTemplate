#include "pch.h"

#include "Editor/Common/Widgets/EditorComponentMenu.h"

#include "Core/Container/map.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Editor/Common/GUI/EditorChrome.h"
#include "Editor/Common/Input/EditorAutomationInput.h"
#include "Editor/Common/Widgets/EditorWidgets.h"
#include "Editor/Common/Widgets/Model/EditorComponentTypeItem.h"
#include "Editor/Common/Widgets/Model/EditorListFilter.h"

#include "Engine/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    hashed_string EditorComponentMenu::drawComponentTypeList( fixed_string<constant::buffer::kMax64>& search, const utf8* pMarkPrefix, bool bFocusSearch )
    {
        const vector<EditorComponentTypeItem> listItem = EditorComponentTypeItem::collectVisible();
        if ( listItem.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdCommon", "NoComponentTypes" ) );
            return {};
        }

        if ( bFocusSearch )
            ImGui::SetKeyboardFocusHere();
        EditorChrome::setNextItemWidthColumns( 24.0f );
        const string_view                        markPrefix{ pMarkPrefix };
        StringBuilder<constant::buffer::kMax256> searchMark;
        searchMark.appendFormat( "%#.search", markPrefix );
        const bool             bEnter = EditorWidgets::drawHintField( "##compSearch", search.data(), search.capacity(), SW_LOCKEY( "EdCommon", "SearchHint" ), searchMark.c_str(), true )._bSubmitted;
        const EditorListFilter compFilter{ search.c_str() };
        const bool             bHasFilter = compFilter.isActive();

        hashed_string picked{};
        auto          drawItem = [&]( const EditorComponentTypeItem& item )
        {
            if ( EditorWidgets::drawMenuItem( { item._pDisplayName } ) )
                picked = item._typeName;
            // 자동화 시나리오가 타입 이름으로 누른다(EditorClick mark="<머리>.<타입>")
            EditorAutomationMarks::recordFormat( "%#.%#", markPrefix, item._typeName.c_str() );
            if ( item._tooltip.empty() == false )
                EditorWidgets::drawTooltip( string{ item._tooltip }.c_str() );
        };

        if ( bHasFilter )
        {
            ImGui::Separator();
            const EditorComponentTypeItem* pFirstMatch = nullptr;
            for ( const EditorComponentTypeItem& item : listItem )
            {
                if ( compFilter.matchesAny( { string_view{ item._pDisplayName }, item._typeName.view() } ) == false )
                    continue;
                if ( pFirstMatch == nullptr )
                    pFirstMatch = &item;
                drawItem( item );
            }
            if ( pFirstMatch == nullptr )
                EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdCommon", "NoMatchingComponents" ) );
            // Enter 는 맨 위 줄을 고른다(유니티 Add Component 검색 창과 같다).
            const bool bPicksFirst = bEnter && pFirstMatch != nullptr && picked.empty();
            if ( bPicksFirst )
                picked = pFirstMatch->_typeName;
            return picked;
        }

        map<string, vector<const EditorComponentTypeItem*>> mapCategorized;
        for ( const EditorComponentTypeItem& item : listItem )
        {
            mapCategorized[string{ item._category.empty() ? string_view{ "General" } : item._category }].push_back( &item );
        }
        for ( const auto& [category, items] : mapCategorized )
        {
            if ( category == "General" )
            {
                for ( const EditorComponentTypeItem* pItem : items )
                {
                    drawItem( *pItem );
                }
                continue;
            }
            if ( const EditorMenuScope menu = EditorWidgets::beginMenu( category.c_str() ) )
            {
                for ( const EditorComponentTypeItem* pItem : items )
                {
                    drawItem( *pItem );
                }
            }
        }
        return picked;
    }
} // namespace sw::editor
