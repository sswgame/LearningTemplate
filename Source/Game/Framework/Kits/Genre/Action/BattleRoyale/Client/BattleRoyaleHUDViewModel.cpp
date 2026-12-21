#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/BattleRoyale/Client/BattleRoyaleHUDViewModel.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    void BattleRoyaleHUDViewModel::setHealth( float32 ratio )
    {
        (void)SW_SET_VIEW_MODEL_RATIO( _healthRatio, ratio );
    }

    void BattleRoyaleHUDViewModel::setWeapon( string_view name, int32 magazine, int32 spareAmmo )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _weaponName, name );
        (void)SW_SET_VIEW_MODEL_FIELD( _magazine, magazine );
        (void)SW_SET_VIEW_MODEL_FIELD( _spareAmmo, spareAmmo );
    }

    void BattleRoyaleHUDViewModel::setRemaining( int32 remaining )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _remaining, remaining );
    }

    void BattleRoyaleHUDViewModel::setZoneSeconds( float32 seconds )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _zoneSeconds, MathUtil::roundToIntClamped<int32>( MathUtil::ceil( seconds ) ) );
    }

    void BattleRoyaleHUDViewModel::setHints( bool bDropHint, bool bDowned )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _dropHintVisibility, bDropHint );
        (void)SW_SET_VIEW_MODEL_SHOWN( _downedVisibility, bDowned );
    }

    void BattleRoyaleHUDViewModel::setResult( MatchResult result )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _winVisibility, result == MatchResult::Win );
        (void)SW_SET_VIEW_MODEL_SHOWN( _loseVisibility, result != MatchResult::Ongoing && result != MatchResult::Win );
    }
} // namespace sw
