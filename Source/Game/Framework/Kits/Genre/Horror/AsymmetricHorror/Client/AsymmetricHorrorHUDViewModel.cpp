#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/AsymmetricHorror/Client/AsymmetricHorrorHUDViewModel.h"

namespace sw
{
    void AsymmetricHorrorHUDViewModel::setRemainingGenerators( int32 value )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _remainingGenerators, value );
    }

    void AsymmetricHorrorHUDViewModel::setActivityRatio( float32 ratio )
    {
        (void)SW_SET_VIEW_MODEL_RATIO( _activityRatio, ratio );
    }

    void AsymmetricHorrorHUDViewModel::setHeartbeat( float32 ratio )
    {
        (void)SW_SET_VIEW_MODEL_RATIO( _heartbeat, ratio );
    }

    void AsymmetricHorrorHUDViewModel::setSkillCheckShown( bool bShown )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _skillCheckVisibility, bShown );
    }

    void AsymmetricHorrorHUDViewModel::setWinShown( bool bShown )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _winVisibility, bShown );
    }

    void AsymmetricHorrorHUDViewModel::setDrawShown( bool bShown )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _drawVisibility, bShown );
    }

    void AsymmetricHorrorHUDViewModel::setLoseShown( bool bShown )
    {
        (void)SW_SET_VIEW_MODEL_SHOWN( _loseVisibility, bShown );
    }
} // namespace sw
