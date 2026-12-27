#include "pch.h"

#include "Game/Samples/Hub/HarborRunner/HarborRunnerHUDViewModel.h"

namespace sw
{
    void HarborRunnerHUDViewModel::setMission( string_view objective, int32 timeLeft, int32 wantedLevel, int32 retriesLeft )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _objective, objective );
        (void)SW_SET_VIEW_MODEL_FIELD( _timeLeft, timeLeft );
        (void)SW_SET_VIEW_MODEL_FIELD( _wantedLevel, wantedLevel );
        (void)SW_SET_VIEW_MODEL_FIELD( _retriesLeft, retriesLeft );
    }

    void HarborRunnerHUDViewModel::setWarnings( bool bTooClose, bool bTooFar, bool bRetrying )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _tooCloseVisibility, bTooClose );
        (void)SW_SET_VIEW_MODEL_SHOWN( _tooFarVisibility, bTooFar );
        (void)SW_SET_VIEW_MODEL_SHOWN( _retryVisibility, bRetrying );
    }

    void HarborRunnerHUDViewModel::setResult( MatchResult result )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _winVisibility, result == MatchResult::Win );
        (void)SW_SET_VIEW_MODEL_SHOWN( _loseVisibility, isEndedWithoutWin( result ) );
    }
} // namespace sw
