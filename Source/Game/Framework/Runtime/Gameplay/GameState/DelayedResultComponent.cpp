#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/GameState/DelayedResultComponent.h"

#include "Core/String/StringBuilder.h"

#include "Engine/Gameplay/Behavior/ActionRegistry.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/PlayerConditions.h"

namespace sw
{
    DelayedResultComponent::DelayedResultComponent( GameObject& owner )
        : Component{ owner }
        , _listCall{}
    {
    }

    ResultStep DelayedResultComponent::decide( int32 trigger, int32 state, int32 day )
    {
        if ( state == 0 )
            return trigger != 0 ? ResultStep::Schedule : ResultStep::Wait;
        // 잡은 날은 day + 1 로 적는다(0 일에도 플래그가 선다). 음수는 이미 전달한 것이다.
        return state > 0 && day >= state - 1 ? ResultStep::Deliver : ResultStep::Wait;
    }

    void DelayedResultComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _listCall.clear();
        _listCall.resize( _listResult.size() );
        StringBuilder<constant::buffer::kMax256> sourceName;
        sourceName.appendFormat( "delayed result '%#'", getOwner().getName().c_str() );
        for ( size_t index = 0; index < _listResult.size(); ++index )
        {
            for ( const string_view token : GameActionCall::splitCallList( _listResult[index]._actions ) )
            {
                GameActionCall call;
                if ( GameActionCall::compileText( token, sourceName.view(), call ) ) // 틀린 글은 읽기가 오류를 남긴다
                    _listCall[index].push_back( std::move( call ) );
            }
        }
    }

    void DelayedResultComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const GameStateComponent* const pWorld = GameStateComponent::findOpen( getOwner().getManager() );
        if ( pWorld == nullptr )
            return;
        const GameFlags& flags = pWorld->getFlags();
        for ( const DelayedResultEntry& entry : _listResult )
        {
            if ( decide( flags.getFlag( entry._trigger ), flags.getFlag( entry._state ), pWorld->getClock().getDay() ) == ResultStep::Wait )
                continue;
            context.deferPostTickOnComponent( *this, []( DelayedResultComponent& self, GameObjectManager& manager )
            { self.advanceResults( manager ); } );
            return;
        }
    }

    void DelayedResultComponent::advanceResults( const GameObjectManager& manager )
    {
        GameStateComponent* const pWorld = GameStateComponent::findOpen( &manager );
        if ( pWorld == nullptr || _listCall.size() != _listResult.size() )
            return;
        GameFlags&         flags = pWorld->getFlags();
        const int32        day   = pWorld->getClock().getDay();
        GameObject&        owner = getOwner();
        const ActionSource source{ hashed_string( owner.getName().c_str() ), owner.getHandle() };
        ActionContext      actionContext;
        PlayerConditions::fillForActions( owner, &manager, actionContext._world );
        actionContext._world.set<ActionTargetSlot>( &owner );
        actionContext._world.set<ActionSourceSlot>( &source );
        actionContext._pOwner = &owner;
        for ( size_t index = 0; index < _listResult.size(); ++index )
        {
            const DelayedResultEntry& entry = _listResult[index];
            const ResultStep          step  = decide( flags.getFlag( entry._trigger ), flags.getFlag( entry._state ), day );
            if ( step == ResultStep::Schedule )
            {
                flags.setFlag( entry._state, day + entry._delayDays + 1 );
            }
            else if ( step == ResultStep::Deliver )
            {
                flags.setFlag( entry._state, kDeliveredState ); // 동작이 선택 플래그를 고쳐도 두 번 부르지 않는다
                for ( const GameActionCall& call : _listCall[index] )
                {
                    (void)call.invoke( actionContext ); // 실패는 동작 추적(`action.trace`)이 남긴다
                }
            }
        }
    }
} // namespace sw
