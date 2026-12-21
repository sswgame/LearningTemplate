#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/Rhythm/Client/RhythmHUDViewModel.h"

namespace sw
{
    void RhythmHUDViewModel::setScore( int32 score )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _score, score );
    }

    void RhythmHUDViewModel::setCombo( int32 combo )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _combo, combo );
    }

    void RhythmHUDViewModel::setAccuracy( int32 accuracy )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _accuracy, accuracy );
    }

    void RhythmHUDViewModel::setLifeRatio( float32 lifeRatio )
    {
        (void)SW_SET_VIEW_MODEL_RATIO( _lifeRatio, lifeRatio );
    }

    void RhythmHUDViewModel::setClearedShown( bool bShown )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _clearedVisibility, bShown );
    }

    void RhythmHUDViewModel::setFailedShown( bool bShown )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _failedVisibility, bShown );
    }
} // namespace sw
