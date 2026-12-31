/**
 * @file SceneTransformHierarchy.cpp
 * @brief 트랜스폼 계층 구현입니다. 틱 중 쓰기의 적용 · 배치 쓰기 · 로컬 값이 바뀐 칸의 뒤처리 · 플러시(더티 루트만, 루트 단위 병렬, DFS 스택은 슬롯별).
 */
#include "pch.h"

#include "Engine/World/Object/Component/SceneTransformHierarchy.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/SceneMoveQueue.h"
#include "Engine/World/Object/Component/SceneTransformStorageSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"

namespace sw
{
    namespace
    {
        /** @brief 이 스레드가 쓰기 큐에 올린 건의 순번입니다(`TickOrderKey::_sequence`). 키의 앞 칸이 모두 같은 건은 한 스레드가 넣으므로 스레드마다 세어도 된다. */
        thread_local uint64 t_writeSequence = 0;

        struct SceneTransformHierarchyInternal
        {
            /** @brief 배치를 나눌 대상 버킷의 최대 수입니다. 잡 하나가 버킷 몇 개를 돕니다. */
            static constexpr uint32 kMaxBatchBucketCount = 64;

            /** @brief 배치 버킷 하나가 맡는 componentID 연속 구간의 크기(2 의 거듭제곱 지수)입니다. 256 개씩 묶어 돌려 가며 버킷에 줍니다. */
            static constexpr uint32 kBatchBucketRunShift = 8;

            /**
             * @brief 배치 건이 갈 버킷입니다. 같은 대상(componentID)은 늘 같은 버킷이라 한 워커가 배열 순서대로 씁니다.
             * @details componentID 를 256 개씩 묶은 연속 구간을 돌려 가며 버킷에 줍니다. 이웃한 컴포넌트(이웃한 칸)가 같은 버킷이라 워커끼리
             *          칸의 캐시 라인을 나눠 쓰지 않습니다. 주의: 나머지(`id % 버킷 수`)로 나누면 이웃한 칸을 서로 다른 워커가 써(캐시 라인
             *          핑퐁) 잎 루트 8000 건이 150 → 450 us 가 된다(Release p50). 최솟값 · 최댓값으로 구간을 나누면 한 번 더 훑어야 합니다.
             */
            static uint32 computeBatchBucket( const SceneTransformWrite& write, uint32 bucketCount )
            {
                return static_cast<uint32>( ( write._handle.getComponentID() >> kBatchBucketRunShift ) % bucketCount );
            }

            /** @brief 배치의 대상(componentID)이 엄격히 늘어나면 true 입니다 — 같은 핸들이 둘일 수 없어 연속 구간으로 나눠도 안전합니다. */
            static bool hasStrictlyIncreasingTargets( const SceneTransformWrite* pWrite, uint32 count )
            {
                for ( uint32 index = 1; index < count; ++index )
                {
                    if ( pWrite[index]._handle.getComponentID() <= pWrite[index - 1]._handle.getComponentID() )
                        return false;
                }
                return true;
            }

            /**
             * @brief 틱 큐 건의 적용 순서입니다 — 대상(componentID), 순서 키. 같은 대상의 건이 연속하고 마지막이 이깁니다.
             * @details 대상 다음은 미룬 일(`DeferredDelegateQueue::flush`)과 같은 키다. 스테이지가 선행 항목에 앞 순번을 주므로
             *          뒤 디스패치의 쓰기가 이긴다(쓴 오브젝트를 먼저 보면 id 가 큰 선행 항목의 쓰기가 뒤 항목의 쓰기를 덮었다).
             */
            template <typename TOrderedWrite>
            static bool isWriteOrderedBefore( const TOrderedWrite& left, const TOrderedWrite& right )
            {
                if ( left._targetID != right._targetID )
                    return left._targetID < right._targetID;
                return left._key.isBefore( right._key );
            }

            /** @brief 핸들을 씬 컴포넌트로 풉니다(리플렉션 캐스트 없이 플래그 비트로). 씬 컴포넌트가 아니거나 죽었으면 nullptr 입니다. */
            static SceneComponent* resolveSceneComponent( GameObjectManager& manager, ComponentHandle handle )
            {
                Component* pComp = manager.resolveComponent( handle );
                if ( pComp == nullptr || pComp->isSceneComponent() == false )
                    return nullptr;
                return static_cast<SceneComponent*>( pComp );
            }

