#include "pch.h"

#include "Editor/Panels/Level/Scene/Model/HierarchyRowTree.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/World/Scene/DevSceneIterationAccess.h"

#include "Editor/Common/Commands/Scene/EditorSceneCommands.h"
#include "Editor/Common/Commands/Scene/EditorSiblingOrder.h"
#include "Editor/Common/Widgets/Model/EditorListFilter.h"

#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/TagContainer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"

namespace sw::editor
{
    namespace
    {
        struct HierarchyRowTreeInternal
        {
            static bool typeMatchesFilter( const GameObject* pObject, string_view typeFilter )
            {
                if ( pObject == nullptr || typeFilter.empty() )
                    return false;

                for ( Component* pComp : pObject->getComponents() )
                {
                    if ( pComp == nullptr )
                        continue;

                    if ( StringUtil::startsWith( pComp->getTypeName().view(), typeFilter, TextCase::IgnoreCase ) )
                        return true;
                }
                return false;
            }

            /** @brief @p pSceneComponent 에 같은 오브젝트의 자식 씬 컴포넌트가 있으면 true 입니다(다른 오브젝트의 것은 그 오브젝트 행 아래에 있다). */
            static bool hasChildOnOwner( const GameObject* pObject, const SceneComponent* pSceneComponent )
            {
                for ( const SceneComponent* pChild : pSceneComponent->getChildren() )
                {
                    if ( pChild != nullptr && &pChild->getOwner() == pObject )
                        return true;
                }
                return false;
            }
        };

        /** @brief 검색어를 한 번 해석한 것입니다(글은 빌린다). 오브젝트마다 문법 판정 · 태그 표 찾기(공유 잠금 + 해시)를 다시 하지 않게 `refresh` 가 하나를 들고 돈다. */
        struct HierarchyFilterQuery
        {
            optional<string_view> _typeFilter;
            uint8                 _bTag;
            optional<TagID>       _tag;
            EditorListFilter      _nameFilter;

            explicit HierarchyFilterQuery( const utf8* pFilter )
                : _typeFilter{ HierarchyFilter::findTypeFilter( pFilter ) }
                , _bTag{ _typeFilter.has_value() == false && StringUtil::startsWith( pFilter, "tag:", TextCase::IgnoreCase ) ? SW_TRUE : SW_FALSE }
                , _tag{}
                , _nameFilter{ pFilter }
            {
                if ( _bTag == SW_TRUE )
                    _tag = TagRegistry::find( string_view{ pFilter + 4 } ); // 선언되지 않은 이름은 어느 오브젝트에도 붙을 수 없어 맞는 것이 없다
            }

            [[nodiscard]] bool matches( const GameObject* pObject ) const
            {
                if ( _typeFilter.has_value() )
                    return HierarchyRowTreeInternal::typeMatchesFilter( pObject, *_typeFilter );
                if ( _bTag == SW_TRUE ) // 계층으로 찾는다 — `tag:Faction` 이 `Faction.Player` 까지 찾는다
                    return _tag.has_value() && pObject->getTags().hasTag( *_tag );
                return _nameFilter.matches( pObject->getName().view() );
            }
        };
    } // namespace

    HierarchyRowTree::HierarchyRowTree()
        : _listRoot{}
        , _uniqueFilterMatchID{}
        , _filterText{}
        , _pManager{ nullptr }
        , _structureGeneration{ 0 }
        , _tagGeneration{ 0 }
        , _hiddenRootID{ 0 }
        , _rebuildCount{ 0 }
        , _uniqueExpandedObjectID{}
        , _uniqueExpandedComponentID{}
        , _listRow{}
        , _objectRowCount{ 0 }
        , _visibleRootCount{ 0 }
        , _bFilterActive{ SW_FALSE }
        , _bRowsDirty{ SW_TRUE }
    {
    }

    bool HierarchyFilter::matches( const GameObject* pObject, const utf8* pFilter )
    {
        if ( StringUtil::isNullOrEmpty( pFilter ) )
            return true;
        if ( pObject == nullptr )
            return false;

        return HierarchyFilterQuery{ pFilter }.matches( pObject );
    }

    void HierarchyFilter::collectComponentTypeNames( const GameObjectManager& manager, vector<string>& outListName )
    {
        outListName.clear();
        // 큰 씬에서 메뉴를 열 때 멈칫하지 않게 컴포넌트마다 글 사본을 만들지 않는다 — 처음 보는 이름만 담는다(오브젝트 수 × 컴포넌트 수 번의 할당을 형식 수 번으로).
        unordered_set<hashed_string> uniqueName;
        manager.forEachGameObject( DevSceneIterationAccess::getKey(), [&outListName, &uniqueName]( const GameObject* pObject )
        {
            for ( Component* pComp : pObject->getComponents() )
            {
                if ( pComp == nullptr )
                    continue;
                const hashed_string typeName = pComp->getTypeName();
                if ( uniqueName.insert( typeName ).second )
                    outListName.emplace_back( typeName.view() );
            }
        } );
        VectorUtil::sort( outListName );
    }

