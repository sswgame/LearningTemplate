#include "pch.h"

#include "Engine/World/Object/Component/SceneMoveQueue.h"

#include "Core/Concurrency/ScopedLock.h"
#include "Core/Log/Logger.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/SceneTransformPage.h"
#include "Engine/World/Object/Component/SceneTransformStorageSubsystem.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

namespace sw
{
    SceneMoveQueue::SceneMoveQueue()
        : _sharedLock{}
        , _queues{}
    {
    }

    void SceneMoveQueue::queueMoved( SceneComponent& component, uint8 consumerMask )
    {
        if ( component._pManager == nullptr )
            return;
        uint8& queued = component._pTransformPage->_moveQueuedArray[component.getPageIndex()];
        queued        = static_cast<uint8>( queued | consumerMask );
        component._pManager->getMoveDispatch().push( component._transformSlot, consumerMask );
    }

    void SceneMoveQueue::push( uint32 slot, uint8 consumerMask )
    {
        const uint32 scratch = EngineThreadAccess::getParallelScratchSlot();
        for ( uint32 index = 0; index < kMaxConsumerCount; ++index )
        {
            if ( ( consumerMask & ( 1u << index ) ) == 0 )
                continue;
            ConsumerQueue& queue = _queues[index];
            if ( scratch < queue._scratchList.size() )
            {
                queue._scratchList.data()[scratch].push_back( slot ); // 스레드마다 제 칸만 — 바깥 목록은 구독 때 잡고 바뀌지 않는다
                continue;
            }
            ScopedLock<SpinLock> lock{ _sharedLock };
            queue._sharedList.push_back( slot );
        }
    }

    uint32 SceneMoveQueue::addConsumer()
    {
        for ( uint32 index = 0; index < kMaxConsumerCount; ++index )
        {
            ConsumerQueue& queue = _queues[index];
            if ( queue._bUsed )
                continue;
            queue._bUsed = true;
            queue._scratchList.clear();
            queue._scratchList.resize( EngineThreadAccess::getParallelScratchSlotCount() ); // 워커마다 자기 칸만 쓴다 — 여기서 한 번 잡고 도는 동안 바뀌지 않는다
            return index;
        }
        FatalFormat::reportFatalError( "SceneMoveQueue is out of consumer slots (%# per manager)", kMaxConsumerCount );
        return 0;
    }

    void SceneMoveQueue::removeConsumer( uint32 consumerIndex )
    {
        _queues[consumerIndex] = ConsumerQueue{};
    }

    SceneMoveListener::SceneMoveListener( GameObjectManager& manager )
        : _pDispatch{ &manager.getMoveDispatch() }
        , _pManager{ &manager }
        , _index{ manager.getMoveDispatch().addConsumer() }
    {
    }

    SceneMoveListener::~SceneMoveListener()
    {
        _pDispatch->removeConsumer( _index );
    }

    void SceneMoveListener::track( const SceneComponent& component )
    {
        SW_ASSERT( component._pManager == _pManager );
        const uint8         bit    = static_cast<uint8>( 1u << _index );
        const uint32        index  = component.getPageIndex();
        SceneTransformPage& page   = *component._pTransformPage;
        page._moveInterests[index] = static_cast<uint8>( page._moveInterests[index] | bit );
        if ( ( page._moveQueuedArray[index] & bit ) != 0 )
            return;
        page._moveQueuedArray[index] = static_cast<uint8>( page._moveQueuedArray[index] | bit );
        _pDispatch->push( component._transformSlot, bit );
    }

    void SceneMoveListener::untrack( uint32 slot, const SceneComponent* pComponent ) const
    {
        if ( isAlive( slot, pComponent ) == false )
            return; // 칸이 비었거나 다른 컴포넌트의 것이다 — 비트는 칸을 놓을 때 이미 내려갔다
        const uint8         keep     = static_cast<uint8>( ~( 1u << _index ) );
        const uint32        index    = slot & SceneTransformPage::kSlotMask;
        SceneTransformPage& page     = *engine::EngineScopeUtil::getSubsystem<SceneTransformStorageSubsystem>().findPage( slot );
        page._moveInterests[index]   = static_cast<uint8>( page._moveInterests[index] & keep );
        page._moveQueuedArray[index] = static_cast<uint8>( page._moveQueuedArray[index] & keep ); // 줄에 남은 칸 번호는 꺼낼 때 건너뛴다
    }

    bool SceneMoveListener::isAlive( uint32 slot, const SceneComponent* pComponent )
    {
        const SceneTransformPage* pPage = engine::EngineScopeUtil::getSubsystem<SceneTransformStorageSubsystem>().findPage( slot );
        return pPage != nullptr && pComponent != nullptr && pPage->_owners[slot & SceneTransformPage::kSlotMask] == pComponent;
    }

    void SceneMoveListener::takeMoved( vector<SceneComponent*>& outMovedList )
    {
        outMovedList.clear();
        const uint8                           bit       = static_cast<uint8>( 1u << _index );
        const SceneTransformStorageSubsystem& storage   = engine::EngineScopeUtil::getSubsystem<SceneTransformStorageSubsystem>();
        const uint8                           keep      = static_cast<uint8>( ~bit );
        const auto                            takeSlots = [&]( vector<uint32>& slots )
        {
            for ( const uint32 slot : slots )
            {
                SceneTransformPage* pPage  = storage.findPage( slot );
                const uint32        index  = slot & SceneTransformPage::kSlotMask;
                SceneComponent*     pOwner = pPage != nullptr ? pPage->_owners[index] : nullptr;
                // 끊었거나 사라졌거나(비트가 없다) 다른 매니저의 컴포넌트가 그 칸을 다시 받았다 — 그 매니저의 줄을 건드리지 않는다.
                const bool bMine = pOwner != nullptr && pOwner->_pManager == _pManager && ( pPage->_moveQueuedArray[index] & bit ) != 0;
                if ( bMine == false )
                    continue;
                pPage->_moveQueuedArray[index] = static_cast<uint8>( pPage->_moveQueuedArray[index] & keep );
                if ( ( pPage->_moveInterests[index] & bit ) != 0 )
                    outMovedList.push_back( pOwner );
            }
            slots.clear();
        };
        SceneMoveQueue::ConsumerQueue& queue = _pDispatch->_queues[_index];
        for ( vector<uint32>& slots : queue._scratchList )
        {
            takeSlots( slots );
        }
        ScopedLock<SpinLock> lock{ _pDispatch->_sharedLock };
        takeSlots( queue._sharedList );
    }
} // namespace sw
