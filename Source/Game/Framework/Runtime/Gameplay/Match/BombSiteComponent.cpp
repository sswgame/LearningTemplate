#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Match/BombSiteComponent.h"

#include "Core/Math/Math.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

namespace sw
{
    BombSiteComponent::BombSiteComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void BombSiteComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.forEachStep( *this, &BombSiteComponent::queueStep );
        context.deferPostTickOnComponent( *this, []( BombSiteComponent& site, GameObjectManager& manager )
        { site.advance( manager ); } );
    }

    bool BombSiteComponent::pollPresence( const GameObjectManager& manager, const TagContainer& tags )
    {
        const SceneComponent* pCenter = getOwner().getPrimarySceneComponent();
        if ( pCenter == nullptr )
            return false;
        const float3 origin = pCenter->getWorldPosition();
        manager.getTagIndex().findObjectsWithTags( tags, _listTagged );
        for ( const GameObject* pObject : _listTagged )
        {
            const SceneComponent* pOther = pObject->getPrimarySceneComponent();
            const bool            bSkip  = pOther == nullptr || pObject->getObjectID() == getOwner().getObjectID() || pObject->isActiveInHierarchy() == false;
            if ( bSkip )
                continue;
            float3 offset = pOther->getWorldPosition() - origin;
            offset._y     = 0.0f;
            if ( offset.getLength() <= _radius )
                return true;
        }
        return false;
    }

    void BombSiteComponent::advance( GameObjectManager& manager )
    {
        const bool bAttackerTagged = pollPresence( manager, _attackerTags );
        const bool bDefenderTagged = pollPresence( manager, _defenderTags );
        for ( ; _pendingStepCount > 0; --_pendingStepCount )
        {
            advanceStep( bAttackerTagged, bDefenderTagged );
        }
    }

    void BombSiteComponent::advanceStep( bool bAttackerTagged, bool bDefenderTagged )
    {
        if ( _series.isFinished() )
            return;
        if ( _series.getPhase() == RoundSeriesPhase::Intermission )
        {
            if ( _series.advanceTick() != RoundSeriesTick::RoundStarted )
                return;
            _elapsed        = 0.0f;
            _plantProgress  = 0.0f;
            _fuseProgress   = 0.0f;
            _defuseProgress = 0.0f;
            _phase          = BombRoundPhase::Waiting;
            return;
        }

        BombRoundTimes times;
        times._round  = _roundTime.toSecondsFloat32();
        times._plant  = _plantTime.toSecondsFloat32();
        times._fuse   = _fuseTime.toSecondsFloat32();
        times._defuse = _defuseTime.toSecondsFloat32();

        BombRoundState state;
        state._elapsed      = _elapsed;
        state._plant        = _plantProgress;
        state._fuse         = _fuseProgress;
        state._defuse       = _defuseProgress;
        state._phase        = _phase;
        const bool bSwapped = BombSides::isSwapped( _series.getRoundIndex(), _swapAfter );
        state.advance( times, bSwapped ? bDefenderTagged : bAttackerTagged, bSwapped ? bAttackerTagged : bDefenderTagged, StepSeconds{ kTickInterval.toSecondsFloat32() } );
        _elapsed        = state._elapsed;
        _plantProgress  = state._plant;
        _fuseProgress   = state._fuse;
        _defuseProgress = state._defuse;
        _phase          = state._phase;
        if ( state.isOver() == false )
            return;
        _winner = BombSides::toTeam( state.getWinner(), bSwapped );
        if ( _series.reportRoundWinner( _winner ) == RoundSeriesResult::Finished )
            _matchWinner = _series.getWinner();
    }

    void BombSiteComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        // 저장에서 이어 여는 판은 실린 상태를 그대로 쓴다.
        if ( _series.isRunning() || _series.isFinished() )
            return;
        RoundSeriesRules rules;
        rules._winScore          = _roundsToWin;
        rules._intermissionTicks = MathUtil::roundToInt<int32>( _intermission.toSecondsFloat32() / kTickInterval.toSecondsFloat32() );
        if ( _series.initialize( rules ) )
            (void)_series.start( 2 ); // 팀은 둘이라 실패하지 않는다
    }
} // namespace sw
