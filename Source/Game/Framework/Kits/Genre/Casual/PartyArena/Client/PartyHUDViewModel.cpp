#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/PartyArena/Client/PartyHUDViewModel.h"

namespace sw
{
    PartyHUDViewModel::PartyHUDViewModel()
        : UIViewModel{}
    {
    }

    PartyHUDViewModel::~PartyHUDViewModel() = default;

    const TypeInfo* PartyHUDViewModel::getTypeInfo() const
    {
        return StaticType();
    }

    void PartyHUDViewModel::setRound( int32 round )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _round, round );
    }

    void PartyHUDViewModel::setTimeLeft( int32 timeLeft )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _timeLeft, timeLeft );
    }

    void PartyHUDViewModel::setRoundScore( int32 roundScore )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _roundScore, roundScore );
    }

    void PartyHUDViewModel::setTotal( int32 total )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _total, total );
    }

    void PartyHUDViewModel::setWinScore( int32 winScore )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _winScore, winScore );
    }

    void PartyHUDViewModel::setCombo( int32 combo )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _combo, combo );
    }

    void PartyHUDViewModel::setResult( MatchResult result )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _wonVisibility, toHUDVisibility( result == MatchResult::Win ) );
        (void)SW_SET_VIEW_MODEL_FIELD( _lostVisibility, toHUDVisibility( result == MatchResult::Lose ) );
    }
} // namespace sw