            /**
             * @brief 한 루트 아래의 월드 트랜스폼을 갱신합니다(명시적 스택을 쓰는 DFS).
             * @details 스택 버퍼는 부르는 쪽이 준다. 서로 다른 루트의 서브트리는 겹치지 않으므로 잡 사이에 공유 쓰기가
             *          없다. 예외는 하나, 메시 컴포넌트가 렌더 더티를 기록하는 `PrimitiveRegistry` 인데 잠금 없는 원자 플래그다.
             */
            static void flushSubtree( SceneComponent* pRoot, bool bParentChanged, SceneTransformHierarchy::FlushStack& stack )
            {
                if ( pRoot == nullptr )
                    return;

                // 깊은 계층에서 스택이 넘치지 않도록 명시적 스택으로 도는 DFS. 원소는 (노드, 부모가 바뀌었나).
                stack.clear();
                stack.emplace_back( pRoot, bParentChanged );

                while ( stack.empty() == false )
                {
                    auto [node, parentDirty] = stack.back();
                    stack.pop_back();

                    if ( node == nullptr )
                        continue;

                    const bool bNeedsUpdate = parentDirty || node->isTransformDirty();
                    if ( bNeedsUpdate )
                        node->updateWorldTransformFromParent();

                    if ( bNeedsUpdate || node->hasDirtyDescendant() )
                    {
                        const vector<SceneComponent*>& listChild = node->getChildren();
                        for ( auto it = listChild.rbegin(); it != listChild.rend(); ++it )
                        {
                            stack.emplace_back( *it, bNeedsUpdate );
                        }
                    }
                    node->clearDirtyDescendant();
                }
            }
        };
    } // namespace

    SceneTransformHierarchy::SceneTransformHierarchy()
        : _listDirtyRoot{}
        , _listThreadScratch{}
        , _pThreadScratch{ nullptr }
        , _threadScratchCount{ 0 }
        , _listActiveScratchSlot{}
        , _listActiveScratchStart{}
        , _listOrderedWrite{}
        , _listWriteGroupStart{}
        , _listBatchBucket{}
        , _listScratchStack{}
        , _dirtyGeneration{ 1 }
    {
    }

    void SceneTransformHierarchy::registerRoot( SceneComponent* pComp )
    {
        // 컴포넌트는 더티로 태어난다. 루트가 되는 순간 플러시 목록에 올라야 첫 플러시가 월드 캐시를 만든다.
        const bool bNeedsFlush = pComp != nullptr && ( pComp->isTransformDirty() || pComp->hasDirtyDescendant() );
        if ( bNeedsFlush )
            queueDirtyRoot( pComp );
    }

    void SceneTransformHierarchy::unregisterRoot( SceneComponent* pComp )
    {
        if ( pComp == nullptr )
            return;

        // 더 이상 루트가 아니다. 플러시 목록에서도 뺀다(부모 아래로 들어갔으면 그 루트가 대신 오른다). 자리를 알면 O(1),
        // 병렬 스크래치에 있어 모르면(배치 도중의 재부모는 금지라 실제로는 없다) 훑는다.
        if ( pComp->_bQueuedDirtyRoot.exchange( SW_FALSE, std::memory_order_acq_rel ) != SW_FALSE )
        {
            // 빈 자리를 끝 원소로 메우고 옮긴 원소의 자리 번호를 고친다(`pComp` 의 번호는 먼저 맞춰 둔다).
            const uint32 dirtyIndex = pComp->_dirtyRootIndex;
            if ( dirtyIndex < _listDirtyRoot.size() && _listDirtyRoot[dirtyIndex] == pComp )
            {
                VectorUtil::removeAtSwapTracked( _listDirtyRoot, *pComp, &SceneComponent::_dirtyRootIndex, SceneComponent::kNotInList );
            }
            else
            {
                const optional<uint32> found = VectorUtil::findIndex<uint32>( _listDirtyRoot, pComp );
                if ( found.has_value() )
                {
                    pComp->_dirtyRootIndex = *found;
                    VectorUtil::removeAtSwapTracked( _listDirtyRoot, *pComp, &SceneComponent::_dirtyRootIndex, SceneComponent::kNotInList );
                }
                for ( ThreadScratch& scratch : _listThreadScratch )
                {
                    for ( SceneComponent*& pQueued : scratch._listDirtyRoot )
                    {
                        if ( pQueued == pComp )
                            pQueued = nullptr; // 병합·플러시가 빈 자리를 건너뛴다
                    }
                }
            }
            pComp->_dirtyRootIndex = SceneComponent::kNotInList;
        }
    }

    bool SceneTransformHierarchy::tryMarkQueued( SceneComponent* pRoot )
    {
        return pRoot->_bQueuedDirtyRoot.exchange( SW_TRUE, std::memory_order_acq_rel ) == SW_FALSE;
    }

    void SceneTransformHierarchy::queueDirtyRoot( SceneComponent* pRoot )
    {
        if ( pRoot == nullptr || tryMarkQueued( pRoot ) == false )
            return;
        pRoot->_dirtyRootIndex = static_cast<uint32>( _listDirtyRoot.size() );
        _listDirtyRoot.push_back( pRoot );
    }

    void SceneTransformHierarchy::queueDirtyRootParallel( SceneComponent* pRoot )
    {
        if ( pRoot == nullptr || tryMarkQueued( pRoot ) == false )
            return;
        // 스크래치는 배치가 시작하기 전(mergeQueuedDirtyRoots 의 짝)에 슬롯 수만큼 잡혀 있다. 여기서는 자기 칸만 만진다.
        const uint32 slot = EngineThreadAccess::getParallelScratchSlot();
        if ( slot < _threadScratchCount )
        {
            _pThreadScratch[slot]._listDirtyRoot.push_back( pRoot );
        }
        else
        {
            // 서비스가 묶이지 않은 곳(테스트 · 도구)은 직렬이라 본 목록에 바로 올린다.
            pRoot->_dirtyRootIndex = static_cast<uint32>( _listDirtyRoot.size() );
            _listDirtyRoot.push_back( pRoot );
        }
    }

