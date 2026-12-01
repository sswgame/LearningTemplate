#include "pch.h"

#include "Engine/Automation/Scenario/ScenarioPlayback.h"

#include "Core/Log/Logger.h"

#include "Engine/Foundation/EngineSubsystems.h"

namespace sw
{
    bool ScenarioPlayback::play( const AssetID& scenarioPath, const ScenarioPlayOptions& options )
    {
        if ( options._loopMode == LoopMode::PingPong )
        {
            SW_LOG_ERROR_ID( "ScenarioPlayback.PingPongUnsupported", "[Scenario] cannot play '%#' - _loopMode PingPong is not supported (a scenario cannot run backwards)", scenarioPath.c_str() );
            return false;
        }
        IScenarioPlayer* const pPlayer = engine::findSubsystem<IScenarioPlayer>();
        if ( pPlayer == nullptr )
        {
            SW_LOG_WARNING_ID( "ScenarioPlayback.CannotPlayHostNo", "[Scenario] cannot play '%#' - this host has no scenario player (dedicated server or automation left out)", scenarioPath.c_str() );
            return false;
        }
        return pPlayer->play( scenarioPath, options );
    }

    void ScenarioPlayback::stop()
    {
        if ( IScenarioPlayer* const pPlayer = engine::findSubsystem<IScenarioPlayer>() )
            pPlayer->stopPlayback();
    }

    bool ScenarioPlayback::isPlaying()
    {
        const IScenarioPlayer* const pPlayer = engine::findSubsystem<IScenarioPlayer>();
        return pPlayer != nullptr && pPlayer->isPlaying();
    }
} // namespace sw
