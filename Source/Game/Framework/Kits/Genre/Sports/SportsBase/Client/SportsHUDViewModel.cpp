#include "pch.h"

#include "Game/Framework/Kits/Genre/Sports/SportsBase/Client/SportsHUDViewModel.h"

#include "Game/Framework/Kits/Genre/Sports/SportsBase/Component/SportsGameModeComponent.h"

namespace sw
{
    void SportsHUDViewModel::updateBoard( const SportsGameModeComponent& director )
    {
        const SportsBoard board = director.computeBoard();
        set( _homeName, director.getTeam( SportsSide::kHome )._name );
        set( _awayName, director.getTeam( SportsSide::kAway )._name );
        set( _homeScore, board._arrScore[SportsSide::kHome] );
        set( _awayScore, board._arrScore[SportsSide::kAway] );
        setCeil( _timeLeft, board._remaining );
        set( _period, board._period + 1 );
        setShown( _overtimeVisibility, board._bOvertime == SW_TRUE );
    }
} // namespace sw
