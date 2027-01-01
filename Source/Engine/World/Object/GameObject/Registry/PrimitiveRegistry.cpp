#include "pch.h"

#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Identity/IDAllocator.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/Component/SceneTransformStorageSubsystem.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveComponent.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        constexpr uint32 kDirtyWordBits = 64u; ///< 더러운 칸 비트의 낱말 폭
    } // namespace

    void PrimitiveRegistry::add( MeshSlot mesh )
    {
        PrimitiveComponent* const pComp = mesh._pBase;
        if ( pComp == nullptr )
            return;

        scoped_lock<mutex> lock{ _mutex };
        // 슬롯이 정말 이 레지스트리에서 자기를 가리키고 있을 때만 "이미 등록됨"이다. 인덱스는 컴포넌트가 들고 있어서, 목록이 다른 것을
        // 가리키는데 그대로 믿으면 조용히 미등록으로 남는다(컴포넌트 이동은 막혀 있지만 인덱스를 그대로 믿지 않는다).
        const uint32 existing           = pComp->getPrimitiveIndex();
        const bool   bAlreadyRegistered = existing != PrimitiveComponent::kInvalidPrimitiveIndex && existing < _listPrimitive.size() &&
                                          _listPrimitive[existing] == mesh._pMesh;
        if ( bAlreadyRegistered )
            return;

        // 칸은 고정이다 — 프리리스트에서 꺼내고, 비었으면 영역을 두 배로 늘린다(늘릴 때만 인스턴스 항목 번호가 밀린다).
        if ( _freePrimitiveSlot.empty() )
            growMeshRegion();
        uint32 slot{ 0 };
        (void)_freePrimitiveSlot.tryPop( slot ); // 위에서 늘려 비지 않았다
        _listPrimitive[slot]              = mesh._pMesh;
        _listPrimitiveTransformSlot[slot] = pComp->getTransformSlot();
        ++_listPrimitiveSerial[slot]; // 다시 쓰는 칸이면 지난 물체의 칸 상태(LOD 전환 · 칸 순 인스턴스)를 이어받지 않게 차례가 바뀐다
        pComp->setPrimitiveIndex( slot );
        // 집합 세대만으로 알리면 빌더가 모든 칸을 다시 모은다. 새 칸 하나를 더티로 올려 그 칸만 모으게 한다.
        markSlotDirty( slot );
        ++_liveSlotCount;
        recordMeshSetChange( slot );
    }

    uint32 PrimitiveRegistry::getLiveSlotCount() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return _liveSlotCount;
    }

    uint64 PrimitiveRegistry::issueGenerationBase()
    {
        // 구간 번호는 레지스트리마다 겹치지 않는 id 다. uint32 라 2^32 번째에서 감기면 단언한다(위로 32 비트 밀면 구간이 겹친다).
        static IDAllocator<uint32, IDPolicy::AtomicMonotonic> s_ranges{};
        return uint64{ s_ranges.allocate() } << 32u;
    }

    void PrimitiveRegistry::recordMeshSetChange( uint32 slot )
    {
        markSetDirty();
        _listMeshChangeGeneration[slot]      = ++_meshChangeGeneration;
        _listMeshStateChangeGeneration[slot] = _meshChangeGeneration;
    }

    void PrimitiveRegistry::growMeshRegion()
    {
        const uint32 oldCount = static_cast<uint32>( _listPrimitive.size() );
        const uint32 newCount = ( oldCount == 0 ) ? kInitialMeshSlotCount : oldCount * 2u;
        _listPrimitive.resize( newCount, nullptr );
        _listPrimitiveTransformSlot.resize( newCount, SceneTransformStorageSubsystem::Pool::kInvalidSlot );
        _listPrimitiveSerial.resize( newCount, 0u );
        // 아래에서 더티 비트를 버린다 — 버린 표시를 잃지 않게 모든 칸이 바뀐 것으로 친다(늘리기는 두 배씩이라 드물다).
        _listMeshChangeGeneration.assign( newCount, ++_meshChangeGeneration );
        _listMeshStateChangeGeneration.assign( newCount, _meshChangeGeneration );
        // 스택이라 끝에서 꺼낸다 — 작은 번호부터 쓰이게 큰 번호를 먼저 넣는다. 빈 스택일 때만 부르므로(`add`) 새 칸 수가 곧 총량이다.
        SW_ASSERT( _freePrimitiveSlot.empty() );
        for ( uint32 slot = newCount; slot > oldCount; --slot )
        {
            _freePrimitiveSlot.push( slot - 1 );
        }
        // 인스턴스 항목의 번호(영역 크기 + 자리)가 밀렸다. 비트는 옛 번호라 버리고, 배치 세대를 올려 빌더가 모든 칸을 다시 모으게 한다.
        clearDirtyLocked();
        growDirtyFlags( getSlotCount() );
        _layoutGeneration.fetch_add( 1, std::memory_order_relaxed );
    }

    void PrimitiveRegistry::growDirtyFlags( uint32 count )
    {
        if ( count <= _dirtyFlagCapacity )
            return;
        // 두 배씩 늘린다. 프리미티브가 하나씩 늘 때마다 배열을 다시 만들지 않는다. 용량은 워드 단위(64 칸)다.
        const uint32                 capacity        = MathUtil::max( kDirtyWordBits, MathUtil::roundUpToPowerOfTwo( count ) );
        const uint32                 oldWordCount    = _dirtyFlagCapacity / kDirtyWordBits;
        const uint32                 wordCount       = capacity / kDirtyWordBits;
        unique_ptr<atomic<uint64>[]> arrNew          = make_unique<atomic<uint64>[]>( wordCount );
        unique_ptr<atomic<uint64>[]> arrNewTransform = make_unique<atomic<uint64>[]>( wordCount );
        for ( uint32 wordIndex = 0; wordIndex < wordCount; ++wordIndex )
        {
            const bool   bOld              = wordIndex < oldWordCount;
            const uint64 previous          = bOld ? _arrDirtyWord[wordIndex].load( std::memory_order_relaxed ) : 0u;
            const uint64 previousTransform = bOld ? _arrTransformDirtyWord[wordIndex].load( std::memory_order_relaxed ) : 0u;
            arrNew[wordIndex].store( previous, std::memory_order_relaxed );
            arrNewTransform[wordIndex].store( previousTransform, std::memory_order_relaxed );
        }
        _arrDirtyWord          = std::move( arrNew );
        _arrTransformDirtyWord = std::move( arrNewTransform );
        _dirtyFlagCapacity     = capacity;
    }

    void PrimitiveRegistry::remove( MeshSlot mesh )
    {
        PrimitiveComponent* const pComp = mesh._pBase;
        if ( pComp == nullptr )
            return;

        scoped_lock<mutex> lock{ _mutex };
        // 에셋을 기다리던 것도 뺀다 — 사라진 컴포넌트의 함수를 부르지 않는다.
        removeAssetWaiterLocked( pComp );
        removeLODPrimitiveLocked( mesh._pMesh ); // LOD 메시가 아니었으면 목록에 없다
        const uint32 slot = pComp->getPrimitiveIndex();
        // 슬롯이 정말 이 레지스트리의 것인지 확인한다. 인덱스는 컴포넌트가 들고 있어서, 다른 레지스트리가
        // 실수로 불리면 남의 목록을 그럴듯한 인덱스로 훼손할 수 있다.
        const bool bSlotNotOwned = slot == PrimitiveComponent::kInvalidPrimitiveIndex || slot >= _listPrimitive.size() ||
                                   _listPrimitive[slot] != mesh._pMesh;
        if ( bSlotNotOwned )
            return;

        // 칸을 비우고 프리리스트에 돌려준다 — 다른 프리미티브는 옮기지 않으므로 번호가 그대로다(옮기면 옮긴 칸과 그 뒤 인스턴스 항목이 모두 바뀐다).
        // 빈 칸을 더티로 올려 빌더가 그 칸의 후보를 빼게 한다. 트랜스폼 비트는 뜻이 없어 내린다.
        _listPrimitive[slot]              = nullptr;
        _listPrimitiveTransformSlot[slot] = SceneTransformStorageSubsystem::Pool::kInvalidSlot;
        _freePrimitiveSlot.push( slot );
        if ( slot < _dirtyFlagCapacity )
        {
            (void)takeWordBit( _arrTransformDirtyWord.get(), slot );
            markWordBit( _arrDirtyWord.get(), slot );
        }
        pComp->setPrimitiveIndex( PrimitiveComponent::kInvalidPrimitiveIndex );
        --_liveSlotCount;
        recordMeshSetChange( slot );
    }

    void PrimitiveRegistry::addAssetWaiter( Component* pComponent, AssetWaitFunction pFunction )
    {
        SW_ASSERT( pComponent != nullptr && pFunction != nullptr );
        scoped_lock<mutex> lock{ _mutex };
        const auto         inserted = _mapAssetWaiterToIndex.try_emplace( pComponent, static_cast<uint32>( _listAssetWaiter.size() ) );
        if ( inserted.second == false )
        {
            _listAssetWaiter[inserted.first->second]._pFunction = pFunction;
            return;
        }
        AssetWaiter& added = _listAssetWaiter.emplace_back();
        added._pComponent  = pComponent;
        added._pFunction   = pFunction;
    }

    void PrimitiveRegistry::removeAssetWaiter( const Component* pComponent )
    {
        scoped_lock<mutex> lock{ _mutex };
        removeAssetWaiterLocked( pComponent );
    }

    void PrimitiveRegistry::removeAssetWaiterLocked( const Component* pComponent )
    {
        const auto found = _mapAssetWaiterToIndex.find( pComponent );
        if ( found == _mapAssetWaiterToIndex.end() )
            return;
        const size_t waiterIndex = found->second;
        _mapAssetWaiterToIndex.erase( found );
        // 도는 중(`updateAssetWaiters`)에는 자리를 당기지 않고 비워 둔다 — 당기면 도는 쪽의 번호가 다른 대기자를 가리켜, 그 대기자를 부르지 않고 빼 버린다.
        if ( _bWalkingAssetWaiters != SW_FALSE )
            _listAssetWaiter[waiterIndex] = AssetWaiter{};
        else
            removeAssetWaiterSlotLocked( waiterIndex );
    }

    void PrimitiveRegistry::removeAssetWaiterSlotLocked( size_t waiterIndex )
    {
        VectorUtil::removeAtSwap( _listAssetWaiter, waiterIndex );
        if ( waiterIndex < _listAssetWaiter.size() && _listAssetWaiter[waiterIndex]._pComponent != nullptr )
            _mapAssetWaiterToIndex.insert_or_assign( _listAssetWaiter[waiterIndex]._pComponent, static_cast<uint32>( waiterIndex ) );
    }

    void PrimitiveRegistry::addLODPrimitive( MeshComponent* pMesh )
    {
        SW_ASSERT( pMesh != nullptr );
        scoped_lock<mutex> lock{ _mutex };
        if ( _mapLODPrimitiveToIndex.try_emplace( pMesh, static_cast<uint32>( _listLODPrimitive.size() ) ).second )
            _listLODPrimitive.push_back( pMesh ); // 이미 걸려 있으면 무시한다
    }

    void PrimitiveRegistry::removeLODPrimitive( MeshComponent* pMesh )
    {
        scoped_lock<mutex> lock{ _mutex };
        removeLODPrimitiveLocked( pMesh );
    }

    void PrimitiveRegistry::removeLODPrimitiveLocked( const MeshComponent* pMesh )
    {
        const auto found = _mapLODPrimitiveToIndex.find( pMesh );
        if ( found == _mapLODPrimitiveToIndex.end() )
            return; // 걸려 있지 않았으면 할 일이 없다
        const uint32 index = found->second;
        _mapLODPrimitiveToIndex.erase( found );
        VectorUtil::removeAtSwap( _listLODPrimitive, index );
        if ( index < _listLODPrimitive.size() )
            _mapLODPrimitiveToIndex.insert_or_assign( _listLODPrimitive[index], index );
    }

    void PrimitiveRegistry::updateAssetWaiters( GameSeconds deltaTime )
    {
        // 번호로 돈다 — 함수가 다시 걸면(addAssetWaiter) 같은 자리를 고치거나 뒤에 붙인다. 함수 안에서 프리미티브를 지우는 일(remove)은 없다:
        // 컴포넌트 제거는 틱 밖의 파괴 단계에서만 일어난다. 그래서 함수를 부르는 동안 잠금을 쥐지 않는다(함수가 다시 걸 때 같은 잠금을 잡는다).
        // 도는 동안 빼기(`removeAssetWaiter` — 함수 안에서 자기나 다른 컴포넌트를 내릴 때)는 자리를 비우기만 한다. 빈 자리는 여기서 거둔다.
        {
            scoped_lock<mutex> lock{ _mutex };
            _bWalkingAssetWaiters = SW_TRUE;
        }
        size_t waiterIndex = 0;
        while ( waiterIndex < _listAssetWaiter.size() )
        {
            const AssetWaiter waiter      = _listAssetWaiter[waiterIndex];
            const bool        bStillWaits = waiter._pComponent != nullptr && waiter._pFunction( *waiter._pComponent, deltaTime );
            // 함수가 이 자리를 비웠으면(자기를 뺐다) 남기지 않는다. 다시 걸었으면(같은 컴포넌트, 다른 함수) 그 자리는 그대로 산다.
            // 남기는 자리(대부분)는 목록을 바꾸지 않아 잠그지 않는다 — 대기자 목록은 게임 스레드만 쓴다. 함수가 같은 잠금을 잡으므로 순회 전체를 잠글 수는 없다.
            const bool bKeep = bStillWaits && _listAssetWaiter[waiterIndex]._pComponent != nullptr;
            if ( bKeep )
            {
                ++waiterIndex;
                continue;
            }
            scoped_lock<mutex> lock{ _mutex };
            // 이 자리의 대기자가 아직 걸려 있으면(더 기다리지 않는다) 번호도 지운다. 비운 자리는 빼기가 이미 지웠다.
            if ( _listAssetWaiter[waiterIndex]._pComponent != nullptr )
                (void)_mapAssetWaiterToIndex.erase( _listAssetWaiter[waiterIndex]._pComponent );
            removeAssetWaiterSlotLocked( waiterIndex );
        }
        scoped_lock<mutex> lock{ _mutex };
        _bWalkingAssetWaiters = SW_FALSE;
    }

    void PrimitiveRegistry::markDirty( MeshSlot mesh )
    {
        if ( mesh._pBase == nullptr )
            return;
        const vector<MeshComponent*>& listPrimitive     = std::as_const( _listPrimitive );
        const uint32                  slot              = mesh._pBase->getPrimitiveIndex();
        const bool                    bInvalidDirtySlot = slot == PrimitiveComponent::kInvalidPrimitiveIndex || slot >= listPrimitive.size() || listPrimitive[slot] != mesh._pMesh;
        if ( bInvalidDirtySlot )
            return;
        markSlotDirty( slot );
    }

    void PrimitiveRegistry::markSlotDirty( uint32 slot )
    {
        if ( slot >= _dirtyFlagCapacity )
            return;
        markWordBit( _arrDirtyWord.get(), slot );
    }

    void PrimitiveRegistry::markTransformDirty( uint32 primitiveIndex )
    {
        if ( primitiveIndex >= _dirtyFlagCapacity )
            return;
        markWordBit( _arrTransformDirtyWord.get(), primitiveIndex );
    }

    void PrimitiveRegistry::markWordBit( atomic<uint64>* pArrWord, uint32 slot )
    {
        atomic<uint64>& word = pArrWord[slot >> 6];
        const uint64    bit  = static_cast<uint64>( 1 ) << ( slot & ( kDirtyWordBits - 1u ) );
        // 이미 서 있으면 읽기만 한다. 같은 워드의 이웃 칸을 찍는 워커와 캐시 라인을 다투지 않는다.
        if ( ( word.load( std::memory_order_relaxed ) & bit ) != 0u )
            return;
        if ( ( word.fetch_or( bit, std::memory_order_acq_rel ) & bit ) != 0u )
            return;
        if ( _bAnyDirty.load( std::memory_order_relaxed ) == 0u )
            _bAnyDirty.store( 1u, std::memory_order_release );
    }

    bool PrimitiveRegistry::takeWordBit( atomic<uint64>* pArrWord, uint32 slot )
    {
        const uint64 bit = static_cast<uint64>( 1 ) << ( slot & ( kDirtyWordBits - 1u ) );
        return ( pArrWord[slot >> 6].fetch_and( ~bit, std::memory_order_acq_rel ) & bit ) != 0u;
    }

    PrimitiveRegistry::~PrimitiveRegistry()
    {
        for ( const BatchSlot& batch : _listInstanceBatch )
        {
            if ( batch._pBase != nullptr && batch._pBase->_pRegistry == this )
                batch._pBase->_pRegistry = nullptr;
        }
    }

    void PrimitiveRegistry::addInstanceBatch( BatchSlot batch )
    {
        PrimitiveBatch* const pBatch = batch._pBase;
        if ( pBatch == nullptr )
            return;
        scoped_lock<mutex> lock{ _mutex };
        if ( pBatch->_pRegistry == this )
            return;
        SW_LOG_ASSERT( pBatch->_pRegistry == nullptr, "PrimitiveBatch is already registered to another registry" );
        pBatch->_pRegistry  = this;
        const uint32 count  = pBatch->getCount();
        const uint32 first  = allocateEntrySpan( count );
        pBatch->_firstEntry = first;
        for ( uint32 index = 0; index < count; ++index )
        {
            // 차례는 칸에 남아 있던 값에서 잇는다(지운 배치의 항목도 차례를 남겨 둔다).
            PrimitiveInstanceEntry& entry = _listInstanceEntry[first + index];
            entry._pBatch                 = batch._pMesh;
            entry._index                  = index;
            ++entry._serial;
        }
        _listInstanceBatch.push_back( batch );
        growDirtyFlags( getSlotCount() );
        // 새 항목 칸만 더티로 올린다 — 다른 칸의 번호는 그대로이므로 빌더가 이 칸들만 모은다.
        const uint32 firstSlot = static_cast<uint32>( _listPrimitive.size() ) + first;
        for ( uint32 index = 0; index < count; ++index )
        {
            markSlotDirty( firstSlot + index );
        }
        _liveSlotCount += count;
        _setGeneration.fetch_add( 1, std::memory_order_relaxed );
    }

    uint32 PrimitiveRegistry::allocateEntrySpan( uint32 count )
    {
        const uint32 entryTotal = static_cast<uint32>( _listInstanceEntry.size() );
        if ( count == 0 )
            return entryTotal;
        // 지운 배치의 자리를 다시 쓴다(언리얼 GPUScene 의 `FSpanAllocator`). 맞는 구간이 없으면 끝을 늘린다(다른 칸은 그대로다).
        uint32 start = _entrySpan.allocate( count );
        if ( start == SpanAllocator::kInvalidOffset )
        {
            _entrySpan.grow( entryTotal + count );
            _listInstanceEntry.resize( _entrySpan.getCapacity() );
            start = _entrySpan.allocate( count ); // 늘린 꼬리 구간이 count 이상이라 늘 맞는다
        }
        return start;
    }

    void PrimitiveRegistry::removeInstanceBatch( PrimitiveBatch* pBatch )
    {
        removeInstanceBatches( vector_reference<PrimitiveBatch* const>( &pBatch, 1 ) );
    }

    void PrimitiveRegistry::removeInstanceBatches( vector_reference<PrimitiveBatch* const> listBatch )
    {
        if ( listBatch.empty() )
            return;
        scoped_lock<mutex> lock{ _mutex };
        // 이 레지스트리에 든 배치만 표시한다(널 · 다른 레지스트리 · 미등록 · 두 번 넘긴 배치는 건너뛴다). `_pRegistry` 를 비워 "빠질 배치" 표시로 쓴다.
        bool bAnyRemoved = false;
        for ( PrimitiveBatch* pBatch : listBatch )
        {
            if ( pBatch == nullptr || pBatch->_pRegistry != this )
                continue;
            pBatch->_pRegistry = nullptr;
            bAnyRemoved        = true;
        }
        if ( bAnyRemoved == false )
            return;

        // 등록 목록을 한 번 돌며 표시된 배치의 항목 구간을 비우고 그 칸들을 더티로 올린 뒤 빈 구간 목록에 돌려준다. 남은 배치는 순서대로 당긴다.
        // 항목과 견줄 실제 형식 포인터가 등록 목록에만 있어서 인자 목록이 아니라 이 목록을 돈다(배치마다 찾지 않으니 대량 해제도 O(등록 + 해제)).
        // 항목 자리는 옮기지 않는다 — 옮기면 그 뒤 항목 전부의 칸 번호가 바뀐다. 빈 구간은 자리 순으로 합쳐지므로 비우는 차례는 결과를 바꾸지 않는다.
        const uint32 entryTotal = static_cast<uint32>( _listInstanceEntry.size() );
        const uint32 meshRegion = static_cast<uint32>( _listPrimitive.size() );
        size_t       keepCount  = 0;
        for ( const BatchSlot batch : _listInstanceBatch ) // 사본으로 읽는다 — 남길 것은 아래에서 앞 칸에 다시 쓴다
        {
            PrimitiveBatch* pBatch = batch._pBase;
            if ( pBatch->_pRegistry == this )
            {
                _listInstanceBatch[keepCount++] = batch;
                continue;
            }
            // 위에서 표시한 배치만 `_pRegistry` 가 널이다. 다른 레지스트리가 가져간 배치(`addInstanceBatch` 단언 뒤)는 목록에서만 뺀다. 첫 자리 · 항목은 그쪽 것이다.
            if ( pBatch->_pRegistry != nullptr )
                continue;
            const uint32 first           = pBatch->_firstEntry;
            const uint32 count           = pBatch->getCount();
            const bool   bOutsideEntries = first > entryTotal || count > entryTotal - first || ( count > 0 && _listInstanceEntry[first]._pBatch != batch._pMesh );
            pBatch->_firstEntry          = 0;
            if ( bOutsideEntries )
                continue; // 항목 목록과 어긋난 배치 — 항목은 건드리지 않는다
            for ( uint32 index = 0; index < count; ++index )
            {
                // 차례는 남긴다 — 다음에 이 칸을 받는 항목이 다른 차례가 되게.
                _listInstanceEntry[first + index]._pBatch = nullptr;
                _listInstanceEntry[first + index]._index  = 0;
                markSlotDirty( meshRegion + first + index );
            }
            _liveSlotCount -= count;
            _entrySpan.free( first, count );
        }
        // `resize` 는 슬롯의 기본 생성자를 요구한다. 빈 슬롯을 만들 수 없게 기본 생성자를 두지 않아서 뒤를 지운다.
        _listInstanceBatch.erase( _listInstanceBatch.begin() + static_cast<ptrdiff_t>( keepCount ), _listInstanceBatch.end() );
        _setGeneration.fetch_add( 1, std::memory_order_relaxed );
    }

    void PrimitiveRegistry::markInstanceDirty( PrimitiveBatch* pBatch, uint32 index )
    {
        const bool bInvalidInstanceDirty = pBatch == nullptr || pBatch->_pRegistry != this || index >= pBatch->getCount();
        if ( bInvalidInstanceDirty )
            return;
        // 잠금 없이 메시 칸 영역의 크기를 읽는다. 영역이 그 사이 늘면 번호가 어긋나지만, 늘리기는 배치 세대를 올려
        // 다음 빌드가 전체 수집으로 가므로 깃발 하나가 엉뚱한 자리에 서도 답은 틀리지 않는다.
        const uint32 slot = static_cast<uint32>( std::as_const( _listPrimitive ).size() ) + pBatch->_firstEntry + index;
        markSlotDirty( slot );
    }

    bool PrimitiveRegistry::hasDirty() const
    {
        return _bAnyDirty.load( std::memory_order_acquire ) != 0u;
    }

    void PrimitiveRegistry::consumeDirty( vector<uint32>& outListStateSlot, vector<uint32>& outListTransformSlot )
    {
        outListStateSlot.clear();
        outListTransformSlot.clear();
        scoped_lock<mutex> lock{ _mutex };
        if ( hasDirty() == false )
            return;
        // "하나라도" 를 훑기 전에 내린다. 훑는 동안 워커가 새로 찍으면 다시 서서 다음 프레임에 잡힌다.
        // (이미 지난 칸이면 그 프레임에는 헛훑기 한 번, 아직 안 지난 칸이면 이번에 잡힌다. 어느 쪽도 잃지 않는다.)
        _bAnyDirty.store( 0u, std::memory_order_release );
        // 워드를 훑는다. 8000 칸이 워드 125 개다. 빈 워드는 읽기만, 선 워드만 exchange 한 번 하고 켜진 비트를 골라 돈다.
        // 번호 공간은 줄지 않는다(지운 칸은 비워 둔다). 공간 밖 비트는 없지만 경계는 그대로 본다.
        const uint32 count     = MathUtil::min( getSlotCount(), _dirtyFlagCapacity );
        const uint32 wordCount = ( count + ( kDirtyWordBits - 1u ) ) / kDirtyWordBits;
        // 만 칸이 한꺼번에 움직이므로 칸마다 `push_back` 하지 않는다. 칸 수만큼 열고 주소로 적은 뒤 줄인다.
        VectorUtil::resizeForOverwrite( outListStateSlot, count );
        VectorUtil::resizeForOverwrite( outListTransformSlot, count );
        uint32* const pStateSlot     = outListStateSlot.data();
        uint32* const pTransformSlot = outListTransformSlot.data();
        uint32        stateCount     = 0;
        uint32        transformCount = 0;
        for ( uint32 wordIndex = 0; wordIndex < wordCount; ++wordIndex )
        {
            atomic<uint64>& stateWord     = _arrDirtyWord[wordIndex];
            atomic<uint64>& transformWord = _arrTransformDirtyWord[wordIndex];
            if ( stateWord.load( std::memory_order_relaxed ) == 0u && transformWord.load( std::memory_order_relaxed ) == 0u )
                continue;
            const uint64 stateBits = stateWord.exchange( 0u, std::memory_order_acq_rel );
            // 렌더 상태까지 바뀐 칸은 어차피 다시 모으므로 트랜스폼 목록에서 뺀다.
            const uint64 transformBits = transformWord.exchange( 0u, std::memory_order_acq_rel ) & ~stateBits;
            MathUtil::forEachSetBit( stateBits, [&]( uint32 bit )
            {
                const uint32 slot = wordIndex * kDirtyWordBits + bit;
                if ( slot < count )
                    pStateSlot[stateCount++] = slot;
            } );
            MathUtil::forEachSetBit( transformBits, [&]( uint32 bit )
            {
                const uint32 slot = wordIndex * kDirtyWordBits + bit;
                if ( slot < count )
                    pTransformSlot[transformCount++] = slot;
            } );
        }
        VectorUtil::resizeForOverwrite( outListStateSlot, stateCount );
        VectorUtil::resizeForOverwrite( outListTransformSlot, transformCount );
        ++_meshChangeGeneration;
        recordMeshChanges( outListStateSlot, _listMeshChangeGeneration );
        recordMeshChanges( outListStateSlot, _listMeshStateChangeGeneration );
        recordMeshChanges( outListTransformSlot, _listMeshChangeGeneration );
    }

    void PrimitiveRegistry::markMeshChanged( const vector<uint32>& listSlot )
    {
        if ( listSlot.empty() )
            return;
        scoped_lock<mutex> lock{ _mutex };
        ++_meshChangeGeneration;
        const uint32  slotCount              = static_cast<uint32>( _listMeshChangeGeneration.size() );
        uint64* const pChangeGeneration      = _listMeshChangeGeneration.data();
        uint64* const pStateChangeGeneration = _listMeshStateChangeGeneration.data();
        for ( const uint32 slot : listSlot )
        {
            if ( slot >= slotCount )
                continue;
            pChangeGeneration[slot]      = _meshChangeGeneration;
            pStateChangeGeneration[slot] = _meshChangeGeneration;
        }
    }

    void PrimitiveRegistry::recordMeshChanges( const vector<uint32>& listSlot, vector<uint64>& inoutListGeneration )
    {
        // 목록은 오름차순이고 메시 칸이 인스턴스 항목보다 앞이다.
        const uint32  slotCount         = static_cast<uint32>( inoutListGeneration.size() );
        uint64* const pChangeGeneration = inoutListGeneration.data();
        for ( const uint32 slot : listSlot )
        {
            if ( slot >= slotCount )
                break;
            pChangeGeneration[slot] = _meshChangeGeneration;
        }
    }

    bool PrimitiveRegistry::collectMeshChanges( uint64 sinceGeneration, vector<uint32>& outListSlot, bool bIncludePending ) const
    {
        return collectChangedSlots( _listMeshChangeGeneration, sinceGeneration, bIncludePending, bIncludePending, outListSlot );
    }

    bool PrimitiveRegistry::collectMeshStateChanges( uint64 sinceGeneration, vector<uint32>& outListSlot ) const
    {
        return collectChangedSlots( _listMeshStateChangeGeneration, sinceGeneration, true, false, outListSlot );
    }

    bool PrimitiveRegistry::collectChangedSlots( const vector<uint64>& listGeneration, uint64 sinceGeneration, bool bStatePending, bool bTransformPending, vector<uint32>& outListSlot ) const
    {
        outListSlot.clear();
        // 다른 레지스트리의 세대(앞 구간이든 뒤 구간이든)는 이 칸 세대로 거슬러 갈 수 없다 — 다시 만든다.
        const bool bOtherRegistry = sinceGeneration < _meshChangeGenerationStart || sinceGeneration > _meshChangeGeneration;
        if ( bOtherRegistry )
            return false;
        const bool bScanPending = ( bStatePending || bTransformPending ) && hasDirty();
        if ( sinceGeneration == _meshChangeGeneration && bScanPending == false )
            return true;
        // 지난 변경과 대기 중인 더티를 칸 순서로 한 번에 본다 — 따로 모아 덧붙이면 움직이는 칸마다 두 번 담겨 정렬이 프레임 비용이 된다.
        constexpr uint32 kSlotsPerWord = 64u;
        const uint32     slotCount     = static_cast<uint32>( listGeneration.size() );
        const uint32     pendingCount  = bScanPending ? MathUtil::min( slotCount, _dirtyFlagCapacity ) : 0u;
        // 칸 전체를 프레임마다 훑는다 — 검사 빌드의 `vector` 접근(원소마다 원자 갱신 둘)이 훑기보다 비싸 주소를 한 번만 뜨고, 고르는 칸은 분기 없이 적는다.
        const uint64* const pChangeGeneration = listGeneration.data();
        outListSlot.resize( slotCount );
        uint32* const pOutSlot = outListSlot.data();
        uint32        outCount = 0;
        for ( uint32 wordStart = 0; wordStart < slotCount; wordStart += kSlotsPerWord )
        {
            const uint32 wordIndex        = wordStart / kSlotsPerWord;
            const uint64 statePending     = bStatePending && wordStart < pendingCount ? _arrDirtyWord[wordIndex].load( std::memory_order_acquire ) : 0u;
            const uint64 transformPending = bTransformPending && wordStart < pendingCount ? _arrTransformDirtyWord[wordIndex].load( std::memory_order_acquire ) : 0u;
            const uint64 pending          = statePending | transformPending;
            const uint32 wordEnd          = MathUtil::min( wordStart + kSlotsPerWord, slotCount );
            for ( uint32 slot = wordStart; slot < wordEnd; ++slot )
            {
                const bool bPending = slot < pendingCount && ( ( pending >> ( slot - wordStart ) ) & 1u ) != 0u;
                const bool bChanged = bPending || pChangeGeneration[slot] > sinceGeneration;
                pOutSlot[outCount]  = slot; // `outCount` 는 늘 `slot` 이하라 자리가 있다
                outCount += bChanged ? 1u : 0u;
            }
        }
        outListSlot.resize( outCount );
        return true;
    }

    void PrimitiveRegistry::clearDirtyLocked()
    {
        _bAnyDirty.store( 0u, std::memory_order_release );
        const uint32 wordCount = _dirtyFlagCapacity / kDirtyWordBits;
        for ( uint32 wordIndex = 0; wordIndex < wordCount; ++wordIndex )
        {
            if ( _arrDirtyWord[wordIndex].load( std::memory_order_relaxed ) != 0u )
                _arrDirtyWord[wordIndex].store( 0u, std::memory_order_release );
            if ( _arrTransformDirtyWord[wordIndex].load( std::memory_order_relaxed ) != 0u )
                _arrTransformDirtyWord[wordIndex].store( 0u, std::memory_order_release );
        }
    }
} // namespace sw
