#include "pch.h"

#include "Core/Task/TaskNode.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Task/TaskSubsystem.h"

namespace sw
{
    void TaskNode::InlineSuccessorList::clearAndRelease()
    {
        // 잠금 밖에서 놓는다. 후속의 마지막 참조면 그 노드의 후속까지 이어 놓아, 쥔 채로 부르면 이어진 태스크 수만큼 잠금이 겹친다.
        small_vector<TaskNode*, kInlineCapacity> listCopy;
        lock();
        listCopy = _listNode;
        _listNode.clear(); // 넘쳐 늘린 힙 칸은 풀에서 다시 쓰는 노드가 그대로 든다(언리얼 `TArray::Reset`)
        _bClosed = false;
        unlock();
        for ( TaskNode* pNode : listCopy )
        {
            pNode->release(); // `tryPushBack` 이 널을 받지 않는다(`runBefore` 가 대상을 거른다)
        }
    }

    void TaskNode::resolveOneDependency()
    {
        TaskSubsystem* const pOwner = _pPool->getOwner();
        if ( pOwner != nullptr )
            pOwner->resolveDependency( this, true );
        else
            _unresolvedDependencies.fetch_sub( 1, std::memory_order_acq_rel );
    }

    void TaskNode::release()
    {
        if ( _refCount.fetch_sub( 1, std::memory_order_acq_rel ) != 1 )
            return;
        // 매니저가 살아 있으면 완료 처리(만들기만 한 태스크)를 거쳐 돌려준다. 이미 없으면 풀로 바로 돌려준다 — 풀은 마지막 참조까지 산다.
        TaskSubsystem* const pOwner = _pPool->getOwner();
        if ( pOwner != nullptr )
            pOwner->freeTaskNode( this );
        else
            _pPool->free( this );
    }

    void TaskGroup::release()
    {
        if ( _refCount.fetch_sub( 1, std::memory_order_acq_rel ) != 1 )
            return;
        if ( _pPool != nullptr )
            _pPool->freeTaskGroup( this );
    }

    void TaskGroup::addReady( TaskGroupReadyItem& item )
    {
        const scoped_lock<spin_lock> lock{ _readyLock };
        item._listIndex = static_cast<uint32>( _listReady.size() );
        _listReady.push_back( &item );
    }

    void TaskGroup::removeReady( TaskGroupReadyItem& item )
    {
        const scoped_lock<spin_lock> lock{ _readyLock };
        if ( item._listIndex != constant::InvalidIndex::kUint32 )
            VectorUtil::removeAtSwapTracked( _listReady, item, &TaskGroupReadyItem::_listIndex, constant::InvalidIndex::kUint32 );
    }

    TaskGroupReadyItem* TaskGroup::tryTakeReady()
    {
        const scoped_lock<spin_lock> lock{ _readyLock };
        for ( size_t index = _listReady.size(); index > 0; --index )
        {
            TaskGroupReadyItem* const pItem = _listReady[index - 1];
            // 목록에 있는 동안은 큐의 참조가 살아 있다 — 큐에서 꺼낸 쪽도 이 잠금으로 목록에서 뺀 뒤에야 놓는다.
            if ( pItem->_pParallelGroup != nullptr )
            {
                pItem->_pParallelGroup->_refCount.fetch_add( 1, std::memory_order_relaxed );
            }
            else
            {
                // 실행할 권리보다 참조를 먼저 잡는다. 권리를 먼저 가져가면 큐에서 꺼낸 쪽이 곧바로 진 것을 보고 큐의 참조(마지막일 수 있다)를 놓아, 풀로 돌아간 노드를 여기서 되살린다.
                TaskNode* const pNode = pItem->_pNode;
                pNode->retain();
                if ( pNode->_bClaimed.exchange( true, std::memory_order_acq_rel ) )
                {
                    pNode->release(); // 큐에서 꺼낸 쪽이 이겼고 곧 목록에서 뺀다(그쪽 참조가 남아 있어 마지막이 아니다)
                    continue;
                }
            }
            VectorUtil::removeAtSwapTracked( _listReady, *pItem, &TaskGroupReadyItem::_listIndex, constant::InvalidIndex::kUint32 );
            return pItem;
        }
        return nullptr;
    }