    void SceneTransformHierarchy::prepareThreadScratch()
    {
        const uint32 slotCount = EngineThreadAccess::getParallelScratchSlotCount();
        if ( _listThreadScratch.size() < slotCount )
            _listThreadScratch.resize( slotCount );
        _pThreadScratch     = _listThreadScratch.data();
        _threadScratchCount = static_cast<uint32>( _listThreadScratch.size() );
    }

    void SceneTransformHierarchy::mergeQueuedDirtyRoots()
    {
        prepareThreadScratch();
        for ( ThreadScratch& scratch : _listThreadScratch )
        {
            vector<SceneComponent*>& listScratch = scratch._listDirtyRoot;
            if ( listScratch.empty() )
                continue;
            const size_t firstIndex = _listDirtyRoot.size();
            _listDirtyRoot.insert( _listDirtyRoot.end(), listScratch.begin(), listScratch.end() );
            listScratch.clear();
            // 스크래치에 있던 동안은 자리를 몰랐다. 본 목록에 들어온 지금 적는다.
            for ( size_t index = firstIndex; index < _listDirtyRoot.size(); ++index )
            {
                if ( _listDirtyRoot[index] != nullptr )
                    _listDirtyRoot[index]->_dirtyRootIndex = static_cast<uint32>( index );
            }
        }
    }

    void SceneTransformHierarchy::beginTickWrites()
    {
        prepareThreadScratch();
        const auto reserveMaxCapacity = [this]( auto pMemberList )
        {
            size_t capacity = 0;
            for ( const ThreadScratch& scratch : _listThreadScratch )
            {
                capacity = MathUtil::max( capacity, ( scratch.*pMemberList ).capacity() );
            }
            for ( ThreadScratch& scratch : _listThreadScratch )
            {
                ( scratch.*pMemberList ).reserve( capacity );
            }
        };
        reserveMaxCapacity( &ThreadScratch::_listDirtyRoot );
        reserveMaxCapacity( &ThreadScratch::_listWrite );
        reserveMaxCapacity( &ThreadScratch::_listWriteKey );
        reserveMaxCapacity( &ThreadScratch::_listPendingSlot );
        reserveMaxCapacity( &ThreadScratch::_listTeleport );
    }

    vector<uint32>* SceneTransformHierarchy::findPendingSlotList()
    {
        const uint32 slot = EngineThreadAccess::getParallelScratchSlot();
        return ( slot < _threadScratchCount ) ? &_pThreadScratch[slot]._listPendingSlot : nullptr;
    }

    bool SceneTransformHierarchy::queueWriteParallel( const SceneTransformWrite& write )
    {
        const uint32 slot = EngineThreadAccess::getParallelScratchSlot();
        if ( slot >= _threadScratchCount )
            return false;

        vector<SceneTransformWrite>& listSlot = _pThreadScratch[slot]._listWrite;
        vector<TickOrderKey>&        listKey  = _pThreadScratch[slot]._listWriteKey;
        const TickOrderKey           key      = StructuralChangeBuffer::getThreadState().computeOrderKey( t_writeSequence++ );
        // 같은 오브젝트의 틱이 같은 디스패치에서 같은 컴포넌트에 잇따라 쓰면 한 건으로 합친다. 마지막 값이 이긴다(세터를 차례로 부른 것과 같다). 쓴 오브젝트 · 디스패치 ·
        // 병렬 for 블록이 다르면 합치지 않는다 — 합친 건은 앞 건의 순서 키를 들고 있어, 사이에 다른 스레드가 쓴 건(같은 오브젝트의 다음 파도 포함)과의 순서가 틀어진다.
        const bool bMergeableWrite = listSlot.empty() == false && listSlot.back()._handle == write._handle && listKey.back().isSameSpan( key );
        if ( bMergeableWrite )
        {
            SceneTransformWrite& last = listSlot.back();
            SceneTransformPage::forEachLocalBit( write.getValueMask(), [&]( SceneTransformPage::LocalValueBit bit )
            { last.setValue( bit, write.getValue( bit ) ); } );
            return true;
        }
        listSlot.push_back( write );
        listKey.push_back( key );
        return true;
    }

    bool SceneTransformHierarchy::queueTeleportParallel( SceneComponent& target, TeleportType type )
    {
        const uint32 slot = EngineThreadAccess::getParallelScratchSlot();
        if ( slot >= _threadScratchCount )
            return false;
        _pThreadScratch[slot]._listTeleport.push_back( QueuedTeleport{ &target, type } );
        return true;
    }

    void SceneTransformHierarchy::clearQueuedWrites()
    {
        for ( ThreadScratch& scratch : _listThreadScratch )
        {
            scratch._listWrite.clear();
            scratch._listWriteKey.clear();
            scratch._listPendingSlot.clear();
            scratch._listTeleport.clear();
        }
    }