    optional<string_view> HierarchyFilter::findTypeFilter( string_view filter )
    {
        const bool bTypePrefix = filter.size() >= 2 && filter[0] == 't' && filter[1] == ':';
        if ( bTypePrefix == false )
            return nullopt;
        return filter.substr( 2 );
    }

    void HierarchyRowTree::refresh( GameObjectManager& manager, string_view filterText, uint64 hiddenRootID, FrameTimeBudget& rebuildBudget )
    {
        const uint64 structureGeneration = manager.getStructureGeneration();
        const uint64 tagGeneration       = manager.getTagIndex().getGeneration();
        const bool   bSameManager        = _pManager == &manager;
        const bool   bSameView           = bSameManager && _filterText.view() == filterText && _hiddenRootID == hiddenRootID;
        const bool   bUpToDate           = bSameView && _structureGeneration == structureGeneration && _tagGeneration == tagGeneration;
        if ( bUpToDate )
        {
            if ( _bRowsDirty )
                rebuildRows();
            return;
        }
        // 구조 · 태그만 바뀌었으면 예산이 찬 동안 앞 행을 그대로 둔다. 펼침이 바뀌었으면 행을 다시 펴야 하는데 `_listRoot` 가 앞 구조의 주소라 미루지 못한다.
        const bool bStructureOnly = bSameView && _bRowsDirty == SW_FALSE;
        if ( bStructureOnly && rebuildBudget.isExhausted() )
            return;
        rebuildBudget.start();

        // 다른 매니저(다른 씬)의 펼침은 다른 오브젝트의 id 다.
        if ( bSameManager == false )
        {
            _uniqueExpandedObjectID.clear();
            _uniqueExpandedComponentID.clear();
        }
        _pManager            = &manager;
        _structureGeneration = structureGeneration;
        _tagGeneration       = tagGeneration;
        _filterText          = filterText;
        _hiddenRootID        = hiddenRootID;
        ++_rebuildCount;
        EditorSceneCommands::collectRootsInOrder( manager, _listRoot ); // 루트만 형제 순서로 모은다. 지우고 되돌려도 위치가 그대로다
        _uniqueFilterMatchID.clear();
        _bFilterActive = EditorListFilter{ _filterText.c_str() }.isActive();
        if ( _bFilterActive )
        {
            const HierarchyFilterQuery query{ _filterText.c_str() };
            unordered_set<uint64>&     uniqueMatch = _uniqueFilterMatchID;
            manager.forEachGameObject( DevSceneIterationAccess::getKey(), [&query, &uniqueMatch]( GameObject* pObject )
            {
                if ( query.matches( pObject ) == false )
                    return;
                for ( const GameObject* pCursor = pObject; pCursor != nullptr; pCursor = pCursor->getParent() )
                {
                    if ( uniqueMatch.insert( pCursor->getObjectID() ).second == false )
                        break;
                }
            } );
        }
        rebuildRows();
        rebuildBudget.stop();
    }

    bool HierarchyRowTree::isRowVisible( const GameObject* pObject ) const
    {
        return _bFilterActive == false || ContainerUtil::contains( _uniqueFilterMatchID, pObject->getObjectID() );
    }

    void HierarchyRowTree::setExpanded( HierarchyRowKind kind, uint64 id, bool bExpanded )
    {
        unordered_set<uint64>& uniqueExpanded = kind == HierarchyRowKind::Object ? _uniqueExpandedObjectID : _uniqueExpandedComponentID;
        const bool             bChanged       = bExpanded ? uniqueExpanded.insert( id ).second : uniqueExpanded.erase( id ) > 0;
        if ( bChanged )
            _bRowsDirty = SW_TRUE;
    }

    void HierarchyRowTree::expandAncestors( const GameObject& object )
    {
        for ( const GameObject* pParent = object.getParent(); pParent != nullptr; pParent = pParent->getParent() )
        {
            setExpanded( HierarchyRowKind::Object, pParent->getObjectID(), true );
        }
    }

    void HierarchyRowTree::rebuildRows()
    {
        _bRowsDirty       = SW_FALSE;
        _objectRowCount   = 0;
        _visibleRootCount = 0;
        _listRow.clear();
        for ( GameObject* pRoot : _listRoot )
        {
            if ( pRoot->getObjectID() == _hiddenRootID || isRowVisible( pRoot ) == false )
                continue;
            ++_visibleRootCount;
            appendObjectRows( pRoot, kNoRow, 0 );
        }
    }

    uint32 HierarchyRowTree::pushRow( HierarchyTreeRow row )
    {
        row._objectRowsBefore = _objectRowCount;
        if ( row._kind == HierarchyRowKind::Object )
            ++_objectRowCount;
        _listRow.push_back( row );
        return static_cast<uint32>( _listRow.size() - 1 );
    }

