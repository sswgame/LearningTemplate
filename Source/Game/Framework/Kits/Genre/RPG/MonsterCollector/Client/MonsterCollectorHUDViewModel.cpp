#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/MonsterCollector/Client/MonsterCollectorHUDViewModel.h"

namespace sw
{
    void MonsterCollectorHUDViewModel::setPhase( MonsterCollectorPhase phase, MatchResult result, bool bAwaitingSwitch )
    {
        const bool bOngoing = result == MatchResult::Ongoing;
        const bool bBattle  = bOngoing && phase == MonsterCollectorPhase::Battle;
        (void)SW_SET_VIEW_MODEL_SHOWN( _exploreVisibility, bOngoing && phase == MonsterCollectorPhase::Explore );
        (void)SW_SET_VIEW_MODEL_SHOWN( _battleVisibility, bBattle );
        (void)SW_SET_VIEW_MODEL_SHOWN( _commandVisibility, bBattle && bAwaitingSwitch == false );
        (void)SW_SET_VIEW_MODEL_SHOWN( _switchVisibility, bBattle && bAwaitingSwitch );
        (void)SW_SET_VIEW_MODEL_SHOWN( _victoryVisibility, result == MatchResult::Win );
        (void)SW_SET_VIEW_MODEL_SHOWN( _defeatVisibility, result == MatchResult::Lose );
    }

    void MonsterCollectorHUDViewModel::setLead( string_view name, int32 level, int32 hp, int32 maxHP )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _leadName, name );
        (void)SW_SET_VIEW_MODEL_FIELD( _leadLevel, level );
        (void)SW_SET_VIEW_MODEL_FIELD( _leadHP, hp );
        (void)SW_SET_VIEW_MODEL_FIELD( _leadMaxHP, maxHP );
    }

    void MonsterCollectorHUDViewModel::setFoe( string_view name, int32 level, int32 hp )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _foeName, name );
        (void)SW_SET_VIEW_MODEL_FIELD( _foeLevel, level );
        (void)SW_SET_VIEW_MODEL_FIELD( _foeHP, hp );
    }

    void MonsterCollectorHUDViewModel::setMoveName( string_view name )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _moveName, name );
    }

    void MonsterCollectorHUDViewModel::setCapture( int32 remainingBallCount, int32 captureCount, int32 captureGoal )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _remainingBallCount, remainingBallCount );
        (void)SW_SET_VIEW_MODEL_FIELD( _captureCount, captureCount );
        (void)SW_SET_VIEW_MODEL_FIELD( _captureGoal, captureGoal );
    }

    void MonsterCollectorHUDViewModel::setRestShown( bool bShown )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _restVisibility, bShown );
    }

    void MonsterCollectorHUDViewModel::setDex( int32 seenCount, int32 caughtCount )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _dexSeenCount, seenCount );
        (void)SW_SET_VIEW_MODEL_FIELD( _dexCaughtCount, caughtCount );
    }

    void MonsterCollectorHUDViewModel::setTradeShown( bool bShown )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _tradeVisibility, bShown );
    }
} // namespace sw