    void TaskGroup::clearReady()
    {
        const scoped_lock<spin_lock> lock{ _readyLock };
        _listReady.clear();
    }

    TaskNodePool::TaskNodePool( TaskSubsystem* pOwner )
        : _freeQueue{}
        , _pOwner{ pOwner }
        , _listOverflowFree{}
        , _listSlab{}
        , _slabMutex{}
        , _listTaskGroupFree{}
        , _listTaskGroupAll{}
        , _taskGroupMutex{}
        , _liveCount{ 0 }
        , _dependencyMutex{}
        , _groupPool{}
    {
    }

    TaskNodePool::~TaskNodePool()
    {
        scoped_lock<mutex> lock{ _slabMutex };
        for ( const MemoryBlock& slab : _listSlab )
        {
            TaskNode* pSlab = slab.getAs<TaskNode>();
            for ( uint32 index = 0; index < kSlabSize; ++index )
            {
                pSlab[index].~TaskNode();
            }
        }
        _listSlab.clear(); // 노드를 소멸시킨 뒤 블록을 푼다
    }

    TaskNode* TaskNodePool::allocate()
    {
        TaskNode* pMemory{ nullptr };
        if ( _freeQueue.dequeue( pMemory ) == false || pMemory == nullptr )
        {
            {
                scoped_lock<mutex> lock{ _slabMutex };
                if ( _listOverflowFree.empty() == false )
                {
                    pMemory = _listOverflowFree.back();
                    _listOverflowFree.pop_back();
                }
            }
            if ( pMemory == nullptr )
            {
                MemoryBlock slab  = MemoryBlock::allocate( sizeof( TaskNode ) * kSlabSize );
                TaskNode*   pSlab = slab.getAs<TaskNode>();
                for ( uint32 index = 0; index < kSlabSize; ++index )
                {
                    sw_placement_new( &pSlab[index] ) TaskNode();
                    pSlab[index]._pPool = this;
                    pSlab[index]._refCount.store( 0, std::memory_order_relaxed ); // 자유 노드는 0 이다(`tryRetain` 이 이것으로 자유 노드를 거른다)
                }
                {
                    scoped_lock<mutex> lock{ _slabMutex };
                    _listSlab.push_back( std::move( slab ) ); // pSlab 은 블록 주소라 이동해도 그대로다
                }
                for ( uint32 index = 1; index < kSlabSize; ++index )
                {
                    if ( _freeQueue.enqueue( &pSlab[index] ) == false )
                    {
                        scoped_lock<mutex> lock{ _slabMutex };
                        _listOverflowFree.push_back( &pSlab[index] );
                    }
                }
                pMemory = &pSlab[0];
            }
        }

        pMemory->_unresolvedDependencies.store( 1, std::memory_order_relaxed );
        pMemory->_pendingChildren.store( 1, std::memory_order_relaxed );
        pMemory->_bScheduled.store( false, std::memory_order_relaxed );
        pMemory->_bClaimed.store( false, std::memory_order_relaxed );
        pMemory->_readyItem._listIndex = constant::InvalidIndex::kUint32; // `clear` 가 버린 노드는 옛 번호를 들고 돌아온다
        pMemory->_bSubmitted.store( false, std::memory_order_relaxed );
        pMemory->_bCancelled.store( false, std::memory_order_relaxed );
        pMemory->_bParallelGroupParent.store( false, std::memory_order_relaxed );
        pMemory->_refCount.store( 1, std::memory_order_relaxed );
        pMemory->_pParent = nullptr;
        pMemory->_name.assign( {} );
        pMemory->_affinity = TaskThreadAffinity::Any;
        pMemory->_priority = Priority::Normal;
        _liveCount.fetch_add( 1, std::memory_order_relaxed );
        return pMemory;
    }

