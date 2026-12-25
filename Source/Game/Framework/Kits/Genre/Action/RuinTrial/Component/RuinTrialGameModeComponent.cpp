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
        struct RuinTrialGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "RUTR" };
            static constexpr float32         kPercent = 100.0f;

            template <typename T>
            static optional<T> when( bool bCondition, T value )
            {
                return bCondition ? optional<T>{ value } : nullopt;
            }
        };
    } // namespace

    RuinTrialGameModeComponent::RuinTrialGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _pCatalog{}
        , _encounter{}
        , _command{}
        , _bReady{ SW_FALSE }
        , _bPreparing{ SW_TRUE }
        , _bMonochrome{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    RuinTrialGameModeComponent::~RuinTrialGameModeComponent() = default;

    bool RuinTrialGameModeComponent::startGame()
    {
        _bReady = SW_FALSE;
        if ( acquireBoundCatalog( _pCatalog ) == false )
            return false;
        _encounter  = RuinTrialEncounter{};
        _command    = RuinTrialCommand{};
        _gear       = 0;
        _bPreparing = SW_TRUE;
        _bReady     = SW_TRUE;
        _autoPlayTimer.start( _autoPlayInterval );
        return true;
    }

    void RuinTrialGameModeComponent::cycleGear()
    {
        if ( hasRun() == false || _bPreparing == SW_FALSE )
            return;
        _gear = ( _gear + 1 ) % static_cast<int32>( _pCatalog->getGear().size() );
        getSoundQueue().queueEvent( _chooseSound );
    }

    void RuinTrialGameModeComponent::startTrial()
    {
        if ( hasRun() == false || _bPreparing == SW_FALSE )
            return;
        if ( _encounter.start( *_pCatalog, _gear, _seed ) == false )
        {
            SW_LOG_ERROR_ID( "RuinTrial.TrialRefused", "[RuinTrial] 장비 %# 로 시련을 열지 못했다(데이터 확인)", _gear );
            return;
        }
        _bPreparing = SW_FALSE;
        _command    = RuinTrialCommand{};
    }

    void RuinTrialGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        if ( hasRun() == false )
            return;
        if ( _bPreparing == SW_TRUE )
        {
            if ( isAutoPlayOn() && _autoPlayTimer.update( frameTime ) )
                startTrial();
            return;
        }
        const RuinTrialPhase before       = _encounter.getPhase();
        const float32        bossHealth   = _encounter.getBossHealth().getHealth();
        const float32        playerHealth = _encounter.getPlayerHealth().getHealth();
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
        if ( phase == before || phase == RuinTrialPhase::Explore )
            return;
        SW_LOG_INFO_ID( "RuinTrial.Result", "[RuinTrial] 단계 %# · 재 %# · 죽음 %#", static_cast<int32>( phase ), _encounter.getAsh(), _encounter.getStats()._deaths );
        finishMatch( phase == RuinTrialPhase::Cleared ? MatchResult::Win : MatchResult::Lose );
    }

    void RuinTrialGameModeComponent::placeByBoss( int32 bBehind )
    {
        if ( isPlaying() )
            _encounter.placeByBoss( bBehind != 0 );
    }

    void RuinTrialGameModeComponent::placeByFoe( int32 foeIndex )
    {
        if ( isPlaying() )
            _encounter.placeByFoe( foeIndex );
    }

    void RuinTrialGameModeComponent::placeBySummonSign( int32 /*unused*/ )
    {
        if ( isPlaying() )
            _encounter.placePlayer( float2{ _pCatalog->getSummon()._x, _pCatalog->getSummon()._z } );
    }

    void RuinTrialGameModeComponent::setPacified( int32 bPacified )
    {
        if ( isPlaying() )
            _encounter.setPacified( bPacified != 0 );
    }

    void RuinTrialGameModeComponent::weakenBoss( int32 percent )
    {
        if ( isPlaying() )
            _encounter.weakenBoss( static_cast<float32>( percent ) / RuinTrialGameModeComponentInternal::kPercent );
    }

    void RuinTrialGameModeComponent::hurtPlayer( int32 damage )
    {
        if ( isPlaying() )
            _encounter.hurtPlayer( static_cast<float32>( damage ) );
    }

    void RuinTrialGameModeComponent::fillFocus( int32 /*unused*/ )
    {
        if ( isPlaying() )
            _encounter.fillFocus();
    }

    optional<int32> RuinTrialGameModeComponent::findPreparing() const
    {
        return RuinTrialGameModeComponentInternal::when<int32>( hasRun(), _bPreparing == SW_TRUE ? 1 : 0 );
    }

    optional<int32> RuinTrialGameModeComponent::findGear() const
    {
        return RuinTrialGameModeComponentInternal::when<int32>( hasRun(), _gear );
    }

    optional<int32> RuinTrialGameModeComponent::findMonochrome() const
    {
        return RuinTrialGameModeComponentInternal::when<int32>( hasRun(), _bMonochrome == SW_TRUE ? 1 : 0 );
    }

    optional<RuinTrialPhase> RuinTrialGameModeComponent::findStage() const
    {
        return RuinTrialGameModeComponentInternal::when( isPlaying(), _encounter.getPhase() );
    }

    optional<RuinTrialCue> RuinTrialGameModeComponent::findCue() const
    {
        return RuinTrialGameModeComponentInternal::when( isPlaying(), _encounter.getCue() );
    }

    optional<float32> RuinTrialGameModeComponent::findPlayerHealth() const
    {
        return RuinTrialGameModeComponentInternal::when( isPlaying(), _encounter.getPlayerHealth().getHealthRatio() );
    }

    optional<float32> RuinTrialGameModeComponent::findBossHealth() const
    {
        return RuinTrialGameModeComponentInternal::when( isPlaying(), _encounter.getBossHealth().getHealthRatio() );
    }

    optional<float32> RuinTrialGameModeComponent::findBossWindup() const
    {
        return RuinTrialGameModeComponentInternal::when( isPlaying(), _encounter.getBossWindup() );
    }

    optional<int32> RuinTrialGameModeComponent::findParries() const
    {
        return RuinTrialGameModeComponentInternal::when( isPlaying(), _encounter.getStats()._parries );
    }

    optional<int32> RuinTrialGameModeComponent::findGuardCounters() const
    {
        return RuinTrialGameModeComponentInternal::when( isPlaying(), _encounter.getStats()._guardCounters );
    }

    optional<int32> RuinTrialGameModeComponent::findCriticals() const
    {
        return RuinTrialGameModeComponentInternal::when( isPlaying(), _encounter.getStats()._criticals );
    }

    optional<float32> RuinTrialGameModeComponent::findPlayerX() const
    {
        return RuinTrialGameModeComponentInternal::when( isPlaying(), _encounter.getPosition()._x );
    }

    optional<float32> RuinTrialGameModeComponent::findPlayerZ() const
    {
        return RuinTrialGameModeComponentInternal::when( isPlaying(), _encounter.getPosition()._y );
    }

    optional<float32> RuinTrialGameModeComponent::findWindX() const
    {
        return RuinTrialGameModeComponentInternal::when( isPlaying(), _encounter.computeWind()._x );
    }

    optional<int32> RuinTrialGameModeComponent::findAsh() const
    {
        return RuinTrialGameModeComponentInternal::when( isPlaying(), _encounter.getAsh() );
    }

    optional<int32> RuinTrialGameModeComponent::findStain() const
    {
        return RuinTrialGameModeComponentInternal::when<int32>( isPlaying(), _encounter.hasStain() ? 1 : 0 );
    }

    optional<int32> RuinTrialGameModeComponent::findMounted() const
    {
        return RuinTrialGameModeComponentInternal::when<int32>( isPlaying(), _encounter.isMounted() ? 1 : 0 );
    }

    optional<int32> RuinTrialGameModeComponent::findClimbing() const
    {
        return RuinTrialGameModeComponentInternal::when<int32>( isPlaying(), _encounter.isClimbing() ? 1 : 0 );
    }

    optional<int32> RuinTrialGameModeComponent::findStance() const
    {
        return RuinTrialGameModeComponentInternal::when( isPlaying(), _encounter.getStance() );
    }

    optional<int32> RuinTrialGameModeComponent::findTransformed() const
    {
        return RuinTrialGameModeComponentInternal::when<int32>( isPlaying(), _encounter.isTransformed() ? 1 : 0 );
    }

    optional<int32> RuinTrialGameModeComponent::findClones() const
    {
        return RuinTrialGameModeComponentInternal::when( isPlaying(), _encounter.countClones() );
    }

    optional<int32> RuinTrialGameModeComponent::findImmobilized() const
    {
        return RuinTrialGameModeComponentInternal::when<int32>( isPlaying(), _encounter.isBossImmobilized() ? 1 : 0 );
    }

    optional<int32> RuinTrialGameModeComponent::findMessages() const
    {
        return RuinTrialGameModeComponentInternal::when( isPlaying(), static_cast<int32>( _encounter.getMessages().size() ) );
    }

    optional<int32> RuinTrialGameModeComponent::findKills() const
    {
        return RuinTrialGameModeComponentInternal::when( isPlaying(), _encounter.getStats()._kills );
    }

    optional<int32> RuinTrialGameModeComponent::findRolls() const
    {
        return RuinTrialGameModeComponentInternal::when( isPlaying(), _encounter.getStats()._rolls );
    }

    optional<int32> RuinTrialGameModeComponent::findSummons() const
    {
        return RuinTrialGameModeComponentInternal::when( isPlaying(), _encounter.getStats()._summons );
    }

    optional<int32> RuinTrialGameModeComponent::findInvasions() const
    {
        return RuinTrialGameModeComponentInternal::when( isPlaying(), _encounter.getStats()._invasions );
    }

    optional<int32> RuinTrialGameModeComponent::findDeaths() const
    {
        return RuinTrialGameModeComponentInternal::when( isPlaying(), _encounter.getStats()._deaths );
    }

    optional<int32> RuinTrialGameModeComponent::findRevives() const
    {
        return RuinTrialGameModeComponentInternal::when( isPlaying(), _encounter.getStats()._revives );
    }

    optional<int32> RuinTrialGameModeComponent::findDismounts() const
    {
        return RuinTrialGameModeComponentInternal::when( isPlaying(), _encounter.getStats()._dismounts );
    }

    optional<int32> RuinTrialGameModeComponent::findFlasks() const
    {
        return RuinTrialGameModeComponentInternal::when( isPlaying(), _encounter.getFlasks() );
    }

    optional<int32> RuinTrialGameModeComponent::findRecoveries() const
    {
        return RuinTrialGameModeComponentInternal::when( isPlaying(), _encounter.getStats()._recoveries );
    }

    optional<int32> RuinTrialGameModeComponent::findStandoffWins() const
    {
        return RuinTrialGameModeComponentInternal::when( isPlaying(), _encounter.getStats()._standoffWins );
    }

    optional<int32> RuinTrialGameModeComponent::findTerrified() const
    {
        return RuinTrialGameModeComponentInternal::when( isPlaying(), _encounter.getStats()._terrified );
    }

    optional<int32> RuinTrialGameModeComponent::findClimbs() const
    {
        return RuinTrialGameModeComponentInternal::when( isPlaying(), _encounter.getStats()._climbs );
    }

    void RuinTrialGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( RuinTrialGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 사본에 읽고 끝까지 맞을 때만 갈아 끼운다.
        RuinTrialEncounter encounter  = _encounter;
        int32              gear       = _gear;
        bool               bPreparing = _bPreparing == SW_TRUE;
        io.reflected( encounter );
        io.value( gear );
        io.value( bPreparing );
        io.end();
        const bool bLoaded = io.isReading() && io.isOk();
        if ( bLoaded == false || hasRun() == false )
            return;
        const bool bGear    = 0 <= gear && gear < static_cast<int32>( _pCatalog->getGear().size() );
        const bool bUnbound = bPreparing == false && encounter.bind( *_pCatalog ) == false;
        if ( bGear == false || bUnbound )
        {
            SW_LOG_ERROR_ID( "RuinTrial.StateRejected", "[RuinTrial] 저장한 판이 지금 데이터와 맞지 않아 버린다" );
            return;
        }
        _encounter  = std::move( encounter );
        _gear       = gear;
        _bPreparing = bPreparing ? SW_TRUE : SW_FALSE;
    }
} // namespace sw
