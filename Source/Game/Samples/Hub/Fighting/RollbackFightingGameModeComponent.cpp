#include "pch.h"

#include "Game/Samples/Hub/Fighting/RollbackFightingGameModeComponent.h"

#include "Core/Base/Constants.h"

namespace sw
{
    RollbackFightingGameModeComponent::RollbackFightingGameModeComponent( GameObject& owner )
        : FightingGameModeComponent{ owner }
        , _pendingChoice{ constant::InvalidIndex::kInt32 }
        , _pendingTurn{ constant::InvalidIndex::kInt32 }
        , _rollback{}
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
        if ( FightingGameModeComponent::startGame() == false || _rollback.open() == false )
            return false;
        _pendingChoice = constant::InvalidIndex::kInt32;
        _pendingTurn   = constant::InvalidIndex::kInt32;
        return true;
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
        uint8 localByte = 0;
        if ( getSetup().isActive() )
            localByte = makeDraftInput( bAutoPlay );
        else
            localByte = FightingMatch::encodeInput( bAutoPlay ? makeBotInput( _rollback.getLocalPlayer() ) : consumePlayerInput() );
        (void)_rollback.advance( requireMatch(), getMutableSetup(), getStepSeconds(), localByte ); // 못 낸 걸음은 건너뛴다(상대를 기다리거나 너무 앞섰다)
    }

    bool RollbackFightingGameModeComponent::submitPlayerDraft( const hashed_string& choice )
    {
        if ( _rollback.isActive() == false )
            return FightingGameModeComponent::submitPlayerDraft( choice );
        const FightingMatchSetup& setup = getSetup();
        if ( setup.isAvailable( _rollback.getLocalPlayer(), choice ) == false )
            return false;
        const vector<hashed_string>& listChoice = setup.getChoices();
        for ( int32 index = 0; index < static_cast<int32>( listChoice.size() ); ++index )
        {
            if ( listChoice[static_cast<size_t>( index )] != choice )
                continue;
            _pendingChoice = index;
            _pendingTurn   = setup.computeTurnKey();
            return true;
        }
        return false;
    }

    uint8 RollbackFightingGameModeComponent::makeDraftInput( bool bAutoPlay )
    {
        const FightingMatchSetup& setup    = getSetup();
        const optional<int32>     turnTeam = setup.findTurnTeam();
        if ( turnTeam.has_value() == false || *turnTeam != _rollback.getLocalPlayer() )
            return FightingRollbackSession::makeDraftByte( constant::InvalidIndex::kInt32 );
        const int32 turnKey = setup.computeTurnKey();
        if ( bAutoPlay && _pendingTurn != turnKey )
        {
            for ( const hashed_string& choice : setup.getChoices() )
            {
                if ( submitPlayerDraft( choice ) )
                    break;
            }
        }
        // 차례가 넘어갈 때까지 계속 싣는다 — 한 번만 실으면 멈춘 프레임에 먼저 실린 값에 가려진다.
        return FightingRollbackSession::makeDraftByte( _pendingTurn == turnKey ? _pendingChoice : constant::InvalidIndex::kInt32 );
    }

    void RollbackFightingGameModeComponent::pollMatchEvents( vector<FightingEvent>& outListEvent )
    {
        if ( _rollback.isActive() )
            _rollback.collectConfirmedEvents( outListEvent );
        else
            FightingGameModeComponent::pollMatchEvents( outListEvent );
    }
} // namespace sw
