/**
 * @file StructuralChangeBuffer.cpp
 * @brief 틱 중 규칙 — 동결 · 지연 큐 · 비우는 순서 · 스레드별 틱 상태입니다.
 */
#include "pch.h"

#include "Engine/World/Object/GameObject/Tick/StructuralChangeBuffer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/ScopedRollback.h"
#include "Core/Container/unordered_map.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneTransformHierarchy.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

namespace sw
{
    /**
     * @brief 콜백 구간의 지점을 듭니다 — 콜백 종류마다 만들 때 하나, 대상 형식마다 처음 볼 때 하나(`GameObjectManager` 의 시작 구간 표와 같은 꼴).
     * @details 배포는 계측이 없어 빈 형식이고 만들지도 않는다(헤더는 구성과 무관하게 같은 배치다).
     */
    struct DeferredDelegateQueue::CallbackScopeTable
    {
#if SW_PROFILE_COMPILED
        /** @brief `KeyedCallback::_callback` 대안 차례의 구간 이름 끝입니다. */
        static constexpr const utf8* kArrCallbackTypeName[] = { "callback", "component", "object", "scene" };
        static_assert( SW_COUNT_OF( kArrCallbackTypeName ) == std::variant_size_v<decltype( KeyedCallback::_callback )> );

        unordered_map<hashed_string, ProfileScopeID> _mapTypeToScope; ///< 컴포넌트 형식 → 지점
        ProfileScopeID                               _arrCallbackTypeScope[SW_COUNT_OF( kArrCallbackTypeName )]{};

        CallbackScopeTable()
            : _mapTypeToScope{}
        {
            for ( size_t index = 0; index < SW_COUNT_OF( kArrCallbackTypeName ); ++index )
            {
                _arrCallbackTypeScope[index] = FrameProfilerSubsystem::registerEngineNamedScope( "GT.Scene.tick.postTick.", kArrCallbackTypeName[index], nullptr );
            }
        }

        /** @brief @p pComponent 가 있으면 그 형식의 지점, 없으면 콜백 종류(`std::variant::index`) @p callbackType 의 지점입니다. */
        ProfileScopeID getOrCreateScope( size_t callbackType, const Component* pComponent )
        {
            if ( pComponent == nullptr )
                return _arrCallbackTypeScope[callbackType];
            const auto [scopeIter, bNewType] = _mapTypeToScope.try_emplace( pComponent->getTypeName() );
            if ( bNewType )
                scopeIter->second = FrameProfilerSubsystem::registerEngineNamedScope( "GT.Scene.tick.postTick.type.", scopeIter->first.c_str(), nullptr );
            return scopeIter->second;
        }
#endif
    };

    void DeferredDelegateQueue::enableCallbackProfile()
    {
#if SW_PROFILE_COMPILED
        _pCallbackScope = make_unique<CallbackScopeTable>();
#endif
    }

    vector<unique_ptr<LockedSwapQueue<DeferredDelegateQueue::KeyedCallback>>> DeferredDelegateQueue::makeSlotList()
    {
        // 서비스가 없으면(엔진 없는 테스트) 슬롯 하나 + 넘침이다.
        const uint32                                       slotCount = EngineThreadAccess::getParallelScratchSlotCount() + 1;
        vector<unique_ptr<LockedSwapQueue<KeyedCallback>>> listSlot;
        listSlot.reserve( slotCount );
        for ( uint32 slot = 0; slot < slotCount; ++slot )
        {
            listSlot.push_back( make_unique<LockedSwapQueue<KeyedCallback>>() );
        }
        return listSlot;
    }

    DeferredDelegateQueue::DeferredDelegateQueue()
        : _listSlot{ makeSlotList() }
        , _sequence{ 0 }
        , _listTaken{}
        , _listProcessing{}
    {
        _listProcessing.reserve( constant::buffer::kMax128 );
    }

    DeferredDelegateQueue::~DeferredDelegateQueue() = default;

    void DeferredDelegateQueue::push( Callback callback )
    {
        if ( callback.isBound() == false )
            return;
        KeyedCallback keyed{};
        keyed._callback = std::move( callback );
        pushKeyed( std::move( keyed ) );
    }

    void DeferredDelegateQueue::push( GameObjectManager& manager, ComponentHandle target, ComponentCallback callback )
    {
        if ( callback.isBound() == false )
            return;
        KeyedCallback keyed{};
        keyed._pTargetManager = &manager;
        keyed._target         = target;
        keyed._callback       = std::move( callback );
        pushKeyed( std::move( keyed ) );
    }