    void HierarchyRowTree::appendObjectRows( GameObject* pObject, uint32 parentRow, uint16 depth )
    {
        HierarchyTreeRow row{};
        row._id               = pObject->getObjectID();
        row._objectID         = row._id;
        row._parentRow        = parentRow;
        row._depth            = depth;
        row._kind             = HierarchyRowKind::Object;
        row._bLeaf            = pObject->hasChildren() == false && pObject->getComponentCount() == 0;
        row._bExpanded        = row._bLeaf == false && ContainerUtil::contains( _uniqueExpandedObjectID, row._id );
        const uint32 rowIndex = pushRow( row );
        if ( row._bExpanded == false )
            return;

        vector<GameObject*> listChild; // 펼친 오브젝트에서만, 다시 펼 때만 만든다
        EditorSiblingOrder::collectChildrenInOrder( *pObject, listChild );
        for ( GameObject* pChild : listChild )
        {
            if ( isRowVisible( pChild ) )
                appendObjectRows( pChild, rowIndex, static_cast<uint16>( depth + 1 ) );
        }
        for ( Component* pComp : pObject->getComponents() )
        {
            if ( pComp == nullptr )
                continue;
            // 행마다 확인하는 곳이라 리플렉션 캐스트 대신 생성자에서 설정한 비트를 본다.
            if ( pComp->isSceneComponent() )
            {
                const SceneComponent* pParent = static_cast<SceneComponent*>( pComp )->getParent();
                if ( pParent == nullptr || &pParent->getOwner() != pObject ) // 같은 오브젝트의 부모 아래 것은 그 부모 행이 편다
                    appendSceneComponentRows( pObject, pComp, rowIndex, static_cast<uint16>( depth + 1 ) );
                continue;
            }
            HierarchyTreeRow componentRow{};
            componentRow._id        = pComp->getComponentID();
            componentRow._objectID  = row._id;
            componentRow._parentRow = rowIndex;
            componentRow._depth     = static_cast<uint16>( depth + 1 );
            componentRow._kind      = HierarchyRowKind::Component;
            componentRow._bLeaf     = SW_TRUE;
            (void)pushRow( componentRow ); // 잎이라 번호를 쓰지 않는다
        }
    }

    void HierarchyRowTree::appendSceneComponentRows( GameObject* pObject, Component* pSceneComponent, uint32 parentRow, uint16 depth )
    {
        SceneComponent* const pScene = static_cast<SceneComponent*>( pSceneComponent );
        HierarchyTreeRow      row{};
        row._id               = pSceneComponent->getComponentID();
        row._objectID         = pObject->getObjectID();
        row._parentRow        = parentRow;
        row._depth            = depth;
        row._kind             = HierarchyRowKind::SceneComponent;
        row._bLeaf            = HierarchyRowTreeInternal::hasChildOnOwner( pObject, pScene ) == false;
        row._bExpanded        = row._bLeaf == false && ContainerUtil::contains( _uniqueExpandedComponentID, row._id );
        const uint32 rowIndex = pushRow( row );
        if ( row._bExpanded == false )
            return;
        for ( SceneComponent* pChild : pScene->getChildren() )
        {
            if ( pChild != nullptr && &pChild->getOwner() == pObject )
                appendSceneComponentRows( pObject, pChild, rowIndex, static_cast<uint16>( depth + 1 ) );
        }
    }

    optional<uint32> HierarchyRowTree::findObjectRowIndex( uint64 objectID ) const
    {
        const optional<uint32> row = findRowOfObject( objectID );
        if ( row.has_value() == false )
            return nullopt;
        return _listRow[*row]._objectRowsBefore;
    }

    optional<uint32> HierarchyRowTree::findRowOfObject( uint64 objectID ) const
    {
        for ( size_t rowIndex = 0; rowIndex < _listRow.size(); ++rowIndex )
        {
            const HierarchyTreeRow& row = _listRow[rowIndex];
            if ( row._kind == HierarchyRowKind::Object && row._id == objectID )
                return static_cast<uint32>( rowIndex );
        }
        return nullopt;
    }

    void HierarchyRowTree::collectObjectRowIDs( vector<uint64>& outListID ) const
    {
        outListID.clear();
        outListID.reserve( _objectRowCount );
        for ( const HierarchyTreeRow& row : _listRow )
        {
            if ( row._kind == HierarchyRowKind::Object )
                outListID.push_back( row._id );
        }
    }

    float32 HierarchyRowTree::computeRowOffset( uint32 row, const HierarchyRowMetrics& stride ) const
    {
        const uint32 objectRows    = countObjectRowsBefore( row );
        const uint32 componentRows = row - objectRows;
        return static_cast<float32>( objectRows ) * stride._object + static_cast<float32>( componentRows ) * stride._component;
    }

    uint32 HierarchyRowTree::findRowAtOffset( float32 offset, const HierarchyRowMetrics& stride ) const
    {
        if ( _listRow.empty() )
            return 0;
        // 위치는 행 번호에 따라 늘어난다 — offset 이하인 마지막 행을 찾는다.
        uint32 low  = 0;
        uint32 high = static_cast<uint32>( _listRow.size() - 1 );
        while ( low < high )
        {
            const uint32 mid = low + ( high - low + 1 ) / 2;
            if ( computeRowOffset( mid, stride ) <= offset )
                low = mid;
            else
                high = mid - 1;
        }
        return low;
    }
} // namespace sw::editor
