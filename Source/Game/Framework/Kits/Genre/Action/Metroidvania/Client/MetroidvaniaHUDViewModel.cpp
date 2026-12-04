#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/Client/MetroidvaniaHUDViewModel.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    MetroidvaniaHUDViewModel::MetroidvaniaHUDViewModel()
        : UIViewModel{}
    {
    }

    MetroidvaniaHUDViewModel::~MetroidvaniaHUDViewModel() = default;

    const TypeInfo* MetroidvaniaHUDViewModel::getTypeInfo() const
    {
        return StaticType();
    }

    void MetroidvaniaHUDViewModel::setVitals( float32 healthRatio, float32 staminaRatio, int32 flaskCount )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _healthRatio, MathUtil::clamp( healthRatio, 0.0f, 1.0f ) );
        (void)SW_SET_VIEW_MODEL_FIELD( _staminaRatio, MathUtil::clamp( staminaRatio, 0.0f, 1.0f ) );
        (void)SW_SET_VIEW_MODEL_FIELD( _flaskCount, flaskCount );
    }

    void MetroidvaniaHUDViewModel::setProgress( int32 currency, float32 completionPercent )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _currency, currency );
        (void)SW_SET_VIEW_MODEL_FIELD( _completion, static_cast<int32>( completionPercent ) );
    }

    void MetroidvaniaHUDViewModel::setHints( bool bDead )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _deadVisibility, toHUDVisibility( bDead ) );
    }

    void MetroidvaniaHUDViewModel::setResult( MatchResult result )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _winVisibility, toHUDVisibility( result == MatchResult::Win ) );
    }
} // namespace sw