    void DeferredDelegateQueue::push( GameObjectManager& manager, uint64 objectID, ObjectCallback callback )
    {
        if ( callback.isBound() == false )
            return;
        KeyedCallback keyed{};
        keyed._pTargetManager = &manager;
        keyed._target         = ComponentHandle::makeOwned( objectID, 0 );
        keyed._callback       = std::move( callback );
        pushKeyed( std::move( keyed ) );
    }

    void DeferredDelegateQueue::push( GameObjectManager& manager, SceneCallback callback )
    {
        if ( callback.isBound() == false )
            return;
        KeyedCallback keyed{};
        keyed._pTargetManager = &manager;
        keyed._callback       = std::move( callback );
        pushKeyed( std::move( keyed ) );
    }

    void DeferredDelegateQueue::pushKeyed( KeyedCallback keyed )
    {
        keyed._key = StructuralChangeBuffer::getThreadState().computeOrderKey( _sequence.fetch_add( 1, std::memory_order_relaxed ) );
        // 슬롯을 받지 못한 스레드(도우미 칸이 다 찬 드문 경우)는 끝의 넘침 큐로 간다 — 같은 키로 정렬되므로 순서는 같다.
        const uint32 slot = MathUtil::min( EngineThreadAccess::getParallelScratchSlot(), static_cast<uint32>( _listSlot.size() - 1 ) );
        _listSlot[slot]->push( std::move( keyed ) );
    }

    void DeferredDelegateQueue::flush()
    {
        _flushThread.assertHeld(); // `flush` 는 한 스레드(게임 스레드)만 부른다
        for ( const unique_ptr<LockedSwapQueue<KeyedCallback>>& pSlot : _listSlot )
        {
            if ( pSlot->takeAll( _listTaken ) == false )
                continue;
            for ( KeyedCallback& keyed : _listTaken )
            {
                _listProcessing.push_back( std::move( keyed ) );
            }
            _listTaken.clear();
        }
        if ( _listProcessing.empty() )
            return;
        VectorUtil::sort( _listProcessing, []( const KeyedCallback& left, const KeyedCallback& right )
        { return left._key.isBefore( right._key ); } );
        for ( KeyedCallback& keyed : _listProcessing )
        {
            Callback*          pCallback          = std::get_if<Callback>( &keyed._callback );
            ComponentCallback* pComponentCallback = std::get_if<ComponentCallback>( &keyed._callback );
            ObjectCallback*    pObjectCallback    = std::get_if<ObjectCallback>( &keyed._callback );
            SceneCallback*     pSceneCallback     = std::get_if<SceneCallback>( &keyed._callback );
            Component*         pComponent         = pComponentCallback != nullptr ? keyed._pTargetManager->resolveComponent( keyed._target ) : nullptr;
#if SW_PROFILE_COMPILED
            const ScopedFrameProfile callbackScope{ _pCallbackScope != nullptr ? _pCallbackScope->getOrCreateScope( keyed._callback.index(), pComponent ) : ProfileScopeID{} };
#endif
            if ( pCallback != nullptr )
            {
                ( *pCallback )();
            }
            else if ( pComponent != nullptr )
            {
                ( *pComponentCallback )( *pComponent );
            }
            else if ( pObjectCallback != nullptr )
            {
                GameObject* pObject = keyed._pTargetManager->findGameObjectByID( keyed._target.objectID() );
                if ( pObject != nullptr )
                    ( *pObjectCallback )( *pObject );
            }
            else if ( pSceneCallback != nullptr )
            {
                ( *pSceneCallback )( *keyed._pTargetManager );
            }
        }
        _listProcessing.clear();
    }

    bool DeferredDelegateQueue::isEmpty() const
    {
        for ( const unique_ptr<LockedSwapQueue<KeyedCallback>>& pSlot : _listSlot )
        {
            if ( pSlot->isEmpty() == false )
                return false;
        }
        return true;
    }

    void DeferredDelegateQueue::clear()
    {
        // 처리 목록은 건드리지 않는다. 비우기 밖에서는 늘 비어 있고, 비우는 중(콜백이 씬을 비우는 경우)이면 지금 도는 목록이다.
        for ( const unique_ptr<LockedSwapQueue<KeyedCallback>>& pSlot : _listSlot )
        {
            pSlot->clear();
        }
    }

    namespace
    {
        /**
         * @brief 이 스레드의 틱 상태입니다(`StructuralChangeBuffer::getThreadState`). Engine 의 이 TU 하나에만 있습니다(파일 머리말).
         * @details 포인터뿐이라 초기화가 상수이고, TLS 접근에 감싸는 함수가 붙지 않습니다.
         */
        thread_local TickThreadState t_tickThreadState{};

