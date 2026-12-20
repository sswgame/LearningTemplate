#include "pch.h"

#include "Game/Framework/Runtime/Base/Flow/GameSpeedControl.h"

#include "Core/Math/MathUtil.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    GameSpeedControl::GameSpeedControl()
        : _range{}
        , _bPaused{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    bool GameSpeedControl::initialize( const GameSpeedRange& range )
    {
        if ( range.isValid() == false )
        {
            SW_LOG_ERROR_ID( "GameSpeedControl.RangeInvalid", "[Speed] refused time scale range %#..%# step %# (needs 0 < min <= 1 <= max and step > 1)", range._minTimeScale, range._maxTimeScale,
                             range._stepFactor );
            return false;
        }
        _range = range;
        if ( _range.contains( _timeScale ) == false )
            _timeScale = 1.0f;
        return true;
    }

    void GameSpeedControl::applyCommand( GameSpeedCommand command )
    {
        if ( command == GameSpeedCommand::TogglePause )
        {
            _bPaused = _bPaused == SW_TRUE ? SW_FALSE : SW_TRUE;
            SW_LOG_INFO_ID( "GameSpeedControl.PauseToggled", "[Speed] %#", _bPaused == SW_TRUE ? "paused" : "running" );
            return;
        }
        if ( _range.isValid() == false )
            return;
        const bool bFaster = command == GameSpeedCommand::Faster;
        _timeScale         = MathUtil::clamp( bFaster ? _timeScale * _range._stepFactor : _timeScale / _range._stepFactor, _range._minTimeScale, _range._maxTimeScale );
        SW_LOG_INFO_ID( "GameSpeedControl.SpeedX", "[Speed] speed x%#", _timeScale );
    }

    bool GameSpeedControl::submitCommand( bool bAccepting, GameSpeedCommand command )
    {
        if ( bAccepting == false )
            return false;
        applyCommand( command );
        return true;
    }

    bool GameSpeedControl::setTimeScale( float32 timeScale )
    {
        if ( _range.contains( timeScale ) == false )
        {
            SW_LOG_ERROR_ID( "GameSpeedControl.TimeScaleRefused", "[Speed] refused time scale %# (needs %#..%#)", timeScale, _range._minTimeScale, _range._maxTimeScale );
            return false;
        }
        _timeScale = timeScale;
        return true;
    }

    bool GameSpeedControl::restore( float32 timeScale, bool bPaused )
    {
        if ( setTimeScale( timeScale ) == false )
            return false;
        _bPaused = bPaused ? SW_TRUE : SW_FALSE;
        return true;
    }

    void GameSpeedControl::validateRead( ValidationContext& context ) const
    {
        const bool bOutsideRange = _range.isValid() && _range.contains( _timeScale ) == false;
        if ( ( 0.0f < _timeScale ) == false || bOutsideRange ) // `setTimeScale` 과 같은 범위 — NaN 도 걸린다
            context.addError( "game speed time scale is not positive or is outside its range" );
    }
} // namespace sw
