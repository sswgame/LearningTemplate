/**
 * @file TickBatchRegistrySubsystem.cpp
 * @brief 타입별 일괄 틱 레지스트리 구현입니다(서비스 범위의 등록 목록 · 세대, 모듈을 올리고 내리는 길이 붙이고 떼는 등록자).
 */
#include "pch.h"

#include "Engine/Object/GameObject/Tick/TickBatchRegistrySubsystem.h"

#include "Core/Log/ScopedDeferredLog.h"

#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Object/Component/Component.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    Subscription TickBatchRegistrySubsystem::subscribeEntry( Entry& entry )
    {
        // 물려받은 형식은 조상의 모드로 돌므로 올릴 것이 없다(결함이 아니라 로그하지 않는다). 타입 · 함수가 빈 다른 줄은 아래 검사가 결함으로 알린다.
        if ( entry._bInheritsTick )
            return {};
        const auto isComplete = []( const Entry& candidate )
        { return candidate._pStaticType != nullptr && ( candidate._mode != TickMode::Batch || candidate._pFunction != nullptr ); };
        if ( validateUnnamedRegistration( &entry, "Tick batch entry", isComplete ) == false )
            return {};
        Subscription subscription;
        {
            const ScopedDeferredLog deferredLog;
            ScopedLock<mutex>       lock{ _mutex };
            subscription = _listEntry.addSubscribed( &entry, "Tick batch entry" ); // 같은 줄을 다시 올리면 `AlreadyPresent` 라 빈 구독이다(먼저 받은 구독이 쥔다)
        }
        if ( subscription.isActive() )
            _generation.fetch_add( 1, std::memory_order_acq_rel );
        return subscription;
    }

    void TickBatchRegistrySubsystem::releaseEntry( Entry* pEntry )
    {
        bool bRemoved = false;
        {
            ScopedLock<mutex> lock{ _mutex };
            bRemoved = _listEntry.remove( pEntry );
        }
        if ( bRemoved )
            _generation.fetch_add( 1, std::memory_order_acq_rel );
    }

    TickTypeDispatch TickBatchRegistrySubsystem::findDispatch( const TypeInfo* pType )
    {
        TickTypeDispatch      dispatch{};
        ScopedLock<mutex>     lock{ _mutex };
        const vector<Entry*>& listEntry = _listEntry.getItems();
        // 정확한 타입의 줄이 함수와 모드를, 없으면 가장 가까운 조상의 줄이 모드만 준다.
        for ( const TypeInfo* pCursor : pType != nullptr ? pType->getTypeChain() : TypeChain{} )
        {
            for ( size_t index = listEntry.size(); index > 0; --index )
            {
                // 주소가 아니라 지금의 `StaticType` 과 비교한다 — 모듈을 다시 올리면 타입 정보가 새로 만들어질 수 있다.
                const Entry* const pEntry = listEntry[index - 1];
                if ( pEntry->_pStaticType() != pCursor )
                    continue;
                dispatch._mode      = pEntry->_mode;
                dispatch._pFunction = pCursor == pType ? pEntry->_pFunction : nullptr;
                return dispatch;
            }
        }
        return dispatch;
    }

    void tickBatchVirtual( TickThreadState& threadState, const TickBatchElement* pElement, uint32 count, const TickBatchCall& call )
    {
        SW_PROFILE_SCOPE( "GT.Scene.tickBatch.virtual" );
        uint32 tickCount = 0;
        for ( uint32 index = 0; index < count; ++index )
        {
            const TickBatchElement& element = pElement[index];
            Component*              pComp   = element._pComponent;
            threadState._pTickingObject     = element._pObject;
            threadState._pTickWriter        = element._pObject;
            if ( shouldRunTickElement( *pComp, call._subTickID ) == false )
                continue;
            const TickTurn turn = call.computeTurn( pComp->getComponentID() );
            if ( turn._intervalCount == 0 )
                continue;
            TickContext context{ *element._pObject, turn };
            if ( call._subTickID == 0 )
                ReflectAccess<ComponentTickAccessTag>::tick( *pComp, context );
            else
                ReflectAccess<ComponentTickAccessTag>::subTick( *pComp, call._subTickID, context );
            ++tickCount;
        }
        SW_PROFILE_COUNT_VERBOSE( "GT.Scene.tick.virtualTicks", tickCount );
    }

    uint32 TickBatchRegistrySubsystem::getRegisteredCount()
    {
        ScopedLock<mutex> lock{ _mutex };
        return _listEntry.getCount();
    }
} // namespace sw

namespace sw
{
    // 일괄 틱 함수 표 — 데이터 종류와 같이 모듈을 올리는 길이 정적 등록자를 붙인다.
    SW_ENGINE_SUBSYSTEM_SLOT( TickBatchRegistrySubsystem );
    SW_ENGINE_SUBSYSTEM( TickBatchRegistrySubsystem, Shared, engine::kDefaultSubsystemFactory );
} // namespace sw
