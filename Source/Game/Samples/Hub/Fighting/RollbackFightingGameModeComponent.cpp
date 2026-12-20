#include "pch.h"

#include "Game/Samples/Hub/Fighting/RollbackFightingGameModeComponent.h"

namespace sw
{
    RollbackFightingGameModeComponent::RollbackFightingGameModeComponent()
        : _rollback{}
    {
    }

    RollbackFightingGameModeComponent::~RollbackFightingGameModeComponent() = default;

    void RollbackFightingGameModeComponent::onEndPlay()
    {
        _rollback.close();
        FightingGameModeComponent::onEndPlay();
    }

    bool RollbackFightingGameModeComponent::startGame()
    {
        return FightingGameModeComponent::startGame() && _rollback.open();
    }

    void RollbackFightingGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        // 판 도중 상대를 잃으면 판을 비김으로 끝낸다 - 남은 사람이 컴퓨터를 상대로 이어 하지 않는다(클라이언트는 1 번이라 키트의 컴퓨터 상대 자리와 맞지 않는다).
        if ( _rollback.releaseLostSession() )
        {
            SW_LOG_INFO_ID( "RollbackFighting.PeerLost", "[Fighting] the other player left or the match diverged - the match ends in a draw" );
            finishMatch( MatchResult::Draw );
            return;
        }
        FightingGameModeComponent::updateMatch( frameTime );
    }

    void RollbackFightingGameModeComponent::advanceStep( bool bAutoPlay )
    {
        if ( _rollback.isActive() == false )
        {
            FightingGameModeComponent::advanceStep( bAutoPlay );
            return;
        }
        const InputFrame input = bAutoPlay ? makeCPUInput( _rollback.getLocalPlayer() ) : consumePlayerInput();
        (void)_rollback.advance( requireMatch(), input ); // 못 낸 걸음은 건너뛴다(상대를 기다리거나 너무 앞섰다)
    }

    void RollbackFightingGameModeComponent::pollMatchEvents( vector<FightingEvent>& outListEvent )
    {
        if ( _rollback.isActive() )
            _rollback.collectConfirmedEvents( outListEvent );
        else
            FightingGameModeComponent::pollMatchEvents( outListEvent );
    }

    optional<int32> RollbackFightingGameModeComponent::findRollbackFrame() const
    {
        return _rollback.isActive() ? optional<int32>( _rollback.getSession().getFrame() ) : nullopt;
    }

    optional<int32> RollbackFightingGameModeComponent::findRollbackPlayer() const
    {
        return _rollback.isActive() ? optional<int32>( _rollback.getLocalPlayer() ) : nullopt;
    }
} // namespace sw
