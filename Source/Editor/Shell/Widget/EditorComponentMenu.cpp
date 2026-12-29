#include "pch.h"

#include "Editor/Shell/Widget/EditorComponentMenu.h"

#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"

#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/Input/EditorAutomationInput.h"
#include "Editor/Shell/Widget/EditorWidgets.h"
#include "Editor/Shell/Widget/Model/EditorListFilter.h"
#include "Editor/Shell/Widget/Model/EditorWidgetStateSubsystem.h"

#include "Engine/Text/Localization/LocalizedText.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        constexpr float32 kComponentSearchColumns = 24.0f;
    } // namespace

    hashed_string EditorComponentMenu::drawComponentTypeList( fixed_string<constant::buffer::kMax64>& search, const utf8* pMarkPrefix, bool bFocusSearch )
    {
        const EditorComponentTypeMenu&         menu     = EditorSubsystem::getInEditorScope<EditorWidgetStateSubsystem>().refreshComponentTypeMenu();
        const vector<EditorComponentTypeItem>& listItem = menu._listItem;
        if ( listItem.empty() )
        {
            EditorWidgets::drawEmptyHint( SW_LOCKEY( "EdCommon", "NoComponentTypes" ) );
            return {};
        }

        if ( bFocusSearch )
            ImGui::SetKeyboardFocusHere();
        EditorChrome::setNextItemWidthColumns( kComponentSearchColumns );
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
            EditorAutomationTags::recordFormat( "%#.%#", markPrefix, item._typeName.c_str() );
            if ( item._tooltip.empty() == false && EditorWidgets::isTooltipHovered() ) // 가리킬 때만 그린다(항목마다 프레임마다 글을 짓지 않는다)
                EditorWidgets::showTooltip( item._tooltip );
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

        for ( const auto& [category, listIndex] : menu._mapCategorized )
        {
            if ( category == "General" )
            {
                for ( const size_t index : listIndex )
                {
                    drawItem( listItem[index] );
                }
                continue;
            }
            if ( const EditorWidgets::ScopedMenu menu = EditorWidgets::beginMenu( category.c_str() ) )
            {
                for ( const size_t index : listIndex )
                {
                    drawItem( listItem[index] );
                }
            }
        }
        return picked;
    }
} // namespace sw::editor