    void TaskNodePool::free( TaskNode* pNode )
    {
        pNode->_successors.clearAndRelease();
        // `whenAny` 트리거의 숨은 후속(사이클 검사가 따라간다)이 쥔 참조를 놓는다 — 노드가 더 이상 어느 목록에도 없어 검사가 닿지 않는다.
        TaskNode* const pAnyOfSuccessor = pNode->_pAnyOfSuccessor;
        pNode->_pAnyOfSuccessor         = nullptr;
        if ( pAnyOfSuccessor != nullptr )
            pAnyOfSuccessor->release();
        // 완료 처리를 거치지 않고 돌아온 자식(`clear()` 가 큐에서 꺼내 놓은 노드)은 부모의 참조를 아직 쥐고 있다. 놓지 않으면 `allocate` 가 덮어 부모가 샌다.
        TaskNode* const pParent = pNode->_pParent.exchange( nullptr, std::memory_order_acq_rel );
        if ( pParent != nullptr )
            pParent->release();
        pNode->_callable         = std::monostate{};
        pNode->_pParentTaskGroup = nullptr;
        pNode->_name.assign( {} );
        if ( _freeQueue.enqueue( pNode ) == false )
        {
            scoped_lock<mutex> lock{ _slabMutex };
            _listOverflowFree.push_back( pNode );
        }
        releaseLiveReference(); // 자유 목록에 넣은 뒤에 내린다. 이것이 마지막이면 풀이 지워져 그 뒤로는 풀을 만질 수 없다
    }

    string TaskNodePool::describeFirstUnfinished( [[maybe_unused]] const TaskGroup* pTaskGroup )
    {
#if !defined( SW_SHIPPING )
        // 이름은 참조를 잡은 뒤에 읽는다. 참조가 있는 노드는 풀로 돌아가 이름을 지우거나 다시 쓰이지 않는다. 제출됐다(`_bScheduled`, 이름은 제출 전에 정해진다)는 것도
        // 참조를 잡은 뒤에 다시 확인한다 — 잡기 전에 노드가 돌아가 새 태스크로 다시 만들어졌다면 아직 제출 전이라 걸러지고, 제출된 것이면 이름은 이미 확정이다.
        TaskNode*         pHeld{ nullptr };
        string            name;
        vector<TaskNode*> listRejected; // 잡았다가 거른 노드. 잠금 밖에서 놓는다
        {
            scoped_lock<mutex> lock{ _slabMutex };
            for ( const MemoryBlock& slab : _listSlab )
            {
                TaskNode* pSlab = slab.getAs<TaskNode>();
                for ( uint32 index = 0; index < kSlabSize && pHeld == nullptr; ++index )
                {
                    TaskNode& node = pSlab[index];
                    if ( node._bScheduled.load( std::memory_order_acquire ) == false || node._pendingChildren.load( std::memory_order_acquire ) <= 0 )
                        continue;
                    if ( node.tryRetain() == false )
                        continue;
                    // 태스크 그룹을 주면 그 태스크 그룹에 든 태스크만 본다(주인의 기한 대기 진단 — `TaskSubsystem::waitTaskGroup`).
                    const bool bInTaskGroup     = pTaskGroup == nullptr || node._pParentTaskGroup == pTaskGroup;
                    const bool bStillUnfinished = bInTaskGroup && node._bScheduled.load( std::memory_order_acquire ) && node._pendingChildren.load( std::memory_order_acquire ) > 0;
                    if ( bStillUnfinished && node._name.c_str()[0] != '\0' )
                    {
                        name  = string( node._name.c_str() );
                        pHeld = &node;
                    }
                    else
                    {
                        listRejected.push_back( &node );
                    }
                }
                if ( pHeld != nullptr )
                    break;
            }
        }
        // 잠금 밖에서 놓는다 — 마지막 참조면 풀로 돌려주며 같은 잠금을 잡을 수 있다(비재귀 뮤텍스).
        for ( TaskNode* pRejected : listRejected )
        {
            pRejected->release();
        }
        if ( pHeld != nullptr )
            pHeld->release();
        return name;
#else
        return string();
#endif
    }