    void SceneTransformHierarchy::notifyWorldUpdated( SceneTransformPage& page, uint32 pageIndex, PrimitiveRegistry* pRegistry )
    {
        // 렌더 프리미티브는 칸에 적힌 번호로 레지스트리에 바로 찍는다(메시 컴포넌트는 훅을 끈다). 그 밖의 파생은 알림 비트로 훅을 받는다.
        const uint32 primitiveIndex = page._arrPrimitiveIndex[pageIndex];
        if ( primitiveIndex != SceneTransformPage::kNoPrimitive && pRegistry != nullptr )
            pRegistry->markTransformDirty( primitiveIndex );
        SceneComponent* pOwner = page._arrOwner[pageIndex];
        if ( EnumUtil::hasAnyFlag( page._arrFlag[pageIndex], SceneTransformPage::SlotFlag::NotifyOwner ) && pOwner != nullptr )
            pOwner->onWorldTransformUpdated();
        // 움직임을 듣는 구독자의 줄(`SceneMoveQueue`) — 아직 서지 않은 비트가 있을 때만 세운다.
        const uint8 moveMask = static_cast<uint8>( page._arrMoveInterest[pageIndex] & ~page._arrMoveQueued[pageIndex] );
        if ( moveMask != 0 && pOwner != nullptr )
            SceneMoveQueue::queueMoved( *pOwner, moveMask );
    }

    bool SceneTransformHierarchy::applyLocalChange( SceneTransformPage& page, uint32 pageIndex, PrimitiveRegistry* pRegistry )
    {
        constexpr SceneTransformPage::SlotFlag kLinked = EnumUtil::setFlag( SceneTransformPage::SlotFlag::HasParent, SceneTransformPage::SlotFlag::HasChildren );
        if ( EnumUtil::hasAnyFlag( page._arrFlag[pageIndex], kLinked ) == false )
        {
            // 잎 루트다. 순서를 기다릴 부모도 내려갈 자식도 없으니 여기서 곧장 월드를 만든다 — 컴포넌트를 만지지 않는다.
            SceneTransformStorageSubsystem::composeWorld( page, pageIndex, nullptr, nullptr );
            notifyWorldUpdated( page, pageIndex, pRegistry );
            return true;
        }

        // 계층이 있는 것은 소유 컴포넌트를 거쳐 더티를 세우고 루트를 올린다. 플러시가 위에서부터 내려간다.
        SceneComponent* pOwner = page._arrOwner[pageIndex];
        if ( pOwner != nullptr )
            pOwner->markHierarchyDirtyParallel();
        return false;
    }

    bool SceneTransformHierarchy::applyPendingSlot( SceneTransformStorageSubsystem& storage, uint32 transformSlot, PrimitiveRegistry& registry )
    {
        SceneTransformPage* pPage = storage.findPage( transformSlot );
        if ( pPage == nullptr )
            return false;
        SceneTransformPage&                     page        = *pPage;
        const uint32                            pageIndex   = transformSlot & SceneTransformPage::kSlotMask;
        const SceneTransformPage::LocalValueBit pendingMask = page._arrPendingMask[pageIndex];
        page._arrPendingMask[pageIndex]                     = SceneTransformPage::LocalValueBit::None;

        bool bChanged = false;
        SceneTransformPage::forEachLocalBit( pendingMask, [&]( SceneTransformPage::LocalValueBit bit )
        {
            if ( page.writeLocalValue( pageIndex, bit, page.getPendingValueRef( pageIndex, bit ) ) )
                bChanged = true;
        } );
        if ( bChanged == false )
            return false;

        // 잎 루트의 컴포넌트가 이미 더티였다면(틱 전에 쓰였고 플러시 전) 더티 목록에 올라 있어 플러시가 한 번 더 합성한다. 값은 같다.
        // 그 더티를 내리려면 컴포넌트를 만져야 하는데, 이 길은 그것을 피하려고 칸만 본다.
        (void)applyLocalChange( page, pageIndex, &registry ); // 값은 이미 바뀌었다(위) — 뒤처리의 결과는 여기서 쓰지 않는다
        return true;
    }

    bool SceneTransformHierarchy::applyWrite( SceneComponent& target, const SceneTransformWrite& write )
    {
        SceneTransformPage& page      = *target._pTransformPage;
        const uint32        pageIndex = target.getPageIndex();
        bool                bChanged  = false;
        SceneTransformPage::forEachLocalBit( write.getValueMask(), [&]( SceneTransformPage::LocalValueBit bit )
        {
            if ( page.writeLocalValue( pageIndex, bit, write.getValue( bit ) ) )
                bChanged = true;
        } );
        if ( bChanged == false )
            return false;

        PrimitiveRegistry* pRegistry = ( target._pManager != nullptr ) ? &target._pManager->getPrimitiveRegistry() : nullptr;
        if ( applyLocalChange( page, pageIndex, pRegistry ) )
            target._bIsTransformDirty.store( SW_FALSE, std::memory_order_relaxed );
        return true;
    }

