#include "pch.h"

#include "Game/Samples/Hub/Shooter3D/ShooterHUDViewModel.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    void ShooterHUDViewModel::setAimDistance( float32 distance )
    {
        const bool bMeasured = distance > 0.0f;
        (void)set( _aimDistance, bMeasured ? MathUtil::roundToIntClamped<int32>( MathUtil::floor( distance ) ) : 0 );
        (void)setShown( _aimDistanceVisibility, bMeasured );
    }
} // namespace sw
