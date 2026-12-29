#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/RuinTrial/Component/RuinTrialGameModeComponent.h"

#include "Core/Base/Constants.h"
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
        struct RuinTrialGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "RUTR" };

            template <typename T>
            static optional<T> when( bool bCondition, T value )
            {
                return bCondition ? optional<T>{ value } : nullopt;
            }
        };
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

    void RuinTrialGameModeComponent::placeByBoss( int32 bBehind )
    {
        if ( isEncounterOpen() )
            _encounter.placeByBoss( bBehind != 0 );
    }

    void RuinTrialGameModeComponent::placeByFoe( int32 foeIndex )
    {
        if ( isEncounterOpen() )
            _encounter.placeByFoe( foeIndex );
    }

    void RuinTrialGameModeComponent::placeBySummonSign( int32 /*unused*/ )
    {
        if ( isEncounterOpen() )
            _encounter.placePlayer( float2{ _pCatalog->getSummon()._x, _pCatalog->getSummon()._z } );
    }

    void RuinTrialGameModeComponent::weakenBoss( int32 percent )
    {
        if ( isEncounterOpen() )
            _encounter.weakenBoss( static_cast<float32>( percent ) / constant::ratio::kPercent<float32> );
    }

    void RuinTrialGameModeComponent::hurtPlayer( int32 damage )
    {
        if ( isEncounterOpen() )
            _encounter.hurtPlayer( static_cast<float32>( damage ) );
    }

    void RuinTrialGameModeComponent::fillFocus( int32 /*unused*/ )
    {
        if ( isEncounterOpen() )
            _encounter.fillFocus();
    }

    optional<int32> RuinTrialGameModeComponent::findGear() const
    {
        return RuinTrialGameModeComponentInternal::when<int32>( isStarted(), _gear );
    }

    optional<int32> RuinTrialGameModeComponent::findMonochrome() const
    {
        return RuinTrialGameModeComponentInternal::when<int32>( isStarted(), _bMonochrome == SW_TRUE ? 1 : 0 );
    }

    optional<RuinTrialPhase> RuinTrialGameModeComponent::findStage() const
    {
        return RuinTrialGameModeComponentInternal::when( isEncounterOpen(), _encounter.getPhase() );
    }

    optional<RuinTrialCue> RuinTrialGameModeComponent::findCue() const
    {
        return RuinTrialGameModeComponentInternal::when( isEncounterOpen(), _encounter.getCue() );
    }

    optional<float32> RuinTrialGameModeComponent::findPlayerHealth() const
    {
        return RuinTrialGameModeComponentInternal::when( isEncounterOpen(), _encounter.getPlayerHealth().getHealthRatio() );
    }

    optional<float32> RuinTrialGameModeComponent::findBossHealth() const
    {
        return RuinTrialGameModeComponentInternal::when( isEncounterOpen(), _encounter.getBossHealth().getHealthRatio() );
    }

    optional<float32> RuinTrialGameModeComponent::findBossWindup() const
    {
        return RuinTrialGameModeComponentInternal::when( isEncounterOpen(), _encounter.getBossWindup() );
    }

    optional<int32> RuinTrialGameModeComponent::findParries() const
    {
        return RuinTrialGameModeComponentInternal::when( isEncounterOpen(), _encounter.getStats()._parries );
    }

    optional<CounterMove> RuinTrialGameModeComponent::findCounterMove() const
    {
        return RuinTrialGameModeComponentInternal::when( isEncounterOpen(), _encounter.findCounterMove() );
    }

    optional<int32> RuinTrialGameModeComponent::findCounters() const
    {
        return RuinTrialGameModeComponentInternal::when( isEncounterOpen(), _encounter.getStats()._counters );
    }

    optional<int32> RuinTrialGameModeComponent::findGuardCounters() const
    {
        return RuinTrialGameModeComponentInternal::when( isEncounterOpen(), _encounter.getStats()._guardCounters );
    }

    optional<int32> RuinTrialGameModeComponent::findCriticals() const
    {
        return RuinTrialGameModeComponentInternal::when( isEncounterOpen(), _encounter.getStats()._criticals );
    }

    optional<float32> RuinTrialGameModeComponent::findPlayerX() const
    {
        return RuinTrialGameModeComponentInternal::when( isEncounterOpen(), _encounter.getPosition()._x );
    }

    optional<float32> RuinTrialGameModeComponent::findPlayerZ() const
    {
        return RuinTrialGameModeComponentInternal::when( isEncounterOpen(), _encounter.getPosition()._y );
    }

    optional<float32> RuinTrialGameModeComponent::findWindX() const
    {
        return RuinTrialGameModeComponentInternal::when( isEncounterOpen(), _encounter.computeWind()._x );
    }

    optional<int32> RuinTrialGameModeComponent::findAsh() const
    {
        return RuinTrialGameModeComponentInternal::when( isEncounterOpen(), _encounter.getAsh() );
    }

    optional<int32> RuinTrialGameModeComponent::findStain() const
    {
        return RuinTrialGameModeComponentInternal::when<int32>( isEncounterOpen(), _encounter.hasStain() ? 1 : 0 );
    }

    optional<int32> RuinTrialGameModeComponent::findMounted() const
    {
        return RuinTrialGameModeComponentInternal::when<int32>( isEncounterOpen(), _encounter.isMounted() ? 1 : 0 );
    }

    optional<int32> RuinTrialGameModeComponent::findClimbing() const
    {
        return RuinTrialGameModeComponentInternal::when<int32>( isEncounterOpen(), _encounter.isClimbing() ? 1 : 0 );
    }

    optional<int32> RuinTrialGameModeComponent::findStance() const
    {
        return RuinTrialGameModeComponentInternal::when( isEncounterOpen(), _encounter.getStance() );
    }

    optional<int32> RuinTrialGameModeComponent::findTransformed() const
    {
        return RuinTrialGameModeComponentInternal::when<int32>( isEncounterOpen(), _encounter.isTransformed() ? 1 : 0 );
    }

    optional<int32> RuinTrialGameModeComponent::findClones() const
    {
        return RuinTrialGameModeComponentInternal::when( isEncounterOpen(), _encounter.countClones() );
    }

    optional<int32> RuinTrialGameModeComponent::findImmobilized() const
    {
        return RuinTrialGameModeComponentInternal::when<int32>( isEncounterOpen(), _encounter.isBossImmobilized() ? 1 : 0 );
    }

    optional<int32> RuinTrialGameModeComponent::findMessages() const
    {
        return RuinTrialGameModeComponentInternal::when( isEncounterOpen(), static_cast<int32>( _encounter.getMessages().size() ) );
    }

    optional<int32> RuinTrialGameModeComponent::findKills() const
    {
        return RuinTrialGameModeComponentInternal::when( isEncounterOpen(), _encounter.getStats()._kills );
    }

    optional<int32> RuinTrialGameModeComponent::findRolls() const
    {
        return RuinTrialGameModeComponentInternal::when( isEncounterOpen(), _encounter.getStats()._rolls );
    }

    optional<int32> RuinTrialGameModeComponent::findSummons() const
    {
        return RuinTrialGameModeComponentInternal::when( isEncounterOpen(), _encounter.getStats()._summons );
    }

    optional<int32> RuinTrialGameModeComponent::findInvasions() const
    {
        return RuinTrialGameModeComponentInternal::when( isEncounterOpen(), _encounter.getStats()._invasions );
    }

    optional<int32> RuinTrialGameModeComponent::findDeaths() const
    {
        return RuinTrialGameModeComponentInternal::when( isEncounterOpen(), _encounter.getStats()._deaths );
    }

    optional<int32> RuinTrialGameModeComponent::findRevives() const
    {
        return RuinTrialGameModeComponentInternal::when( isEncounterOpen(), _encounter.getStats()._revives );
    }

    optional<int32> RuinTrialGameModeComponent::findDismounts() const
    {
        return RuinTrialGameModeComponentInternal::when( isEncounterOpen(), _encounter.getStats()._dismounts );
    }

    optional<int32> RuinTrialGameModeComponent::findFlasks() const
    {
        return RuinTrialGameModeComponentInternal::when( isEncounterOpen(), _encounter.getFlasks() );
    }

    optional<int32> RuinTrialGameModeComponent::findRecoveries() const
    {
        return RuinTrialGameModeComponentInternal::when( isEncounterOpen(), _encounter.getStats()._recoveries );
    }

    optional<int32> RuinTrialGameModeComponent::findStandoffWins() const
    {
        return RuinTrialGameModeComponentInternal::when( isEncounterOpen(), _encounter.getStats()._standoffWins );
    }

    optional<int32> RuinTrialGameModeComponent::findTerrified() const
    {
        return RuinTrialGameModeComponentInternal::when( isEncounterOpen(), _encounter.getStats()._terrified );
    }

    optional<int32> RuinTrialGameModeComponent::findClimbs() const
    {
        return RuinTrialGameModeComponentInternal::when( isEncounterOpen(), _encounter.getStats()._climbs );
    }

    void RuinTrialGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( RuinTrialGameModeComponentInternal::kStateFormat );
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
