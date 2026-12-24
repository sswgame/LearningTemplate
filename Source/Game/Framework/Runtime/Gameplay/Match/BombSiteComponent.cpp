#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Match/BombSiteComponent.h"

#include "Core/Math/Math.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/ComponentFrameSystem.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Gameplay/Match/TagProximity.h"

namespace sw
{
    class BombSiteSystem final : public ComponentFrameSystem<BombSiteSystem, BombSiteComponent, &BombSiteComponent::advancePending>
    {
    public:
        /** @brief 매니저의 프레임 시스템 키입니다. */
        static constexpr const utf8* kFrameSystemKey = "BombSiteSystem";
    };
} // namespace sw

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
    }

    void BombSiteComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        (void)BombSiteSystem::getOrCreate( manager );
    }

    void BombSiteComponent::onUnregister( GameObjectManager& manager )
    {
        Component::onUnregister( manager );
        BombSiteSystem::releaseIfUnused( manager );
    }

    bool BombSiteComponent::pollPresence( const GameObjectManager& manager, const TagContainer& tags )
    {
        TagProximity::collectWithin( manager, tags, getOwner(), _radius, _listTagged );
        return _listTagged.empty() == false;
    }

    void BombSiteComponent::advancePending( GameObjectManager& manager )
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
        RoundSeriesRules rules;
        rules._winScore          = _roundsToWin;
        rules._intermissionTicks = MathUtil::roundToInt<int32>( _intermission.toSecondsFloat32() / kTickInterval.toSecondsFloat32() );
        // 저장에서 이어 여는 판은 실린 상태를 두고 설정만 다시 붙인다(설정은 실리지 않는다).
        if ( _series.isRunning() || _series.isFinished() )
            (void)_series.applySettings( rules ); // 범위 밖이면 함수가 오류를 남긴다
        else if ( _series.initialize( rules ) )
            (void)_series.start( 2 ); // 팀은 둘이라 실패하지 않는다
    }
} // namespace sw
