#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/Fighting/Client/FightingHUDViewModel.h"

#include "Core/Math/MathUtil.h"

#include "Game/Framework/Kits/Genre/Action/Fighting/Component/FightingGameModeComponent.h"

namespace sw
{
    void FightingHUDViewModel::setHealth( float32 playerRatio, float32 opponentRatio )
    {
        (void)SW_SET_VIEW_MODEL_RATIO( _playerHealthRatio, playerRatio );
        (void)SW_SET_VIEW_MODEL_RATIO( _opponentHealthRatio, opponentRatio );
    }

    void FightingHUDViewModel::setRounds( int32 playerRounds, int32 opponentRounds )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _playerRounds, playerRounds );
        (void)SW_SET_VIEW_MODEL_FIELD( _opponentRounds, opponentRounds );
    }

    void FightingHUDViewModel::setSecondsRemaining( float32 seconds )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _secondsRemaining, MathUtil::roundToIntClamped<int32>( MathUtil::ceil( seconds ) ) );
    }

    void FightingHUDViewModel::setDraftText( const string& text )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _draftText, text );
    }

    void FightingHUDViewModel::setTraining( bool bTraining )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _trainingVisibility, bTraining );
    }

    void FightingHUDViewModel::setMatchWinner( int32 winner )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _winVisibility, winner == FightingGameModeComponent::kPlayer );
        (void)SW_SET_VIEW_MODEL_SHOWN( _loseVisibility, winner == FightingGameModeComponent::kOpponent );
        (void)SW_SET_VIEW_MODEL_SHOWN( _drawVisibility, winner == FightingMatch::kDraw );
    }
} // namespace sw
