/**
 * @file TickRegistry.cpp
 * @brief 틱 레지스트리 구현입니다(오브젝트 항목 재구축 · 그룹 멤버십 · 더티 표시). 선행 조건 스테이지는 `TickStageGraph.cpp` 에 있다.
 */
#include "pch.h"

#include "Engine/World/Object/GameObject/Tick/TickRegistry.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Base/SceneIterationKey.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/ComponentPoolTable.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Tick/TickBatchRegistrySubsystem.h"
#include "Engine/World/Object/GameObject/Tick/TickStageGraph.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    TickBatchElement TickBatchElement::make( Component& component, GameObject& object )
    {
        return TickBatchElement{ &component, &object, object.getTimeClock() };
    }

    static_assert( TickRegistry::kGroupCount == static_cast<uint32>( TickGroup::Count ), "TickRegistry::kGroupCount must match TickGroup" );

    namespace
    {
        /** @brief 파도 키의 오브젝트 안 순번(`TickItem::_waveOrdinal`, uint8)의 상한입니다. 넘는 오브젝트는 파도 대신 칸(Task 모드)으로 간다. */
        constexpr uint8 kMaxWaveOrdinal = std::numeric_limits<uint8>::max();
    } // namespace

    TickTypeDispatch TickTypeDispatchCache::resolve( TickBatchRegistrySubsystem* pBatchRegistry, const Component* pComp )
    {
        const TypeInfo* pType = pComp->getCachedTypeInfo();
        auto            found = _mapTypeDispatch.find( pType );
        if ( found != _mapTypeDispatch.end() )
            return found->second;
        // 표가 없는 매니저(엔진 없는 테스트)는 모든 타입이 Batch 모드의 가상 호출 함수다.
        TickTypeDispatch dispatch = ( pBatchRegistry != nullptr && pType != nullptr ) ? pBatchRegistry->findDispatch( pType ) : TickTypeDispatch{};
        if ( dispatch._pFunction == nullptr )
            dispatch._pFunction = &TickBatchUtil::tickVirtual;
        _mapTypeDispatch.insert_or_assign( pType, dispatch );
        return dispatch;
    }

    TickBatchFunction TickTypeDispatchCache::resolveFunction( TickBatchRegistrySubsystem* pBatchRegistry, const TickItem& item )
    {
        if ( item._subTickID != 0 && item._pComponent->getSubTicks().isGameThread( item._subTickID ) )
            return &TickBatchUtil::tickOnGameThread;
        return resolve( pBatchRegistry, item._pComponent )._pFunction;
    }

    TickRegistry::TickRegistry()
        : _arrListEntry{}
        , _arrListMainEntry{}
        , _arrListWave{}
        , _typeDispatchCache{}
        , _bBatchPathEnabled{ SW_TRUE }
        , _batchGeneration{ 0 } // 처음에는 어차피 모두 다시 훑는다(`_bAllDirty`)
        , _listDirtyObjectID{}
        , _listProcessingObjectID{}
        , _dirtyLock{}
        , _prerequisiteCount{ 0 }
        , _bAllDirty{ SW_TRUE }
        , _bBatchListDirty{ SW_FALSE }
        , _bMainEntryDirty{ SW_FALSE }
        , _pStageGraph{ make_unique<TickStageGraph>() }
    {
    }

    TickRegistry::~TickRegistry() = default;

    const vector<TickStage>& TickRegistry::getStages() const
    {
        return _pStageGraph->getStages();
    }

    uint32 TickRegistry::getStageItemCount() const
    {
        return _pStageGraph->getStageItemCount();
    }

    void TickRegistry::markObjectDirty( GameObject* pObject )
    {
        // 죽어 가는 오브젝트는 파괴 때 레지스트리에서 빠진다(`unregisterObject`). 표시할 것이 없다.
        if ( pObject == nullptr || pObject->isPendingDestroy() )
            return;
        if ( pObject->getTickState( GameObject::TickStateKey{} )._bDirty.exchange( SW_TRUE, std::memory_order_acq_rel ) != SW_FALSE )
            return;
        scoped_lock<spin_lock> lock{ _dirtyLock };
        _listDirtyObjectID.push_back( pObject->getObjectID() );
    }

    void TickRegistry::markAllDirty()
    {
        _bAllDirty.store( SW_TRUE, std::memory_order_release );
    }

    bool TickRegistry::refresh( GameObjectManager& manager )
    {
        // 일괄 틱 타입이 등록 · 해제됐으면(모듈 적재 · 해제) 모두 다시 훑는다 — 오브젝트가 어느 목록에 갈지가 바뀌었고, 내려간 함수를 들고 있으면 안 된다.
        TickBatchRegistrySubsystem* const pBatchRegistry  = manager.getSceneEngineSubsystems()._pTickBatchRegistry;
        const uint32                      batchGeneration = pBatchRegistry != nullptr ? pBatchRegistry->getGeneration() : 0;
        if ( batchGeneration != _batchGeneration )
        {
            _batchGeneration = batchGeneration;
            _typeDispatchCache.clear();
            _bAllDirty.store( SW_TRUE, std::memory_order_release );
        }
        const bool bAll = _bAllDirty.exchange( SW_FALSE, std::memory_order_acq_rel ) != SW_FALSE;
        {
            scoped_lock<spin_lock> lock{ _dirtyLock };
            _listProcessingObjectID.swap( _listDirtyObjectID );
        }
        bool bRefreshedAny = false;
        if ( bAll )
        {
            manager.forEachGameObject( SceneIterationKey{}, [this, &manager]( GameObject* pObject )
            {
                pObject->getTickState( GameObject::TickStateKey{} )._bDirty.store( SW_FALSE, std::memory_order_relaxed );
                refreshObject( manager, pObject );
            } );
            // 모두 훑었으니 개별 표시는 지운다. 죽어 가는 오브젝트의 id 는 어차피 해석이 비었을 것이다.
            _listProcessingObjectID.clear();
            bRefreshedAny = true;
        }
        else
        {
            for ( const uint64 objectID : _listProcessingObjectID )
            {
                // 삭제 대기면 비어 있다. 그 오브젝트는 파괴 때 `unregisterObject` 로 빠진다.
                GameObject* pObject = manager.findGameObjectByID( objectID );
                if ( pObject == nullptr )
                    continue;
                pObject->getTickState( GameObject::TickStateKey{} )._bDirty.store( SW_FALSE, std::memory_order_relaxed );
                refreshObject( manager, pObject );
                bRefreshedAny = true;
            }
            _listProcessingObjectID.clear();
        }
        // `unregisterObject` 만 있었던 프레임도 빈 자리를 메워야 한다(`bRefreshedAny` 와 무관).
        if ( _bBatchListDirty == SW_TRUE )
        {
            commitBatchLists();
            removeEmptyBatchLists();
        }
        if ( _bMainEntryDirty == SW_TRUE )
            sortMainEntries();

        // 모두 다시 훑었으면 타입 함수가 바뀌었을 수 있어 스테이지가 그대로여도 스테이지 일괄 목록을 다시 짓는다.
        _pStageGraph->refresh( manager, bAll, isBatchPathEnabled(), _typeDispatchCache );
        return bRefreshedAny;
    }

    void TickRegistry::refreshObject( GameObjectManager& manager, GameObject* pObject )
    {
        GameObject::TickState& tickState = pObject->getTickState( GameObject::TickStateKey{} );
        TickItemList&          listItem  = tickState._listItem;
        // 지금 버퍼의 위치(칸 · 파도 원소)로 먼저 뺀다 — 버퍼를 다시 지으면 위치를 잃는다.
        removeMembership( pObject );
        listItem.clear();

        uint32 prerequisiteCount = 0;
        for ( Component* pComp : pObject->getComponents() )
        {
            // 나눠 짓는 셀의 컴포넌트는 틱에 들지 않는다 — 드러날 때(`GameObjectManager::releaseStagedGameObjects`) 항목을 다시 만든다.
            const bool bOutsideTick = pComp == nullptr || pComp->isPendingDestroy() || pComp->isStaged();
            if ( bOutsideTick )
                continue;
            if ( pComp->canEverTick() )
            {
                const uint8 group = static_cast<uint8>( pComp->getTickGroup() );
                if ( group < kGroupCount )
                {
                    const vector<SubTickPrerequisite>* pListPrerequisite     = pComp->getSubTicks().findPrerequisites( Component::kMainTickID ); // 주 틱 선행 조건(`addTickPrerequisite`)
                    const uint32                       mainPrerequisiteCount = pListPrerequisite != nullptr ? static_cast<uint32>( pListPrerequisite->size() ) : 0u;

                    TickItem& item         = listItem.emplace_back();
                    item._pComponent       = pComp;
                    item._group            = group;
                    item._orderKey         = static_cast<uint8>( TickPhase::Normal );
                    item._bHasPrerequisite = static_cast<uint8>( mainPrerequisiteCount > 0 ? SW_TRUE : SW_FALSE );
                    item._interval         = pComp->getTickInterval();
                    prerequisiteCount += mainPrerequisiteCount;
                }
            }
            pComp->getSubTicks().forEach( [&listItem, &prerequisiteCount, pComp]( const Component::SubTickRecord& subTick )
            {
                if ( subTick._bActive != SW_TRUE )
                    return;
                const uint8 group = static_cast<uint8>( subTick._group );
                if ( group >= kGroupCount )
                    return;
                const bool bHasPrerequisite = subTick._listPrerequisite.empty() == false;
                // 우선순위는 등록할 때 `kMaxTickPriority` 로 묶였다 — 단계(64 칸)를 넘지 않는다.
                TickItem& item         = listItem.emplace_back();
                item._pComponent       = pComp;
                item._subTickID        = subTick._subTickID;
                item._group            = group;
                item._orderKey         = static_cast<uint8>( static_cast<uint8>( subTick._phase ) + subTick._priority );
                item._bHasPrerequisite = static_cast<uint8>( bHasPrerequisite ? SW_TRUE : SW_FALSE );
                item._interval         = subTick._interval;
                prerequisiteCount += static_cast<uint32>( subTick._listPrerequisite.size() );
            } );
        }

        // (그룹, 선행 조건 여부, 순서 키) 순으로 정렬한다. 같은 키끼리는 컴포넌트 순서 그대로다(안정 정렬). 선행 조건을 가진 항목은 그룹의
        // 끝에 모인다 — 칸은 그 앞까지만 들고, 뒤는 스테이지가 돈다. 오브젝트 하나의 항목은 몇 개뿐이다.
        VectorUtil::sort<SortStability::Stable>( listItem, []( const TickItem& left, const TickItem& right )
        {
            if ( left._group != right._group )
                return left._group < right._group;
            if ( left._bHasPrerequisite != right._bHasPrerequisite )
                return left._bHasPrerequisite < right._bHasPrerequisite;
            return left._orderKey < right._orderKey;
        } );

        // 계층에서 꺼진 오브젝트는 목록에 두지 않는다(언리얼 · 유니티가 꺼진 것의 틱을 목록에서 빼는 것과 같다). 켜지고 꺼질 때
        // `GameObject::refreshActiveInHierarchy` 가 표시하므로 다음 틱 전에 여기로 다시 온다. 항목 버퍼가 다시 지어졌으므로 칸도 새로 쓴다.
        const bool                  bActive        = pObject->isActiveInHierarchy();
        TickBatchRegistrySubsystem* pBatchRegistry = manager.getSceneEngineSubsystems()._pTickBatchRegistry;
        uint32                      cursor         = 0;
        for ( uint32 group = 0; group < kGroupCount; ++group )
        {
            const uint32 begin = cursor;
            while ( true )
            {
                const bool bSameGroupWithoutPrerequisite = cursor < listItem.size() && listItem[cursor]._group == group && listItem[cursor]._bHasPrerequisite == SW_FALSE;
                if ( bSameGroupWithoutPrerequisite == false )
                    break;
                ++cursor;
            }
            const uint32 end = cursor;
            while ( cursor < listItem.size() && listItem[cursor]._group == group )
            {
                ++cursor;
            }
            if ( bActive && begin < end )
                addMembership( pBatchRegistry, pObject, group, begin, end );
        }

        _prerequisiteCount           = _prerequisiteCount - tickState._prerequisiteCount + prerequisiteCount;
        tickState._prerequisiteCount = prerequisiteCount;
        _pStageGraph->refreshObject( manager, *pObject, isBatchPathEnabled() );
    }

    void TickRegistry::setBatchPathEnabled( bool bEnabled )
    {
        const uint8 newValue = bEnabled ? SW_TRUE : SW_FALSE;
        if ( _bBatchPathEnabled == newValue )
            return;
        _bBatchPathEnabled = newValue;
        _pStageGraph->markAllDirty(); // 스테이지 자리 키가 바뀐다(`TickStageItem`) — 증분 끼움이 옛 키의 항목 사이에 들지 않게 다시 짓는다
        _bAllDirty.store( SW_TRUE, std::memory_order_release );
    }

    void TickRegistry::addMembership( TickBatchRegistrySubsystem* pBatchRegistry, GameObject* pObject, uint32 group, uint32 begin, uint32 end )
    {
        GameObject::TickState& tickState = pObject->getTickState( GameObject::TickStateKey{} );
        TickItemList&          listItem  = tickState._listItem;
        // 모드는 그 오브젝트 그룹 항목의 가장 큰 선언이다 — 오브젝트 안 순서를 한 스레드(Task) · 게임 스레드(Main)가 지키게.
        TickMode objectMode = _bBatchPathEnabled == SW_TRUE ? TickMode::Batch : TickMode::Task;
        for ( uint32 index = begin; index < end && objectMode == TickMode::Batch; ++index )
        {
            const TickMode mode = _typeDispatchCache.resolve( pBatchRegistry, listItem[index]._pComponent )._mode;
            objectMode          = MathUtil::max( mode, objectMode );
            // 파도 키의 순번은 uint8 이다 — 같은 순서 키 항목이 256 개를 넘는 오브젝트는 파도 대신 칸으로 간다(순서는 그대로다).
            const bool bOrdinalOverflow  = index > begin && listItem[index - 1]._orderKey == listItem[index]._orderKey && listItem[index - 1]._waveOrdinal == kMaxWaveOrdinal;
            listItem[index]._waveOrdinal = ( index > begin && listItem[index - 1]._orderKey == listItem[index]._orderKey ) ? static_cast<uint8>( listItem[index - 1]._waveOrdinal + 1 ) : 0;
            if ( bOrdinalOverflow )
                objectMode = TickMode::Task;
        }

        if ( objectMode != TickMode::Batch )
        {
            TickObjectEntry entry{};
            entry._pObject                  = pObject;
            entry._pItem                    = listItem.data() + begin;
            entry._itemCount                = end - begin;
            entry._clock                    = pObject->getTimeClock();
            vector<TickObjectEntry>& list   = objectMode == TickMode::Main ? _arrListMainEntry[group] : _arrListEntry[group];
            tickState._arrEntryIndex[group] = static_cast<uint32>( list.size() );
            list.push_back( entry );
            if ( objectMode == TickMode::Main )
                _bMainEntryDirty = SW_TRUE;
            return;
        }

        for ( uint32 index = begin; index < end; ++index )
        {
            TickItem&               item       = listItem[index];
            const TickBatchFunction pFunction  = _typeDispatchCache.resolveFunction( pBatchRegistry, item );
            Wave&                   wave       = getOrCreateWave( group, item._orderKey, item._waveOrdinal );
            TickBatchList*          pBatchList = VectorUtil::findIf( wave._listBatch, [pFunction, &item]( const TickBatchList& batchList )
            { return batchList.isKeyOf( pFunction, item ); } );
            if ( pBatchList == nullptr )
            {
                pBatchList = &wave._listBatch.emplace_back();
                pBatchList->setKey( pFunction, item );
                // 목록마다 구간 하나 — 워커 합인 `GT.Scene.tick.waveRange` 가 어느 타입의 몫인지 가른다. 가상 호출 목록은 타입이 섞여 `virtual` 로, 틱 뒤 큐에 넣기만 하는 게임 스레드 서브틱 목록은 `gameThread` 로 적는다.
                // 목록 키는 함수라, 기반의 일괄 함수를 물려 쓰는 파생 타입은 목록을 처음 만든 타입의 이름에 합쳐진다.
                const hashed_string typeName  = item._pComponent->getTypeName();
                const utf8*         pTypeName = typeName.c_str();
                if ( pFunction == &TickBatchUtil::tickVirtual )
                    pTypeName = "virtual";
                else if ( pFunction == &TickBatchUtil::tickOnGameThread )
                    pTypeName = "gameThread";
                pBatchList->_scopeID = FrameProfilerSubsystem::registerEngineNamedScope( "GT.Scene.tick.type.", pTypeName, nullptr );
            }
            // 타입이 섞이는 목록(가상 호출 · 기반 일괄 함수)은 타입끼리 모이고, 같은 타입은 풀 블록 번호 순이다.
            Component* const      pComp      = item._pComponent;
            const TypeInfo* const pType      = pComp->getCachedTypeInfo();
            const uint32          typeID     = pType != nullptr ? pType->_typeID : 0u;
            const uint32          blockIndex = pComp->getPoolEntry() != nullptr ? pComp->getPoolEntry()->_pool.getBlockIndex( pComp ) : constant::InvalidIndex::kUint32;
            item._batchKey                   = ( static_cast<uint64>( typeID ) << 32 ) | blockIndex;
            pBatchList->_listPending.push_back( TickBatchList::PendingElement{
                item._batchKey, TickBatchElement::make( *pComp, *pObject ) } );
            _bBatchListDirty = SW_TRUE;
        }
    }

    void TickRegistry::commitBatchLists()
    {
        _bBatchListDirty = SW_FALSE;
        for ( vector<Wave>& listWave : _arrListWave )
        {
            for ( Wave& wave : listWave )
            {
                for ( TickBatchList& batchList : wave._listBatch )
                {
                    vector<TickBatchElement>&              listElement = batchList._listElement;
                    vector<uint64>&                        listKey     = batchList._listSortKey;
                    vector<TickBatchList::PendingElement>& listPending = batchList._listPending;
                    if ( batchList._removedCount == 0 && listPending.empty() )
                        continue;

                    // 하나만 바뀌어도 목록 전체를 훑는다 — 검사 빌드의 `vector` 접근(원소마다 원자 갱신 둘)이 옮기기보다 비싸 주소를 한 번만 뜬다.
                    size_t keptCount = listElement.size();
                    if ( batchList._removedCount > 0 )
                    {
                        TickBatchElement* const pElement     = listElement.data();
                        uint64* const           pKey         = listKey.data();
                        const size_t            elementCount = keptCount;
                        keptCount                            = 0;
                        for ( size_t index = 0; index < elementCount; ++index )
                        {
                            if ( pElement[index]._pComponent == nullptr )
                                continue;
                            pElement[keptCount] = pElement[index];
                            pKey[keptCount]     = pKey[index];
                            ++keptCount;
                        }
                        batchList._removedCount = 0;
                    }

                    VectorUtil::sort<SortStability::Stable>( listPending, []( const TickBatchList::PendingElement& left, const TickBatchList::PendingElement& right )
                    { return left._sortKey < right._sortKey; } );
                    // 뒤에서부터 병합한다 — 새 원소보다 앞인 원소는 옮기지 않는다.
                    size_t writeCount = keptCount + listPending.size();
                    listElement.resize( writeCount );
                    listKey.resize( writeCount );
                    TickBatchElement* const                    pElement = listElement.data(); // `resize` 가 자리를 옮겼을 수 있다
                    uint64* const                              pKey     = listKey.data();
                    const TickBatchList::PendingElement* const pPending = listPending.data();
                    for ( size_t addCount = listPending.size(); addCount > 0; --writeCount )
                    {
                        if ( keptCount > 0 && pKey[keptCount - 1] > pPending[addCount - 1]._sortKey )
                        {
                            --keptCount;
                            pElement[writeCount - 1] = pElement[keptCount];
                            pKey[writeCount - 1]     = pKey[keptCount];
                        }
                        else
                        {
                            --addCount;
                            pElement[writeCount - 1] = pPending[addCount]._element;
                            pKey[writeCount - 1]     = pPending[addCount]._sortKey;
                        }
                    }
                    listPending.clear();
                }
            }
        }
    }

    TickRegistry::Wave& TickRegistry::getOrCreateWave( uint32 group, uint8 orderKey, uint8 ordinal )
    {
        // 파도는 (orderKey, ordinal) 순이다.
        vector<Wave>& listWave = _arrListWave[group];
        const auto    waveIt   = std::lower_bound( listWave.begin(), listWave.end(), make_pair( orderKey, ordinal ), []( const Wave& wave, const pair<uint8, uint8>& key )
        { return make_pair( wave._orderKey, wave._ordinal ) < key; } );
        const size_t  position = static_cast<size_t>( waveIt - listWave.begin() );
        const bool    bFound   = waveIt != listWave.end() && waveIt->_orderKey == orderKey && waveIt->_ordinal == ordinal;
        if ( bFound )
            return *waveIt;
        Wave created{};
        created._orderKey = orderKey;
        created._ordinal  = ordinal;
        listWave.insert( listWave.begin() + static_cast<ptrdiff_t>( position ), std::move( created ) );
        return listWave[position];
    }

    void TickRegistry::removeEntry( vector<TickObjectEntry>& listEntry, uint32 group, uint32 index )
    {
        const TickObjectEntry moved                                                      = listEntry.back();
        listEntry[index]                                                                 = moved;
        moved._pObject->getTickState( GameObject::TickStateKey{} )._arrEntryIndex[group] = index;
        listEntry.pop_back();
    }

    void TickRegistry::sortMainEntries()
    {
        _bMainEntryDirty = SW_FALSE;
        for ( uint32 group = 0; group < kGroupCount; ++group )
        {
            vector<TickObjectEntry>& listMain = _arrListMainEntry[group];
            VectorUtil::sort( listMain, []( const TickObjectEntry& left, const TickObjectEntry& right )
            { return left._pObject->getObjectID() < right._pObject->getObjectID(); } );
            for ( size_t index = 0; index < listMain.size(); ++index )
            {
                listMain[index]._pObject->getTickState( GameObject::TickStateKey{} )._arrEntryIndex[group] = static_cast<uint32>( index );
            }
        }
    }

    void TickRegistry::removeWaveElement( GameObject* pObject, TickItem& item )
    {
        const uint64 key = item._batchKey;
        item._batchKey   = TickItem::kNotInBatch;
        for ( Wave& wave : _arrListWave[item._group] )
        {
            if ( wave._orderKey != item._orderKey || wave._ordinal != item._waveOrdinal )
                continue;
            // 한 오브젝트의 원소는 파도마다 하나라, 키가 같고 이 오브젝트인 원소가 이 항목이다(서브틱 목록이 달라도 파도는 다르다).
            for ( TickBatchList& batchList : wave._listBatch )
            {
                const vector<uint64>& listKey = batchList._listSortKey;
                for ( size_t index = static_cast<size_t>( std::lower_bound( listKey.begin(), listKey.end(), key ) - listKey.begin() );
                      index < listKey.size() && listKey[index] == key; ++index )
                {
                    TickBatchElement& element = batchList._listElement[index];
                    if ( element._pObject != pObject )
                        continue;
                    element = TickBatchElement{}; // 키는 남긴다 — 이분 탐색이 그대로다
                    ++batchList._removedCount;
                    _bBatchListDirty = SW_TRUE;
                    return;
                }
                // 아직 병합 전인 원소(한 `refresh` 안에서 같은 오브젝트를 두 번 다시 만든 경우)
                const TickBatchList::PendingElement* const pPending = VectorUtil::findIf( batchList._listPending, [key, pObject]( const TickBatchList::PendingElement& pending )
                { return pending._sortKey == key && pending._element._pObject == pObject; } );
                if ( pPending != nullptr )
                {
                    batchList._listPending.erase( batchList._listPending.begin() + ( pPending - batchList._listPending.data() ) );
                    return;
                }
            }
            return;
        }
    }

    void TickRegistry::removeMembership( GameObject* pObject )
    {
        GameObject::TickState& tickState = pObject->getTickState( GameObject::TickStateKey{} );
        for ( TickItem& item : tickState._listItem )
        {
            if ( item._batchKey != TickItem::kNotInBatch )
                removeWaveElement( pObject, item );
        }
        for ( uint32 group = 0; group < kGroupCount; ++group )
        {
            uint32& index = tickState._arrEntryIndex[group];
            if ( index == kNotInList )
                continue;
            vector<TickObjectEntry>& listTask = _arrListEntry[group];
            vector<TickObjectEntry>& listMain = _arrListMainEntry[group];
            if ( index < listTask.size() && listTask[index]._pObject == pObject )
            {
                removeEntry( listTask, group, index );
            }
            else if ( index < listMain.size() && listMain[index]._pObject == pObject )
            {
                removeEntry( listMain, group, index );
                _bMainEntryDirty = SW_TRUE;
            }
            index = kNotInList;
        }
    }

    void TickRegistry::removeEmptyBatchLists()
    {
        for ( vector<Wave>& listWave : _arrListWave )
        {
            // 목록 · 파도의 자리는 아무도 들지 않는다(항목은 정렬 키만 든다) — 순서를 지켜 걷기만 한다.
            for ( Wave& wave : listWave )
            {
                (void)VectorUtil::removeIf( wave._listBatch, []( const TickBatchList& batchList )
                { return batchList._listElement.empty(); } );
            }
            (void)VectorUtil::removeIf( listWave, []( const Wave& wave )
            { return wave._listBatch.empty(); } );
        }
    }

    void TickRegistry::unregisterObject( GameObject* pObject )
    {
        if ( pObject == nullptr )
            return;
        removeMembership( pObject );
        _pStageGraph->unregisterObject( pObject->getObjectID() );
        GameObject::TickState& tickState = pObject->getTickState( GameObject::TickStateKey{} );
        _prerequisiteCount -= tickState._prerequisiteCount;
        tickState._prerequisiteCount = 0;
        tickState._listItem.clear();
    }

    void TickRegistry::clear()
    {
        // 오브젝트가 든 위치(`GameObject::TickState::_arrEntryIndex` · 항목의 `_batchKey`)는 낡지만, 빼는 쪽이 거기에 자기가 있는지 보고 빼므로 다음 `refresh` 가 안전하게 다시 넣는다.
        for ( uint32 group = 0; group < kGroupCount; ++group )
        {
            _arrListEntry[group].clear();
            _arrListMainEntry[group].clear();
            _arrListWave[group].clear();
        }
        _typeDispatchCache.clear();
        {
            scoped_lock<spin_lock> lock{ _dirtyLock };
            _listDirtyObjectID.clear();
        }
        _listProcessingObjectID.clear();
        _prerequisiteCount = 0;
        _bBatchListDirty   = SW_FALSE;
        _bMainEntryDirty   = SW_FALSE;
        _pStageGraph->clear();
        _bAllDirty.store( SW_TRUE, std::memory_order_release );
    }
} // namespace sw