    TaskGroup* TaskNodePool::allocateTaskGroup()
    {
        TaskGroup* pTaskGroup{ nullptr };
        {
            scoped_lock<mutex> lock{ _taskGroupMutex };
            if ( _listTaskGroupFree.empty() == false )
            {
                pTaskGroup = _listTaskGroupFree.back();
                _listTaskGroupFree.pop_back();
            }
        }
        if ( pTaskGroup == nullptr )
        {
            unique_ptr<TaskGroup> uniqueTaskGroup = make_unique<TaskGroup>();
            pTaskGroup                            = uniqueTaskGroup.get();
            scoped_lock<mutex> lock{ _taskGroupMutex };
            _listTaskGroupAll.push_back( std::move( uniqueTaskGroup ) );
        }
        pTaskGroup->_join.reset();
        pTaskGroup->_refCount.store( 1, std::memory_order_relaxed );
        pTaskGroup->_pPool = this;
        _liveCount.fetch_add( 1, std::memory_order_relaxed );
        return pTaskGroup;
    }

    void TaskNodePool::freeTaskGroup( TaskGroup* pTaskGroup )
    {
        {
            scoped_lock<mutex> lock{ _taskGroupMutex };
            _listTaskGroupFree.push_back( pTaskGroup );
        }
        releaseLiveReference();
    }

    void TaskNodePool::resetAllTaskGroups()
    {
        // 남은 태스크가 있는 태스크 그룹만 그 참조(태스크 그룹이 스스로 잡은 참조 하나)을 놓는다. 핸들이 쥔 참조는 그대로 둔다 —
        // 0 으로 덮으면 그 핸들이 나중에 놓을 때 이미 재사용된 태스크 그룹의 수를 내린다.
        vector<TaskGroup*> listPending;
        {
            scoped_lock<mutex> lock{ _taskGroupMutex };
            for ( const unique_ptr<TaskGroup>& uniqueTaskGroup : _listTaskGroupAll )
            {
                if ( uniqueTaskGroup != nullptr && uniqueTaskGroup->_join.getPending() > 0 )
                    listPending.push_back( uniqueTaskGroup.get() );
            }
        }
        for ( TaskGroup* pTaskGroup : listPending )
        {
            pTaskGroup->_join.reset();
            pTaskGroup->clearReady();
            pTaskGroup->release();
        }
    }

    bool TaskNodePool::detachOwner()
    {
        _pOwner.store( nullptr, std::memory_order_release );
        // 떼기 표시와 남은 수 읽기가 한 원자 연산이다. 둘을 따로 하면 그 사이에 돌아온 노드가 셈에는 들고 표시는 못 봐 풀이 영영 지워지지 않았다.
        const uint32 previous = _liveCount.fetch_or( kDetachedBit, std::memory_order_acq_rel );
        return ( previous & ~kDetachedBit ) == 0;
    }

    void TaskNodePool::releaseLiveReference()
    {
        if ( _liveCount.fetch_sub( 1, std::memory_order_acq_rel ) == ( kDetachedBit | 1u ) )
            Memory::destroy( this );
    }

    ParallelGroup* TaskNodePool::allocateGroup()
    {
        ParallelGroup* pGroup = _groupPool.allocate();
        if ( pGroup != nullptr )
            return pGroup;
        return make_unique<ParallelGroup>().release(); // 풀이 비면 힙에서 만든다. `freeGroup` 이 주소로 갈라서 푼다
    }

    void TaskNodePool::freeGroup( ParallelGroup* pGroup )
    {
        if ( pGroup == nullptr )
            return;
        if ( _groupPool.isOwnerOf( pGroup ) )
            _groupPool.free( pGroup );
        else
            Memory::destroy( pGroup );
    }
} // namespace sw
