#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/RuinTrial/Component/RuinTrialGameModeComponent.h"

#include "Core/Log/Logger.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/RuinTrial/RuinTrialCatalog.h"

namespace sw
{
    namespace
    {
        constexpr StateFormatDesc kRuinTrialStateFormat{ "RUTR" };

    } // namespace

    RuinTrialGameModeComponent::RuinTrialGameModeComponent( GameObject& owner )
        : PreparedMatchGameModeComponent{ owner }
        , _pCatalog{}
        , _encounter{}
        , _command{}
        , _bMonochrome{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    RuinTrialGameModeComponent::~RuinTrialGameModeComponent() = default;

    bool RuinTrialGameModeComponent::startGame()
    {
        _encounter = RuinTrialEncounter{};
        _command   = RuinTrialCommand{};
        return followBoundCatalog( _pCatalog );
    }

    void RuinTrialGameModeComponent::cycleGear()
    {
        if ( isPreparing() == false )
            return;
        _gear = ( _gear + 1 ) % static_cast<int32>( _pCatalog->getGear().size() );
        getSoundQueue().queueEvent( _chooseSound );
    }

    bool RuinTrialGameModeComponent::startEncounter()
    {
        if ( _encounter.start( *_pCatalog, _gear, getSeed() ) == false )
        {
            SW_LOG_ERROR_ID( "RuinTrial.TrialRefused", "[RuinTrial] 장비 %# 로 시련을 열지 못했다(데이터 확인)", _gear );
            return false;
        }
        _command = RuinTrialCommand{};
        return true;
    }

    void RuinTrialGameModeComponent::updateEncounter( GameSeconds frameTime )
    {
        const float32 bossHealth   = _encounter.getBossHealth().getHealth();
        const float32 playerHealth = _encounter.getPlayerHealth().getHealth();
        _encounter.setPacified( isBotHeld() ); // 개발 명령 `gamemode.holdbots` — 적과 거인을 세워 둔다
        _encounter.update( frameTime, isAutoPlayOn() ? _encounter.makeBotCommand() : _command );
        // 누름은 한 걸음에만 쓴다(이동 · 가드 유지는 다음 입력까지 유지)
        const float2 move    = _command._move;
        const bool   bHeld   = _command._bGuardHeld;
        _command             = RuinTrialCommand{};
        _command._move       = move;
        _command._bGuardHeld = bHeld;

        if ( _encounter.getBossHealth().getHealth() < bossHealth )
            getSoundQueue().queueEvent( _hitSound );
        if ( _encounter.getPlayerHealth().getHealth() < playerHealth )
            getSoundQueue().queueEvent( _hurtSound );
        const RuinTrialPhase phase = _encounter.getPhase();
        if ( phase == RuinTrialPhase::Explore ) // 걸음 밖에서(개발 명령 · 바깥 피해) 끝난 판도 여기서 끝낸다. 끝난 판은 이 함수가 다시 돌지 않는다
            return;
        SW_LOG_INFO_ID( "RuinTrial.Result", "[RuinTrial] 단계 %# · 재 %# · 죽음 %#", static_cast<int32>( phase ), _encounter.getAsh(), _encounter.getStats()._deaths );
        finishMatch( phase == RuinTrialPhase::Cleared ? MatchResult::Win : MatchResult::Lose );
    }

    void RuinTrialGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( kRuinTrialStateFormat );
        if ( io.isOk() == false )
            return;
        io.reflected( _encounter );
        io.end();
        const bool bLoaded = io.isReading() && io.isOk();
        if ( bLoaded == false )
            return;
        const bool bGear    = _gear < static_cast<int32>( _pCatalog->getGear().size() );
        const bool bUnbound = isEncounterOpen() && _encounter.bind( *_pCatalog ) == false;
        if ( bGear == false || bUnbound )
        {
            SW_LOG_ERROR_ID( "RuinTrial.StateRejected", "[RuinTrial] 저장한 판이 지금 데이터와 맞지 않아 버린다" );
            io.fail();
        }
    }
} // namespace sw
