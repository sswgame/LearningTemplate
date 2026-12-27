#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/ClassicJRPG/Client/JRPGBattleHUDViewModel.h"

namespace sw
{
    void JRPGBattleHUDViewModel::setPhase( JRPGGamePhase phase, MatchResult result )
    {
        const bool bOngoing = result == MatchResult::Ongoing;
        (void)SW_SET_VIEW_MODEL_SHOWN( _exploreVisibility, bOngoing && phase == JRPGGamePhase::Explore );
        (void)SW_SET_VIEW_MODEL_SHOWN( _battleVisibility, bOngoing && phase == JRPGGamePhase::Battle );
        (void)SW_SET_VIEW_MODEL_SHOWN( _timingVisibility, bOngoing && phase == JRPGGamePhase::Timing );
        (void)SW_SET_VIEW_MODEL_SHOWN( _worldMapVisibility, bOngoing && phase == JRPGGamePhase::WorldMap );
        (void)SW_SET_VIEW_MODEL_SHOWN( _victoryVisibility, result == MatchResult::Win );
        (void)SW_SET_VIEW_MODEL_SHOWN( _defeatVisibility, result == MatchResult::Lose );
    }

    void JRPGBattleHUDViewModel::setMember( string_view name, int32 hp, int32 maxHP, int32 mp )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _memberName, name );
        (void)SW_SET_VIEW_MODEL_FIELD( _memberHP, hp );
        (void)SW_SET_VIEW_MODEL_FIELD( _memberMaxHP, maxHP );
        (void)SW_SET_VIEW_MODEL_FIELD( _memberMP, mp );
    }

    void JRPGBattleHUDViewModel::setTarget( string_view name, int32 hp )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _targetName, name );
        (void)SW_SET_VIEW_MODEL_FIELD( _targetHP, hp );
    }

    void JRPGBattleHUDViewModel::setGold( int32 gold )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _gold, gold );
    }

    void JRPGBattleHUDViewModel::setTiming( float32 ratio, bool bBlock )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _timingRatio, ratio );
        (void)SW_SET_VIEW_MODEL_SHOWN( _swingVisibility, bBlock == false );
        (void)SW_SET_VIEW_MODEL_SHOWN( _blockVisibility, bBlock );
    }

    void JRPGBattleHUDViewModel::setLeaderAttack( int32 attack )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _leaderAttack, attack );
    }

    void JRPGBattleHUDViewModel::setRestShown( bool bShown )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _restVisibility, bShown );
    }

    void JRPGBattleHUDViewModel::setMessage( string_view message )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _message, message );
    }

    void JRPGBattleHUDViewModel::setPlace( string_view placeName, string_view destinationName, bool bGateShown )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _placeName, placeName );
        (void)SW_SET_VIEW_MODEL_FIELD( _destinationName, destinationName );
        (void)SW_SET_VIEW_MODEL_SHOWN( _gateVisibility, bGateShown );
    }
} // namespace sw