    uint32 SceneTransformHierarchy::applyWriteRange( GameObjectManager& manager, const SceneTransformWrite* pWrite, uint32 start, uint32 end, bool bUseCachedTarget )
    {
        uint32 changedCount = 0;
        for ( uint32 index = start; index < end; ++index )
        {
            SceneComponent* pScene = ( bUseCachedTarget && pWrite[index]._pTarget != nullptr )
                                       ? pWrite[index]._pTarget
                                       : SceneTransformHierarchyInternal::resolveSceneComponent( manager, pWrite[index]._handle );
            if ( pScene == nullptr || pScene->isPendingDestroy() )
                continue;
            if ( applyWrite( *pScene, pWrite[index] ) )
                ++changedCount;
        }
        return changedCount;
    }

    uint32 SceneTransformHierarchy::applyPendingSlots( PrimitiveRegistry& registry )
    {
        uint32 totalCount = 0;
        _listActiveScratchSlot.clear();
        _listActiveScratchStart.clear();
        for ( uint32 slot = 0; slot < _threadScratchCount; ++slot )
        {
            if ( _pThreadScratch[slot]._listPendingSlot.empty() )
                continue;
            _listActiveScratchSlot.push_back( slot );
            _listActiveScratchStart.push_back( totalCount );
            totalCount += static_cast<uint32>( _pThreadScratch[slot]._listPendingSlot.size() );
        }
        if ( totalCount == 0 )
            return 0;
        _listActiveScratchStart.push_back( totalCount );
        // 자기 오브젝트에 쓴 틱 쓰기(대기 칸) 수다. 아래 `queuedWrites` 와 합하면 틱 중 세터가 남긴 일의 전부다.
        SW_PROFILE_COUNT( "GT.Scene.tick.pendingSlots", totalCount );

        // 스레드 목록들을 이어 붙인 번호 공간 [0, totalCount) 를 고르게 자른다. 칸 하나는 처음 대기에 든 스레드의 목록에만 있으므로 워커끼리
        // 같은 칸을 만지지 않는다. 목록 하나를 잡 하나로 주면 가장 많이 틱한 스레드(먼저 청크를 집는 게임 스레드)의 목록이 합류를 붙잡는다.
        struct PendingSlotJob
        {
            SceneTransformStorageSubsystem* _pStorage{ nullptr };
            PrimitiveRegistry*              _pRegistry{ nullptr };
            const ThreadScratch*            _pScratch{ nullptr };
            const uint32*                   _pActiveSlot{ nullptr };
            const uint32*                   _pActiveStart{ nullptr }; ///< 목록마다 시작 번호, 끝에 전체 수(`activeCount + 1` 개)
            uint32                          _activeCount{ 0 };
            atomic<uint32>                  _changedCount{ 0 };

            void applyRange( uint32 start, uint32 end )
            {
                // start 를 담은 목록: 시작 번호가 start 보다 큰 첫 목록의 바로 앞.
                uint32 listIndex    = static_cast<uint32>( std::upper_bound( _pActiveStart, _pActiveStart + _activeCount, start ) - _pActiveStart ) - 1u;
                uint32 changedCount = 0;
                for ( uint32 cursor = start; cursor < end && listIndex < _activeCount; ++listIndex )
                {
                    const vector<uint32>& listSlot   = _pScratch[_pActiveSlot[listIndex]]._listPendingSlot;
                    const uint32          listBegin  = _pActiveStart[listIndex];
                    const uint32          rangeEnd   = MathUtil::min( end, _pActiveStart[listIndex + 1] );
                    const uint32*         pSlotIndex = listSlot.data();
                    for ( ; cursor < rangeEnd; ++cursor )
                    {
                        if ( applyPendingSlot( *_pStorage, pSlotIndex[cursor - listBegin], *_pRegistry ) )
                            ++changedCount;
                    }
                }
                if ( changedCount > 0 )
                    _changedCount.fetch_add( changedCount, std::memory_order_relaxed );
            }
        };
        PendingSlotJob job{};
        job._pStorage     = &engine::EngineScopeUtil::getSubsystem<SceneTransformStorageSubsystem>();
        job._pRegistry    = &registry;
        job._pScratch     = _pThreadScratch;
        job._pActiveSlot  = _listActiveScratchSlot.data();
        job._pActiveStart = _listActiveScratchStart.data();
        job._activeCount  = static_cast<uint32>( _listActiveScratchSlot.size() );
        EngineThreadAccess::parallelFor( totalCount, ParallelSchedule::serialBelow( kParallelWriteCount ), SW_DELEGATE_METHOD( ParallelBlockDelegate, &PendingSlotJob::applyRange, &job ) );
        return job._changedCount.load( std::memory_order_relaxed );
    }

