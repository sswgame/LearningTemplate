#include "pch.h"

#include "Game/Samples/Hub/StarSkirmish/LockstepSkirmishGameModeComponent.h"

namespace sw
{
    LockstepSkirmishGameModeComponent::LockstepSkirmishGameModeComponent( GameObject& owner )
        : SkirmishGameModeComponent{ owner }
        , _lockstep{}
        , _bAutoPlayRefusalReported{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    LockstepSkirmishGameModeComponent::~LockstepSkirmishGameModeComponent() = default;

    void LockstepSkirmishGameModeComponent::onEndPlay()
    {
        _lockstep.close();
        SkirmishGameModeComponent::onEndPlay();
    }

    optional<uint8> LockstepSkirmishGameModeComponent::openPlayers()
    {
        if ( _lockstep.open() == false )
            return nullopt; // 까닭은 락스텝이 남겼다
        if ( _lockstep.isActive() && getMap()._listPlayerStart.size() != static_cast<size_t>( SkirmishLockstepSession::kPlayerCount ) )
        {
            SW_LOG_ERROR_ID( "LockstepSkirmish.MapPlayerCount", "[Skirmish] a network match needs a map with %# player starts, this map has %#", SkirmishLockstepSession::kPlayerCount, getMap()._listPlayerStart.size() );
            return nullopt;
        }
        if ( _lockstep.isActive() )
            return static_cast<uint8>( SkirmishMatch::kHumanPlayer0 | SkirmishMatch::kHumanPlayer1 );
        return SkirmishGameModeComponent::openPlayers();
    }

    void LockstepSkirmishGameModeComponent::applyAutoPlay( bool bAutoPlay )
    {
        if ( _lockstep.isActive() == false )
        {
            SkirmishGameModeComponent::applyAutoPlay( bAutoPlay );
            return;
        }
        const bool bChanged = bAutoPlay == getMutableMatch().hasHumanPlayer();
        if ( bChanged && _bAutoPlayRefusalReported == SW_FALSE )
        {
            SW_LOG_ERROR_ID( "LockstepSkirmish.AutoPlayChangeRefused", "[Skirmish] 2 인 대전은 판을 열 때의 사람 자리를 지킨다 - 두 프로세스 모두 실행할 때 자동 플레이 변수를 정한다" );
            _bAutoPlayRefusalReported = SW_TRUE;
        }
    }

    void LockstepSkirmishGameModeComponent::stepMatch( GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        if ( _lockstep.releaseLostSession() )
            SW_LOG_INFO_ID( "LockstepSkirmish.PeerLost", "[Skirmish] the other player left the match - it goes on here without the other player" );
        if ( _lockstep.isActive() )
            (void)_lockstep.advance( deltaTime, getWorld().getSettings()._fixedStep, getMutableMatch() ); // 두 프로세스가 같은 걸음으로 돈다 - 속도 · 일시정지는 쓰지 않는다
        else
            SkirmishGameModeComponent::stepMatch( frameTime );
    }

    int32 LockstepSkirmishGameModeComponent::submitCommand( RTSCommand&& command )
    {
        if ( _lockstep.isActive() == false )
            return SkirmishGameModeComponent::submitCommand( std::move( command ) );
        return isMatchInProgress() && _lockstep.queueCommand( std::move( command ) ) ? -1 : 0; // 열리기 전 · 끝난 판은 바탕처럼 받지 않는다
    }

    bool LockstepSkirmishGameModeComponent::submitTimeInput( GameSpeedCommand command )
    {
        if ( _lockstep.isActive() == false )
            return SkirmishGameModeComponent::submitTimeInput( command );
        SW_LOG_INFO_ID( "LockstepSkirmish.TimingInNetMatch", "[Skirmish] speed and pause are off in a network match - both players run the same steps" );
        return false;
    }
} // namespace sw
