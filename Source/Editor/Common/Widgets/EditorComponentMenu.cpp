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
#include "Editor/Common/Workspace/Layout/EditorStateSubsystem.h"

#include "Engine/Localization/LocalizedText.h"

#include "Foundation/Reflection/TypeRegistry.h"

#include <imgui.h>

namespace sw::editor
{
    namespace
    {
        struct EditorComponentMenuInternal
        {
            /** @brief 메뉴가 열려 있는 동안 프레임마다 그리는 목록의 원료입니다. 타입 표 세대가 같으면 지난 프레임의 것을 그대로 쓴다. */
            struct Cache
            {
                uint32                          _generation{ 0 };
                vector<EditorComponentTypeItem> _listItem{};
                map<string, vector<size_t>>     _mapCategorized{}; ///< 분류 이름 → `_listItem` 번호(분류 없음은 "General")
            };

            /** @brief 항목의 글이 리플렉션 표를 가리키므로 표가 바뀌는 때(`TypeRegistry::getGeneration`: 모듈 로드 · 해제)에만 다시 모은다. 모든 타입 순회 · 분류 글 복사를 프레임마다 하지 않는다. */
            static const Cache& refresh()
            {
                Cache&       cache      = getEditorState<Cache>();
                const uint32 generation = TypeRegistry::getGeneration();
                if ( generation == cache._generation )
                    return cache;
                cache._generation = generation;
                cache._listItem   = EditorComponentTypeItem::collectVisible();
                cache._mapCategorized.clear();
                for ( size_t index = 0; index < cache._listItem.size(); ++index )
                {
                    const EditorComponentTypeItem& item = cache._listItem[index];
                    cache._mapCategorized[string{ item._category.empty() ? string_view{ "General" } : item._category }].push_back( index );
                }
                return cache;
            }
        };
    } // namespace

    hashed_string EditorComponentMenu::drawComponentTypeList( fixed_string<constant::buffer::kMax64>& search, const utf8* pMarkPrefix, bool bFocusSearch )
    {
        const EditorComponentMenuInternal::Cache& cache    = EditorComponentMenuInternal::refresh();
        const vector<EditorComponentTypeItem>&    listItem = cache._listItem;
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

        for ( const auto& [category, listIndex] : cache._mapCategorized )
        {
            if ( category == "General" )
            {
                for ( const size_t index : listIndex )
                {
                    drawItem( listItem[index] );
                }
                continue;
            }
            if ( const EditorMenuScope menu = EditorWidgets::beginMenu( category.c_str() ) )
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