    uint32 SceneTransformHierarchy::applyOrderedWrites( const OrderedTickWrite* pOrdered, uint32 start, uint32 end )
    {
        uint32 changedCount = 0;
        for ( uint32 index = start; index < end; ++index )
        {
            const SceneTransformWrite& write   = *pOrdered[index]._pWrite;
            SceneComponent*            pTarget = write._pTarget;
            if ( pTarget == nullptr || pTarget->isPendingDestroy() )
                continue;
            if ( applyWrite( *pTarget, write ) )
                ++changedCount;
        }
        return changedCount;
    }

    uint32 SceneTransformHierarchy::applyQueuedWriteSlots()
    {
        // 틱 큐의 대상은 같은 `tick()` 안에서 쌓이고 적용되므로 건이 든 `_pTarget` 을 믿는다(핸들을 다시 풀지 않는다).
        _listOrderedWrite.clear();
        for ( uint32 slot = 0; slot < _threadScratchCount; ++slot )
        {
            const vector<SceneTransformWrite>& listWrite = std::as_const( _pThreadScratch[slot]._listWrite );
            const vector<TickOrderKey>&        listKey   = std::as_const( _pThreadScratch[slot]._listWriteKey );
            for ( size_t index = 0; index < listWrite.size(); ++index )
            {
                _listOrderedWrite.push_back( OrderedTickWrite{ &listWrite[index], listWrite[index]._handle.getComponentID(), listKey[index] } );
            }
        }
        const uint32 totalCount = static_cast<uint32>( _listOrderedWrite.size() );
        if ( totalCount == 0 )
            return 0;
        SW_PROFILE_COUNT( "GT.Scene.tick.queuedWrites", totalCount );

        // 대상 단위로 정렬한다. 같은 대상의 건이 연속하고, 그 안은 순서 키 순이다 — 이기는 값이 스레드 배정과 무관하다.
        // 다른 오브젝트에 쓰는 건만 여기 오므로(자기 오브젝트는 대기 칸) 수가 작다.
        VectorUtil::sort( _listOrderedWrite, &SceneTransformHierarchyInternal::isWriteOrderedBefore<OrderedTickWrite> );
        if ( totalCount < kParallelWriteCount )
            return applyOrderedWrites( _listOrderedWrite.data(), 0, totalCount );

        // 대상 경계에서만 자른다 — 한 컴포넌트는 한 워커만 쓴다.
        const uint32 slotCount = MathUtil::max( 1u, EngineThreadAccess::getParallelScratchSlotCount() );
        const uint32 groupSize = MathUtil::max( kParallelWriteCount / 4, totalCount / ( slotCount * 2 ) );
        _listWriteGroupStart.clear();
        _listWriteGroupStart.push_back( 0 );
        for ( uint32 index = 1; index < totalCount; ++index )
        {
            const bool bSameTarget = _listOrderedWrite[index]._targetID == _listOrderedWrite[index - 1]._targetID;
            if ( index - _listWriteGroupStart.back() >= groupSize && bSameTarget == false )
                _listWriteGroupStart.push_back( index );
        }
        _listWriteGroupStart.push_back( totalCount );

        struct GroupWriteJob
        {
            const OrderedTickWrite* _pOrdered{ nullptr };
            const uint32*           _pGroupStart{ nullptr };
            atomic<uint32>          _changedCount{ 0 };

            void applyRange( uint32 start, uint32 end )
            {
                uint32 changedCount = 0;
                for ( uint32 group = start; group < end; ++group )
                {
                    changedCount += applyOrderedWrites( _pOrdered, _pGroupStart[group], _pGroupStart[group + 1] );
                }
                if ( changedCount > 0 )
                    _changedCount.fetch_add( changedCount, std::memory_order_relaxed );
            }
        };
        GroupWriteJob job{};
        job._pOrdered           = _listOrderedWrite.data();
        job._pGroupStart        = _listWriteGroupStart.data();
        const uint32 groupCount = static_cast<uint32>( _listWriteGroupStart.size() - 1 );
        EngineThreadAccess::parallelFor( groupCount, ParallelSchedule::serialBelow( 1 ), SW_DELEGATE_METHOD( ParallelBlockDelegate, &GroupWriteJob::applyRange, &job ) );
        return job._changedCount.load( std::memory_order_relaxed );
    }

    void SceneTransformHierarchy::applyQueuedTeleports()
    {
        for ( const ThreadScratch& scratch : std::as_const( _listThreadScratch ) )
        {
            for ( const QueuedTeleport& teleport : scratch._listTeleport )
            {
                if ( teleport._pTarget->isPendingDestroy() == false )
                    teleport._pTarget->markTeleported( teleport._type );
            }
        }
    }

    uint32 SceneTransformHierarchy::applyTickWrites( PrimitiveRegistry& registry )
    {
        // 워커가 올리는 더티 루트(계층이 있는 칸)는 슬롯별 스크래치로 간다. 앞에서 슬롯 수만큼 잡아 두고, 끝나면 본 목록으로 합친다.
        mergeQueuedDirtyRoots();
        uint32 changedCount = 0;
        {
            // 대기 칸 적용만 따로 측정한다 — 나머지(`queuedTransforms` − 이것)가 다른 오브젝트에 쓴 건의 정렬 · 적용이다.
            SW_PROFILE_SCOPE( "GT.Scene.tick.pendingSlotApply" );
            changedCount += applyPendingSlots( registry );
        }
        changedCount += applyQueuedWriteSlots();
        applyQueuedTeleports();
        mergeQueuedDirtyRoots();
        clearQueuedWrites();
        if ( changedCount > 0 )
            notifyDirty();
        return changedCount;
    }

