#include "pch.h"

#include "Game/Samples/Hub/Shooter3D/ShooterHUDViewModel.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    void ShooterHUDViewModel::setHealth( float32 health, float32 ratio )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _health, MathUtil::roundToIntClamped<int32>( MathUtil::ceil( MathUtil::max( 0.0f, health ) ) ) );
        (void)SW_SET_VIEW_MODEL_RATIO( _healthRatio, ratio );
    }

    void ShooterHUDViewModel::setAmmo( int32 magazineAmmo, int32 reserveAmmo )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _magazineAmmo, magazineAmmo );
        (void)SW_SET_VIEW_MODEL_FIELD( _reserveAmmo, reserveAmmo );
    }

    void ShooterHUDViewModel::setWeaponName( string_view weaponName )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _weaponName, weaponName );
    }

    void ShooterHUDViewModel::setAimDistance( float32 distance )
    {
        const bool bMeasured = distance > 0.0f;
        (void)SW_SET_VIEW_MODEL_FIELD( _aimDistance, bMeasured ? MathUtil::roundToIntClamped<int32>( MathUtil::floor( distance ) ) : 0 );
        (void)SW_SET_VIEW_MODEL_SHOWN( _aimDistanceVisibility, bMeasured );
    }

    void ShooterHUDViewModel::setCrosshairShown( bool bShown )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _crosshairVisibility, bShown );
    }

    void ShooterHUDViewModel::setHitMarkerShown( bool bShown )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _hitMarkerVisibility, bShown );
    }

    void ShooterHUDViewModel::setHeadMarkerShown( bool bShown )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _headMarkerVisibility, bShown );
    }

    void ShooterHUDViewModel::setKillMarkerShown( bool bShown )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _killMarkerVisibility, bShown );
    }

    void ShooterHUDViewModel::setInvasionWarningShown( bool bShown )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _invasionWarningVisibility, bShown );
    }
} // namespace sw
