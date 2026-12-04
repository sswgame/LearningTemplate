#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/MechArena/Client/MechArenaHUDViewModel.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    MechArenaHUDViewModel::MechArenaHUDViewModel()
        : UIViewModel{}
    {
    }

    MechArenaHUDViewModel::~MechArenaHUDViewModel() = default;

    const TypeInfo* MechArenaHUDViewModel::getTypeInfo() const
    {
        return StaticType();
    }

    void MechArenaHUDViewModel::setPilot( float32 healthRatio, float32 boostRatio, int32 ammo )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _healthRatio, MathUtil::clamp( healthRatio, 0.0f, 1.0f ) );
        (void)SW_SET_VIEW_MODEL_FIELD( _boostRatio, MathUtil::clamp( boostRatio, 0.0f, 1.0f ) );
        (void)SW_SET_VIEW_MODEL_FIELD( _ammo, ammo );
    }

    void MechArenaHUDViewModel::setTeamGauge( int32 playerGauge, int32 enemyGauge )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _playerGauge, playerGauge );
        (void)SW_SET_VIEW_MODEL_FIELD( _enemyGauge, enemyGauge );
    }

    void MechArenaHUDViewModel::setHints( bool bOverheated, bool bDestroyed )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _overheatVisibility, toHUDVisibility( bOverheated ) );
        (void)SW_SET_VIEW_MODEL_FIELD( _destroyedVisibility, toHUDVisibility( bDestroyed ) );
    }

    void MechArenaHUDViewModel::setResult( MatchResult result )
    {
        // 비김은 따로 글이 없어 진 글을 보인다(이기지 못한 끝).
        (void)SW_SET_VIEW_MODEL_FIELD( _winVisibility, toHUDVisibility( result == MatchResult::Win ) );
        (void)SW_SET_VIEW_MODEL_FIELD( _loseVisibility, toHUDVisibility( result != MatchResult::Ongoing && result != MatchResult::Win ) );
    }
} // namespace sw