    uint32 SceneTransformHierarchy::applyBatchThroughSetters( GameObjectManager& manager, const SceneTransformWrite* pWrite, uint32 count )
    {
        uint32 deferredCount = 0;
        for ( uint32 index = 0; index < count; ++index )
        {
            SceneComponent* pScene = SceneTransformHierarchyInternal::resolveSceneComponent( manager, pWrite[index]._handle );
            if ( pScene == nullptr || pScene->isPendingDestroy() )
                continue;
            const SceneTransformWrite& write = pWrite[index];
            SceneTransformPage::forEachLocalBit( write.getValueMask(), [&]( SceneTransformPage::LocalValueBit bit )
            { pScene->setLocalValue( bit, write.getValue( bit ) ); } ); // 세터 길 — 틱 중 배치는 세터가 틱 중 쓰기 길을 탄다
            ++deferredCount;
        }
        return deferredCount;
    }

    uint32 SceneTransformHierarchy::applyBatchByRange( GameObjectManager& manager, const SceneTransformWrite* pWrite, uint32 count )
    {
        // 빠른 길: 대상이 엄격히 늘어나면(만든 순서대로 모은 배열 — 벤치 씬 · 인스턴스 갱신의 모양) 같은 핸들이 둘일 수 없다. 연속 구간으로
        // 나눠도 한 대상은 한 구간에만 있으므로 버킷 목록을 채우지 않는다(잎 루트 8000 건에서 그 패스가 ~35 us 다).
        struct RangeWriteJob
        {
            GameObjectManager*         _pManager{ nullptr };
            const SceneTransformWrite* _pWrite{ nullptr };
            atomic<uint32>             _changedCount{ 0 };

            void applyRange( uint32 start, uint32 end )
            {
                const uint32 rangeChanged = applyWriteRange( *_pManager, _pWrite, start, end, false );
                if ( rangeChanged > 0 )
                    _changedCount.fetch_add( rangeChanged, std::memory_order_relaxed );
            }
        };
        RangeWriteJob job{};
        job._pManager = &manager;
        job._pWrite   = pWrite;
        // 건수 문턱이 아니라 비용으로 정한다 — 건당 값(월드 합성 · 갱신 훅)이 대상마다 달라 천 건 아래도 수십 us 가 된다.
        EngineThreadAccess::parallelFor( count, ParallelSchedule::byCost(), SW_DELEGATE_METHOD( ParallelBlockDelegate, &RangeWriteJob::applyRange, &job ) );
        return job._changedCount.load( std::memory_order_relaxed );
    }

    uint32 SceneTransformHierarchy::applyBatchByBucket( GameObjectManager& manager, const SceneTransformWrite* pWrite, uint32 count )
    {
        // 대상 버킷으로 나눈다(`computeBatchBucket`). 같은 핸들은 늘 같은 버킷이라 한 워커가 배열 순서대로 쓴다 — 뒤의 건이 이긴다.
        // 배열을 연속 구간으로 자르면 같은 핸들이 두 구간에 있을 때 두 워커가 한 칸을 동시에 쓴다. 나누기는 한 번 훑으며 건 번호를
        // 버킷 목록에 넣는 것뿐이다(버킷 목록은 프레임마다 재사용한다).
        const uint32 bucketCount = MathUtil::min( SceneTransformHierarchyInternal::kMaxBatchBucketCount, count / ( kParallelWriteCount / 4 ) );
        if ( _listBatchBucket.size() < bucketCount )
            _listBatchBucket.resize( bucketCount );
        for ( uint32 bucket = 0; bucket < bucketCount; ++bucket )
        {
            _listBatchBucket[bucket].clear();
        }
        for ( uint32 index = 0; index < count; ++index )
        {
            _listBatchBucket[SceneTransformHierarchyInternal::computeBatchBucket( pWrite[index], bucketCount )].push_back( index );
        }

        // 워커는 컨테이너를 만지지 않는다. 포인터만 받는다. 핸들 해석은 슬롯 표라 락이 없고, 쓰기는 자기 버킷의 칸(과 부모 · 자식의
        // 더티 바이트)뿐이다.
        struct BucketWriteJob
        {
            GameObjectManager*         _pManager{ nullptr };
            const SceneTransformWrite* _pWrite{ nullptr };
            const vector<uint32>*      _pListBucket{ nullptr };
            atomic<uint32>             _changedCount{ 0 };

            void applyRange( uint32 start, uint32 end )
            {
                uint32 bucketChanged = 0;
                for ( uint32 bucket = start; bucket < end; ++bucket )
                {
                    for ( const uint32 writeIndex : std::as_const( _pListBucket[bucket] ) )
                    {
                        const SceneTransformWrite& write         = _pWrite[writeIndex];
                        SceneComponent*            pScene        = SceneTransformHierarchyInternal::resolveSceneComponent( *_pManager, write._handle );
                        const bool                 bWriteApplied = pScene != nullptr && pScene->isPendingDestroy() == false && applyWrite( *pScene, write );
                        if ( bWriteApplied )
                            ++bucketChanged;
                    }
                }
                if ( bucketChanged > 0 )
                    _changedCount.fetch_add( bucketChanged, std::memory_order_relaxed );
            }
        };
        BucketWriteJob job{};
        job._pManager    = &manager;
        job._pWrite      = pWrite;
        job._pListBucket = _listBatchBucket.data();
        EngineThreadAccess::parallelFor( bucketCount, ParallelSchedule::serialBelow( 1 ), SW_DELEGATE_METHOD( ParallelBlockDelegate, &BucketWriteJob::applyRange, &job ) );
        return job._changedCount.load( std::memory_order_relaxed );
    }

