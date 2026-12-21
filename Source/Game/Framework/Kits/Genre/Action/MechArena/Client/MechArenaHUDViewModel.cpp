#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/MechArena/Client/MechArenaHUDViewModel.h"

namespace sw
{
    void MechArenaHUDViewModel::setPilot( float32 healthRatio, float32 boostRatio, int32 ammo )
    {
        (void)SW_SET_VIEW_MODEL_RATIO( _healthRatio, healthRatio );
        (void)SW_SET_VIEW_MODEL_RATIO( _boostRatio, boostRatio );
        (void)SW_SET_VIEW_MODEL_FIELD( _ammo, ammo );
    }

    void MechArenaHUDViewModel::setTeamGauge( int32 playerGauge, int32 enemyGauge )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _playerGauge, playerGauge );
        (void)SW_SET_VIEW_MODEL_FIELD( _enemyGauge, enemyGauge );
    }

    void MechArenaHUDViewModel::setHints( bool bOverheated, bool bDestroyed )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _overheatVisibility, bOverheated );
        (void)SW_SET_VIEW_MODEL_SHOWN( _destroyedVisibility, bDestroyed );
    }

    void MechArenaHUDViewModel::setResult( MatchResult result )
    {
        // 비김은 따로 글이 없어 진 글을 보인다(이기지 못한 끝).
        (void)SW_SET_VIEW_MODEL_SHOWN( _winVisibility, result == MatchResult::Win );
        (void)SW_SET_VIEW_MODEL_SHOWN( _loseVisibility, result != MatchResult::Ongoing && result != MatchResult::Win );
    }
} // namespace sw