        /** @brief 병렬 for 의 본문을 부른 틱의 상태로 감쌉니다(`StructuralChangeBuffer::runParallelWithTickState`). 상태는 사본이다 — 부른 스레드의 칸은 합류를 기다리며 돕는 청크가 바꾼다. */
        struct TickParallelForJob
        {
            const ParallelBlockDelegate* _pBody{ nullptr };
            TickThreadState              _state{};

            void runBlock( uint32 start, uint32 end ) const
            {
                const ScopedRollback<TickThreadState> stateScope{ t_tickThreadState, _state };
                t_tickThreadState._parallelBlockStart = start;
                if ( _state._pHierarchy != nullptr )
                    t_tickThreadState._pListPendingSlot = _state._pHierarchy->findPendingSlotList(); // 목록은 스레드마다 하나다
                const ScopedParallelForWrapper wrapper{ &StructuralChangeBuffer::runParallelWithTickState };
                ( *_pBody )( start, end );
            }
        };
    } // namespace

    TickOrderKey TickThreadState::computeOrderKey( uint64 sequence ) const
    {
        SW_LOG_ASSERT( _parallelForDepth <= 1, "겹친 parallelFor 의 안쪽 본문에서 일을 미뤘다 - 순서 키가 블록 하나만 담아 실행마다 순서가 달라진다. 결과를 칸에 적고 바깥 본문에서 미룬다" );
        TickOrderKey key{};
        key._writerID           = _pTickWriter != nullptr ? _pTickWriter->getObjectID() : 0;
        key._parallelForOrdinal = _parallelForOrdinal;
        key._sequence           = sequence;
        key._dispatchOrdinal    = _dispatchOrdinal;
        key._parallelBlockStart = _parallelBlockStart;
        return key;
    }

    ScopedStructuralFreeze::ScopedStructuralFreeze( StructuralChangeBuffer& buffer, Type type )
        : _buffer{ buffer }
        , _type{ type }
    {
        if ( type == Type::ParallelTick )
        {
            SW_ASSERT( buffer.isFrozen() == false ); // 틱 디스패치는 겹쳐 돌지 않는다
            buffer.freeze();
        }
        buffer._freezeDepth.fetch_add( 1, std::memory_order_acq_rel );
    }

    ScopedStructuralFreeze::~ScopedStructuralFreeze()
    {
        _buffer._freezeDepth.fetch_sub( 1, std::memory_order_acq_rel );
        if ( _type == Type::ParallelTick )
            _buffer.thaw();
    }

    StructuralChangeBuffer::StructuralChangeBuffer()
        : _freezeDepth{ 0 }
        , _bFrozen{ false }
        , _bDeferredHierarchyChange{ SW_FALSE }
        , _structuralQueue{}
        , _postTickQueue{}
    {
        _postTickQueue.enableCallbackProfile();
    }

    void StructuralChangeBuffer::freeze()
    {
        // 지난 단계의 구조 변경 큐는 `flush` 가 비웠다 — 이번 단계의 계층 변경 미룸을 새로 센다.
        _bDeferredHierarchyChange.store( SW_FALSE, std::memory_order_relaxed );
        _bFrozen.store( true, std::memory_order_release );
    }

    void StructuralChangeBuffer::thaw()
    {
        _bFrozen.store( false, std::memory_order_release );
    }

    void StructuralChangeBuffer::markHierarchyChangeDeferred()
    {
        // "하나라도" 플래그 — 이미 서 있으면 쓰지 않는다(워커가 공유 칸에 거듭 쓰지 않게).
        if ( _bDeferredHierarchyChange.load( std::memory_order_relaxed ) == SW_FALSE )
            _bDeferredHierarchyChange.store( SW_TRUE, std::memory_order_relaxed );
    }

    void StructuralChangeBuffer::deferHierarchyChange( Callback func )
    {
        markHierarchyChangeDeferred();
        _structuralQueue.push( std::move( func ) );
    }

    void StructuralChangeBuffer::deferHierarchyChange( GameObjectManager& manager, ComponentHandle target, DeferredDelegateQueue::ComponentCallback func )
    {
        markHierarchyChangeDeferred();
        _structuralQueue.push( manager, target, std::move( func ) );
    }

    void StructuralChangeBuffer::deferPostTick( Callback func )
    {
        _postTickQueue.push( std::move( func ) );
    }

    void StructuralChangeBuffer::executeOrDeferPostTick( Callback func )
    {
        if ( func.isBound() == false )
            return;
        // 콜백 구간도 미룬다. 미룬 일이 컴포넌트를 비우고 다시 만들 수 있고(제자리 상태 읽기), 그 구간에서는 해체가 미뤄져 옛 컴포넌트가 남는다.
        if ( isComponentDestroyDeferred() )
            _postTickQueue.push( std::move( func ) );
        else
            func();
    }

