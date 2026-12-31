#include "pch.h"

#include "Editor/Shell/Input/Model/EditorSearchItem.h"

#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/World/Interface/DevSceneIterationAccess.h"

#include "Editor/Base/Commands/Asset/EditorAssetClassifier.h"
#include "Editor/Base/Commands/Asset/EditorAssetCommands.h"
#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Commands/Scene/EditorSceneCommands.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 대소문자 없이 @p pattern 의 글자가 @p text 에 순서대로 나오면 true 입니다(흩어진 일치). */
        bool matchesSubsequence( string_view text, string_view pattern )
        {
            if ( pattern.empty() )
                return true;
            size_t patternIndex = 0;
            for ( const utf8 ch : text )
            {
                if ( CharUtil::toLower( ch ) != CharUtil::toLower( pattern[patternIndex] ) )
                    continue;
                ++patternIndex;
                if ( patternIndex == pattern.size() )
                    return true;
            }
            return false;
        }
    } // namespace

    void EditorSearchItem::appendCommands( vector<EditorSearchItem>& inoutListItem )
    {
        for ( const EditorCommandDesc& desc : editor::EditorSubsystem::getSubsystem<EditorCommandSubsystem>().getCommands() )
        {
            if ( desc._bPaletteVisible == SW_FALSE )
                continue;
            EditorSearchItem item{};
            item._source   = EditorSearchSource::Command;
            item._category = desc._pCategory;
            item._title    = desc._label;
            item._detail   = desc._tooltip;
            item._key      = desc._id;
            inoutListItem.push_back( std::move( item ) );
        }
    }

    void EditorSearchItem::appendPanels( vector<EditorSearchItem>& inoutListItem )
    {
        for ( const EditorPanelCollectionSubsystem::Entry& panel : editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().getPanels() )
        {
            EditorSearchItem item{};
            item._source   = EditorSearchSource::Panel;
            item._category = "Panel";
            StringBuilder<constant::buffer::kMax256> titleBuilder;
            titleBuilder.appendFormat( "Open Panel: %#", panel._title );
            item._title  = titleBuilder.toString();
            item._detail = "Editor Panel";
            item._key    = panel._id;
            inoutListItem.push_back( std::move( item ) );
        }
    }

    void EditorSearchItem::appendGameObjects( vector<EditorSearchItem>& inoutListItem )
    {
        GameObjectManager* pObjects = editor::EditorSceneUtil::getActiveObjectManager();
        if ( pObjects == nullptr )
            return;
        // `getAllGameObjects` 는 씬 전체를 목록에 복사한다. 순회만 하므로 복사하지 않는 쪽을 쓴다.
        pObjects->forEachGameObject( DevSceneIterationAccess::getKey(), [&inoutListItem]( GameObject* pObject )
        {
            EditorSearchItem item{};
            item._source   = EditorSearchSource::GameObject;
            item._category = "GameObject";
            item._title    = string{ pObject->getName().c_str() };
            StringBuilder<constant::buffer::kMax256> detailBuilder;
            detailBuilder.appendFormat( "Scene GameObject (ID: %#)", pObject->getObjectID() );
            item._detail   = detailBuilder.toString();
            item._objectID = pObject->getObjectID();
            // 칸 필터(type: · tag: · is:)가 볼 값 — 이미 있는 데이터(컴포넌트 유형 · 태그 · 활성)만 싣는다.
            for ( const Component* pComponent : pObject->getComponents() )
            {
                const TypeInfo* pType = pComponent != nullptr ? pComponent->getTypeInfo() : nullptr;
                if ( pType != nullptr )
                {
                    StringBuilder<constant::buffer::kMax256> facetBuilder;
                    facetBuilder.appendFormat( "type:%#", pType->_name.c_str() );
                    item._listFacet.push_back( facetBuilder.toString() );
                }
            }
            for ( const TagID& tag : pObject->getTags().getTags() )
            {
                const utf8* pTagName = tag.getString();
                if ( pTagName != nullptr )
                {
                    StringBuilder<constant::buffer::kMax256> facetBuilder;
                    facetBuilder.appendFormat( "tag:%#", pTagName );
                    item._listFacet.push_back( facetBuilder.toString() );
                }
            }
            item._listFacet.push_back( pObject->isActiveInHierarchy() ? "is:active" : "is:inactive" );
            inoutListItem.push_back( std::move( item ) );
        } );
    }

    EditorSearchQuery EditorSearchQuery::parse( string_view pattern )
    {
        EditorSearchQuery query;
        for ( const string_view word : StringUtil::split( pattern, " ", StringUtil::kSplitDropEmpty ) )
        {
            const size_t colon         = word.find( ':' );
            const bool   bKeyValueWord = colon != string_view::npos && colon > 0 && colon + 1 < word.size();
            if ( bKeyValueWord )
            {
                query._listFacet.emplace_back( StringUtil::toLower( word.substr( 0, colon ) ), string( word.substr( colon + 1 ) ) );
            }
            else
            {
                if ( query._text.empty() == false )
                    query._text += ' ';
                query._text += word;
            }
        }
        return query;
    }

    bool EditorSearchQuery::matchesFacets( const EditorSearchItem& item ) const
    {
        for ( const auto& [field, value] : _listFacet )
        {
            bool bMatched = false;
            for ( const string& facet : item._listFacet )
            {
                // 항목 × 칸마다 돈다(에셋 수천) — 소문자 사본을 만들지 않고 대소문자를 무시해 견준다.
                const size_t colon = facet.find( ':' );
                if ( colon == string::npos || StringUtil::equals( string_view( facet ).substr( 0, colon ), field, TextCase::IgnoreCase ) == false )
                    continue;
                // 상태(`is:`)는 낱말 전체로 견준다 — `active` 가 `inactive` 안에도 들어 있다. 나머지 칸은 이어진 일부로 견준다(`type:mesh`).
                const string_view facetValue = string_view( facet ).substr( colon + 1 );
                const bool        bWhole     = field == "is";
                const bool        bHit       = bWhole ? StringUtil::equals( facetValue, value, TextCase::IgnoreCase ) : StringUtil::contains( facetValue, value, TextCase::IgnoreCase );
                if ( bHit )
                {
                    bMatched = true;
                    break;
                }
            }
            if ( bMatched == false )
                return false;
        }
        return true;
    }

    void EditorSearchItem::appendAssets( const vector<EditorAssetIndexEntry>& listEntry, vector<EditorSearchItem>& inoutListItem )
    {
        for ( const EditorAssetIndexEntry& entry : listEntry )
        {
            EditorSearchItem item{};
            item._source   = EditorSearchSource::Asset;
            item._type     = entry._type;
            item._category = entry._category;
            item._title    = entry._title;
            item._detail   = entry._detail;
            item._key      = entry._path;
            // `type:` 칸은 에셋 종류다(유니티 검색의 `t:AnimationClip`) — 같은 이름 조각을 든 다른 종류(짝 애니메이션 데이터)를 거른다.
            StringBuilder<constant::buffer::kMax256> facetBuilder;
            facetBuilder.appendFormat( "type:%#", entry._category );
            item._listFacet.push_back( facetBuilder.toString() );
            inoutListItem.push_back( std::move( item ) );
        }
    }

    void EditorSearchItem::filter( std::initializer_list<const vector<EditorSearchItem>*> listSource, string_view pattern, vector<const EditorSearchItem*>& outListFiltered )
    {
        outListFiltered.clear();
        vector<const EditorSearchItem*> listScattered;
        // 칸 필터(`type:` · `tag:` · `is:`)를 먼저 걸고, 남은 글로 기존 규칙(이어진 일치 먼저, 흩어진 일치 뒤)을 건다.
        const EditorSearchQuery query = EditorSearchQuery::parse( pattern );
        const string_view       text  = query._text;
        for ( const vector<EditorSearchItem>* pListItem : listSource )
        {
            for ( const EditorSearchItem& item : *pListItem )
            {
                if ( query.matchesFacets( item ) == false )
                    continue;
                const bool bContains = StringUtil::contains( item._title, text, TextCase::IgnoreCase ) || StringUtil::contains( item._category, text, TextCase::IgnoreCase ) ||
                                       StringUtil::contains( item._detail, text, TextCase::IgnoreCase );
                if ( bContains )
                {
                    outListFiltered.push_back( &item );
                    continue;
                }
                const bool bScattered = matchesSubsequence( item._title, text ) || matchesSubsequence( item._category, text ) || matchesSubsequence( item._detail, text );
                if ( bScattered )
                    listScattered.push_back( &item );
            }
        }
        outListFiltered.insert( outListFiltered.end(), listScattered.begin(), listScattered.end() );
    }

    void EditorSearchItem::execute( const EditorSearchItem& item )
    {
        switch ( item._source )
        {
            case EditorSearchSource::Command:
            {
                // 팔레트는 대상 없이 실행한다 — 꺼진 명령이면 아무 일도 없다
                (void)editor::EditorSubsystem::getSubsystem<EditorCommandSubsystem>().request( item._key, EditorCommandTarget::none() );
                return;
            }
            case EditorSearchSource::Panel:
            {
                editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().setPanelOpen( item._key.c_str(), true );
                return;
            }
            case EditorSearchSource::GameObject:
            {
                GameObjectManager* pObjects = editor::EditorSceneUtil::getActiveObjectManager();
                GameObject*        pFound   = pObjects != nullptr ? pObjects->findGameObjectByID( item._objectID ) : nullptr;
                if ( pFound != nullptr )
                    EditorSceneCommands::select( pFound, SelectionMode::Replace );
                return;
            }
            case EditorSearchSource::Asset:
            {
                // 콘텐츠 브라우저 더블클릭과 같이 연다 — 도구 패널이 있는 종류는 그 패널을, 여는 동작이 있는 종류(씬)는 그 동작을.
                // 둘 다 없는 종류는 포커스만 옮긴다(인스펙터 · 콘텐츠 브라우저가 따라간다).
                if ( EditorAssetCommands::openPath( item._key ) == false )
                    EditorAssetCommands::focusPath( item._key );
                return;
            }
        }
    }
} // namespace sw::editor