    uint32 SceneTransformHierarchy::applyBatch( GameObjectManager& manager, const SceneTransformWrite* pWrite, uint32 count )
    {
        if ( pWrite == nullptr || count == 0 )
            return 0;

        // 틱 중이면 세터로 돌린다. 세터가 틱 중 쓰기 길을 탄다. 배치의 병렬 적용은 틱 밖에서만 안전하다.
        if ( manager.isStructuralMutationFrozen() )
            return applyBatchThroughSetters( manager, pWrite, count );

        // 워커가 올리는 더티 루트는 슬롯별 스크래치로 간다. 앞에서 슬롯 수만큼 잡아 두고, 끝나면 본 목록으로 합친다.
        mergeQueuedDirtyRoots();
        uint32 changedCount = 0;
        if ( SceneTransformHierarchyInternal::hasStrictlyIncreasingTargets( pWrite, count ) )
            changedCount = applyBatchByRange( manager, pWrite, count );
        else if ( count < kParallelWriteCount )
            changedCount = applyWriteRange( manager, pWrite, 0, count, false );
        else
            changedCount = applyBatchByBucket( manager, pWrite, count );
        mergeQueuedDirtyRoots();

        if ( changedCount > 0 )
            notifyDirty();
        return changedCount;
    }

    void SceneTransformHierarchy::flush()
    {
        if ( _listDirtyRoot.empty() )
            return;

        // 스크래치는 스레드 슬롯마다 하나다. 워커 수는 서비스가 묶인 뒤에야 알 수 있으므로 여기서 맞춘다(한 번만 자란다).
        const uint32 slotCount = EngineThreadAccess::getParallelScratchSlotCount();
        if ( _listScratchStack.size() < slotCount )
            _listScratchStack.resize( slotCount );

        // 루트 서브트리 단위로 병렬이다. 서브트리끼리는 트리라 겹치지 않고, 부모의 월드 행렬을 읽는 것은 같은
        // 잡 안에서 순서대로 일어난다. 워커는 컨테이너를 만지지 않는다. 포인터만 넘긴다(컨테이너 레이스 탐지기가
        // 워커의 인덱싱을 잡는다). 스택은 자기 슬롯의 것을 쓴다. 도는 것은 더티 루트 목록뿐이다.
        struct RootFlushJob
        {
            SceneComponent* const* _ppRoot{ nullptr };
            FlushStack*            _pScratch{ nullptr };

            void flushRange( uint32 start, uint32 end ) const
            {
                FlushStack& stack = _pScratch[EngineThreadAccess::getParallelScratchSlot()];
                for ( uint32 rootIndex = start; rootIndex < end; ++rootIndex )
                {
                    if ( _ppRoot[rootIndex] != nullptr )
                        SceneTransformHierarchyInternal::flushSubtree( _ppRoot[rootIndex], false, stack );
                }
            }
        };
        RootFlushJob job{};
        job._ppRoot   = _listDirtyRoot.data();
        job._pScratch = _listScratchStack.data();

        EngineThreadAccess::parallelFor( static_cast<uint32>( _listDirtyRoot.size() ), ParallelSchedule::serialBelow( kParallelFlushRootCount ),
                                         SW_DELEGATE_METHOD( ParallelBlockDelegate, &RootFlushJob::flushRange, &job ) );

        releaseDirtyRoots();
    }

    void SceneTransformHierarchy::releaseDirtyRoots()
    {
        // 목록을 비우며 대기 플래그를 내린다. 다음 더티가 다시 올릴 수 있게 한다.
        for ( SceneComponent* pRoot : _listDirtyRoot )
        {
            if ( pRoot == nullptr )
                continue;
            pRoot->_dirtyRootIndex = SceneComponent::kNotInList;
            pRoot->_bQueuedDirtyRoot.store( SW_FALSE, std::memory_order_release );
        }
        _listDirtyRoot.clear();
    }

    void SceneTransformHierarchy::clear()
    {
        releaseDirtyRoots();
        for ( ThreadScratch& scratch : _listThreadScratch )
        {
            scratch._listDirtyRoot.clear();
        }
    }
} // namespace sw