    void StructuralChangeBuffer::executeOrDeferPostTick( GameObjectManager& manager, DeferredDelegateQueue::SceneCallback func )
    {
        if ( func.isBound() == false )
            return;
        // 미루는 까닭은 위 판과 같다.
        if ( isComponentDestroyDeferred() )
            _postTickQueue.push( manager, std::move( func ) );
        else
            func( manager );
    }

    void StructuralChangeBuffer::flush( GameObjectManager& manager )
    {
        // 지연된 구조 변경(컴포넌트 추가 · attach · detach · 태그 · 활성)을 (디스패치, 쓴 오브젝트, 부른 순서) 순으로 먼저 적용한다. 지연 큐 · 파괴보다 앞이다.
        {
            SW_PROFILE_SCOPE( "GT.Scene.tick.deferredTransforms" );
            _structuralQueue.flush();
        }

        // 틱 중의 세터가 쓴 것(대기 칸 · 쓰기 큐)을 적용한다. 구조 변경(위의 지연 attach · detach)이 끝난 뒤라 부모 사슬이 안정됐다.
        {
            SW_PROFILE_SCOPE( "GT.Scene.tick.queuedTransforms" );
            manager.getTransformHierarchy().applyTickWrites( manager.getPrimitiveRegistry() );
        }

        // 병렬 onTick 이 미룬 스폰 · 데미지 · 태그, 그리고 그것이 만든 오브젝트의 병합.
        {
            SW_PROFILE_SCOPE( "GT.Scene.tick.postTick" );
            // 셋 다 비었으면 잠금 한 번에 돌아가므로 이 구간의 몫은 미룬 콜백 · 새 오브젝트 · 시작 수를 따른다. 어느 쪽인지 하위 구간이 가른다.
            {
                SW_PROFILE_SCOPE( "GT.Scene.tick.postTick.queue" );
                _postTickQueue.flush();
            }
            {
                SW_PROFILE_SCOPE( "GT.Scene.tick.postTick.merge" );
                manager.mergePendingAdds();
            }
            // 틱이 만든 것(스폰)은 같은 프레임 안에 시작한다.
            SW_PROFILE_SCOPE( "GT.Scene.tick.postTick.beginPlay" );
            manager.dispatchTickBeginPlay( manager.makeStartPieceBudget() );
        }
    }

    void StructuralChangeBuffer::flushUntilEmpty( GameObjectManager& manager )
    {
        // 서로 다시 미루는 고리를 끊는 상한이다. 정상이면 한두 번에 빈다.
        constexpr uint32 kMaxFlushPass = 64;
        for ( uint32 pass = 0; pass < kMaxFlushPass; ++pass )
        {
            flush( manager );
            if ( _structuralQueue.isEmpty() && _postTickQueue.isEmpty() )
                return;
        }
        // 상한에 닿으면 남은 것을 호출하지 않고 버린다. SW_ASSERT 로 멈추면 언로드가 반쯤 끝난 채 남고, 남겨 두면 모듈이 내려간 뒤
        // 다음 프레임 `flush` 가 없는 코드를 부른다. 게임 쪽 일 몇 개를 잃는 편이 안전하다.
        SW_LOG_ERROR_ID( "StructuralChangeBuffer.DeferredWorkKeptRe", "Deferred work kept re-queueing after %# flush passes before module unload; discarding the rest", kMaxFlushPass );
        clear();
    }

    void StructuralChangeBuffer::clear()
    {
        _structuralQueue.clear();
        _postTickQueue.clear();
    }

    TickThreadState& StructuralChangeBuffer::getThreadState()
    {
        return t_tickThreadState;
    }

    const GameObject* StructuralChangeBuffer::getTickingObject()
    {
        return t_tickThreadState._pTickingObject;
    }

    void StructuralChangeBuffer::runParallelWithTickState( TaskSubsystem* pTasks, uint32 count, const ParallelSchedule& schedule, const Delegate<void( uint32, uint32 )>& body )
    {
        ++t_tickThreadState._parallelForOrdinal;
        TickParallelForJob job{ &body, t_tickThreadState };
        ++job._state._parallelForDepth;
        TaskSubsystem::parallelFor( pTasks, count, schedule, SW_DELEGATE_METHOD( ParallelBlockDelegate, &TickParallelForJob::runBlock, &job ) );
    }

    bool StructuralChangeBuffer::isInParallelTick()
    {
        return t_tickThreadState._parallelTickGroup != TickThreadState::kNoParallelTick;
    }
} // namespace sw
