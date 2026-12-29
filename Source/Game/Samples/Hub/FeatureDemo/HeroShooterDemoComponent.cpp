#include "pch.h"

#include "Game/Samples/Hub/FeatureDemo/HeroShooterDemoComponent.h"

#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct HeroShooterDemoComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "FDHS" };
            static constexpr const utf8*     kIntensityParameter = "hero.intensity";
            static constexpr int32           kPointsPerTier      = 100;
            static constexpr int32           kMaxMusicIntensity  = 3; ///< 격전 — 음악 데이터의 곡선이 0..3 을 쓴다
            /** @brief 전투 강도 신호의 이름입니다. 씬 데이터(`_listIntensitySignal`)가 같은 이름으로 배율 · 종류를 정합니다. */
            static constexpr const utf8* kHitSignal       = "hit";
            static constexpr const utf8* kExecutionSignal = "execution";
            static constexpr const utf8* kEventSignal     = "event";
            static constexpr const utf8* kDownedSignal    = "downed";
        };
        using Internal = HeroShooterDemoComponentInternal;
    } // namespace

    HeroShooterDemoComponent::HeroShooterDemoComponent( GameObject& owner )
        : GameModeComponent{ owner }
        , _bRewardGranted{ SW_FALSE }
    {
    }

    HeroShooterDemoComponent::~HeroShooterDemoComponent() = default;

    bool HeroShooterDemoComponent::startGame()
    {
        if ( _rosterRules._listHero.empty() )
        {
            SW_LOG_ERROR_ID( "FeatureDemo.HeroShooterNoHeroes", "Hero shooter demo needs at least one hero in the roster rules" );
            return false;
        }
        _roster.clear();
        for ( int32 seatIndex = 0; seatIndex < _seatCount; ++seatIndex )
        {
            _roster.addSeat( 0 );
        }
        for ( int32 seatIndex = 0; seatIndex < _opponentSeatCount; ++seatIndex )
        {
            _roster.addSeat( 1 );
        }
        if ( _speed.initialize( _speedRange ) == false )
            return false; // 까닭은 `GameSpeedControl` 이 남긴다
        // 신호는 씬 데이터의 목록에서 온다(정의 형식은 프로필의 `<Signal>` 을 손으로 읽어 신호 칸이 없다). 코드가 넣는 네 신호가 모두 있어야 한다
        _intensityRules._listSignal = _listIntensitySignal;
        for ( const utf8* const pSignal : { Internal::kHitSignal, Internal::kExecutionSignal, Internal::kEventSignal, Internal::kDownedSignal } )
        {
            if ( _intensityRules.findSignalIndex( hashed_string( pSignal ) ).has_value() )
                continue;
            SW_LOG_ERROR_ID( "FeatureDemo.HeroShooterNoIntensitySignal", "히어로 슈터 시연의 전투 강도 신호 '%#' 가 _listIntensitySignal 에 없다", pSignal );
            return false;
        }
        _combat.initialize( &_intensityRules );
        if ( _bossHealth.initialize( _bossHealthRules ) == false )
            return false; // 까닭은 `HealthStateMachine` 이 남긴다
        _bossStrike.reset( _bossStrikeRules );
        _executionCount = 0;
        _listSeatLife.clear();
        for ( int32 seatIndex = 0; seatIndex < _roster.getSeatCount(); ++seatIndex )
        {
            HeroSeatLife life;
            if ( life._health.initialize( _heroHealthRules ) == false )
                return false;
            _listSeatLife.push_back( life );
        }
        _progress.advanceDay( _liveRules, _seasonDay );
        if ( _music.empty() == false )
            (void)GameSound::playAdaptiveMusic( _music.getAssetID() ); // 오디오 창구가 없는 구성(전용 서버)은 소리 없이 돈다
        refreshState();
        return true;
    }

    void HeroShooterDemoComponent::onGameStarted()
    {
        for ( HeroSeatLife& life : _listSeatLife )
        {
            if ( life._health.replaceSettings( _heroHealthRules ) == false )
                SW_LOG_ERROR_ID( "FeatureDemo.HeroShooterHealthRejected", "히어로 슈터 시연이 되살린 영웅 체력이 데이터의 설정(_heroHealthRules)과 맞지 않는다" );
        }
        refreshState();
    }

    void HeroShooterDemoComponent::updateGame( GameSeconds frameTime )
    {
        if ( _speed.isPaused() )
            return;
        vector<PauseOrder> listOrder;
        _orders.takeAll( listOrder );
        if ( listOrder.empty() == false )
        {
            StringBuilder<constant::buffer::kMax256> executed;
            for ( const PauseOrder& order : listOrder )
            {
                executed.appendFormat( "%#%#:%#", executed.size() > 0 ? " " : "", order._member, order._action.c_str() );
            }
            _executedText = executed.toString();
        }
        const GameSeconds scaled{ frameTime.count() * _speed.getTimeScale() };
        _roster.update( _rosterRules, scaled );
        _publicEvent.update( scaled );
        // 짝은 `_pairRange` 안에 있을 때만 있다. 시연은 낯선 사람 하나를 나에게서 `_strangerDistance` 떨어진 곳에 둔다.
        const vector<float3> listCandidate{
            float3{ _strangerDistance, 0.0f, 0.0f }
        };
        if ( StrangerBond::findPartner( _bondRules, float3{}, listCandidate ).has_value() )
            _bond.update( _bondRules, _strangerDistance, scaled );
        _bossHealth.update( scaled );
        for ( HeroSeatLife& life : _listSeatLife )
        {
            life._health.update( scaled );
        }
        grantReviveRewards();
        _combat.update( scaled.count() );
        grantEventReward();
        refreshState();
    }

    HeroPickResult HeroShooterDemoComponent::pickHero( int32 seatIndex, const hashed_string& hero, bool bInSpawn )
    {
        const HeroPickResult result = _roster.pick( _rosterRules, seatIndex, hero, bInSpawn );
        refreshState();
        return result;
    }

    void HeroShooterDemoComponent::hitEnemy( int32 seatIndex, int32 hitCount )
    {
        _roster.addHits( _rosterRules, seatIndex, hitCount );
        (void)_combat.addSignal( hashed_string( Internal::kHitSignal ), static_cast<float32>( hitCount ) );
        refreshState();
    }

    void HeroShooterDemoComponent::strikeBoss( int32 seatIndex, float32 damage, float32 poiseDamage )
    {
        if ( _bossHealth.isAlive() == false )
            return;
        StrikeAttack attack;
        attack._damage                 = damage;
        attack._poiseDamage            = poiseDamage;
        const StrikeResult       plan  = _bossStrike.plan( _bossStrikeRules, _bossHealth, attack );
        const HealthDamageResult dealt = _bossHealth.applyDamage( plan._damage, plan._poiseDamage, optional<int32>{ seatIndex } );
        (void)_bossStrike.record( _bossStrikeRules, plan, attack, dealt._healthDamage ); // 부위가 없는 보스라 새로 생길 일이 없다
        hitEnemy( seatIndex, 1 );
    }

    bool HeroShooterDemoComponent::executeBoss( int32 seatIndex )
    {
        if ( _bossStrike.tryExecute( _bossStrikeRules, _bossHealth, optional<int32>{ seatIndex } ) == false )
            return false;
        ++_executionCount;
        _roster.addHits( _rosterRules, seatIndex, _executionUltimateHits );
        if ( isValidSeat( seatIndex ) )
        {
            int32& marks = _listSeatLife[static_cast<size_t>( seatIndex )]._reviveCharge;
            marks        = MathUtil::min( marks + 1, _maxReviveCharges ); // 세키로: 처치가 회생 표식을 채운다
        }
        (void)_combat.addSignal( hashed_string( Internal::kExecutionSignal ), 1.0f );
        refreshState();
        return true;
    }

    bool HeroShooterDemoComponent::strikeHero( int32 attackerSeat, int32 targetSeat, float32 damage )
    {
        const optional<float32> scale = _roster.findDamageScale( _rosterRules, attackerSeat, targetSeat );
        if ( scale.has_value() == false )
            return false;
        HealthStateMachine& target    = _listSeatLife[static_cast<size_t>( targetSeat )]._health;
        const bool          bStanding = _listSeatLife[static_cast<size_t>( attackerSeat )]._health.isAlive() && target.isAlive();
        if ( bStanding == false )
            return false;
        (void)target.applyDamage( damage * *scale, 0.0f, optional<int32>{ attackerSeat } );
        hitEnemy( attackerSeat, 1 );
        return true;
    }

    void HeroShooterDemoComponent::downHero( int32 seatIndex )
    {
        if ( isValidSeat( seatIndex ) == false )
            return;
        HealthStateMachine& health = _listSeatLife[static_cast<size_t>( seatIndex )]._health;
        (void)health.applyDamage( health.getHealth() + health.getShield() );
        refreshState();
    }

    bool HeroShooterDemoComponent::reviveHero( int32 reviverSeat, int32 targetSeat )
    {
        if ( isValidSeat( reviverSeat ) == false || isValidSeat( targetSeat ) == false )
            return false;
        HealthStateMachine& health = _listSeatLife[static_cast<size_t>( targetSeat )]._health;
        if ( health.isDowned() == false )
            return false;
        if ( reviverSeat == targetSeat )
        {
            // 세키로의 회생: 남의 손 없이 표식 하나를 쓰고 그 자리에서 일어난다
            int32& marks = _listSeatLife[static_cast<size_t>( targetSeat )]._reviveCharge;
            if ( marks <= 0 )
                return false;
            --marks;
            health.respawn();
        }
        else
        {
            // 쓰러진 사람은 남을 일으키지 못한다. 부활은 `_reviveTime` 에 걸쳐 끝난다(`updateGame`)
            if ( _listSeatLife[static_cast<size_t>( reviverSeat )]._health.isAlive() == false || health.startRevive( reviverSeat ) == false )
                return false;
        }
        refreshState();
        return true;
    }

    void HeroShooterDemoComponent::grantReviveRewards()
    {
        vector<HealthEvent> listEvent;
        for ( HeroSeatLife& life : _listSeatLife )
        {
            life._health.pollEvents( listEvent );
        }
        for ( const HealthEvent& event : listEvent )
        {
            if ( event._type == HealthEventType::Revived && event._instigatorID.has_value() )
                _roster.addHits( _rosterRules, *event._instigatorID, _reviveUltimateHits );
        }
        _bossHealth.discardEvents(); // 보스의 알림은 쓰지 않는다 — 쌓이지 않게 버린다
    }

    bool HeroShooterDemoComponent::useUltimate( int32 seatIndex )
    {
        const bool bUsed = _roster.tryUseUltimate( _rosterRules, seatIndex );
        refreshState();
        return bUsed;
    }

    void HeroShooterDemoComponent::startEvent()
    {
        _publicEvent.start( _eventRules );
        _bRewardGranted = SW_FALSE;
        refreshState();
    }

    void HeroShooterDemoComponent::contribute( int32 participant, int32 amount )
    {
        _publicEvent.contribute( _eventRules, participant, amount );
        grantEventReward();
        refreshState();
    }

    void HeroShooterDemoComponent::advanceBonus( int32 amount )
    {
        _publicEvent.advanceBonus( _eventRules, amount );
        refreshState();
    }

    void HeroShooterDemoComponent::togglePause()
    {
        _speed.applyCommand( GameSpeedCommand::TogglePause );
        refreshState();
    }

    void HeroShooterDemoComponent::issueOrder( int32 member, const hashed_string& action, int32 target )
    {
        _orders.issue( member, action, target );
        refreshState();
    }

    void HeroShooterDemoComponent::moveStranger( float32 distance )
    {
        _strangerDistance = MathUtil::max( 0.0f, distance );
        refreshState();
    }

    void HeroShooterDemoComponent::ping( int32 sender )
    {
        _bond.ping( _bondRules, sender, _strangerDistance );
        refreshState();
    }

    bool HeroShooterDemoComponent::dash( float32 cost )
    {
        const bool bDashed = _bond.trySpend( 0, cost );
        refreshState();
        return bDashed;
    }

    bool HeroShooterDemoComponent::claimSeasonReward()
    {
        const optional<hashed_string> reward = _progress.tryClaimSeasonReward( _liveRules );
        if ( reward.has_value() == false )
            return false;
        _seasonReward = reward->c_str();
        refreshState();
        return true;
    }

    void HeroShooterDemoComponent::grantEventReward()
    {
        if ( _bRewardGranted == SW_TRUE || _publicEvent.getPhase() != RunState::Succeeded )
            return;
        _bRewardGranted = SW_TRUE;
        _progress.addSeasonPoints( _liveRules, _publicEvent.computeRewardTier( _eventRules, 0 ) * Internal::kPointsPerTier );
    }

    void HeroShooterDemoComponent::refreshState()
    {
        StringBuilder<constant::buffer::kMax256> seats;
        for ( int32 seatIndex = 0; seatIndex < _seatCount; ++seatIndex )
        {
            const HeroSeat* pSeat   = _roster.findSeat( seatIndex );
            const float32   percent = _roster.getUltimateFill( _rosterRules, seatIndex ) * constant::ratio::kPercent<float32>;
            seats.appendFormat( "%#%#:%#", seatIndex > 0 ? " " : "", pSeat->_hero.empty() ? "-" : pSeat->_hero.c_str(), MathUtil::roundToInt<int32>( percent ) );
        }
        _heroText = seats.toString();

        StringBuilder<constant::buffer::kMax128> text;
        text.appendFormat( "%# %# tier %#", EnumNameCache::getEnumName( _publicEvent.getPhase() ), _publicEvent.getProgress(),
                           _publicEvent.computeRewardTier( _eventRules, 0 ) );
        _eventText = text.toString();

        StringBuilder<constant::buffer::kMax128> orders;
        orders.appendFormat( "%# queued %#", _speed.isPaused() ? "paused" : "running", _orders.getCount() );
        _orderText = orders.toString();

        StringBuilder<constant::buffer::kMax128> bond;
        bond.appendFormat( "%# %# ping %#", static_cast<int32>( _bond.getEnergy( 0 ) ), static_cast<int32>( _bond.getEnergy( 1 ) ), _bond.getPingCount() );
        _bondText = bond.toString();

        StringBuilder<constant::buffer::kMax128> season;
        season.appendFormat( "rank %# %#", _progress.getSeasonRank( _liveRules ), _seasonReward.empty() ? "-" : _seasonReward.c_str() );
        _seasonText = season.toString();

        StringBuilder<constant::buffer::kMax128> boss;
        if ( _bossHealth.isAlive() )
        {
            boss.appendFormat( "%# hp %# posture %# deathblows %#", _bossHealth.isPoiseBroken() ? "broken" : "alive", static_cast<int32>( _bossHealth.getHealth() ), static_cast<int32>( _bossHealth.getPoise() ),
                               _executionCount );
        }
        else
        {
            boss.appendFormat( "dead deathblows %#", _executionCount );
        }
        _bossText = boss.toString();

        StringBuilder<constant::buffer::kMax256> lives;
        bool                                     bAnyDowned = false;
        StringBuilder<constant::buffer::kMax256> opponents;
        for ( int32 seatIndex = 0; seatIndex < _roster.getSeatCount(); ++seatIndex )
        {
            const HeroSeatLife& life = _listSeatLife[static_cast<size_t>( seatIndex )];
            if ( seatIndex < _seatCount )
            {
                lives.appendFormat( "%#%#:%#", lives.size() > 0 ? " " : "", EnumNameCache::getEnumText( life._health.getState() ), life._reviveCharge );
                bAnyDowned = bAnyDowned || life._health.isDowned();
            }
            else
            {
                const HeroSeat* pSeat = _roster.findSeat( seatIndex );
                opponents.appendFormat( "%#%#:%#:%#", opponents.size() > 0 ? " " : "", pSeat->_hero.empty() ? "-" : pSeat->_hero.c_str(), EnumNameCache::getEnumText( life._health.getState() ),
                                        static_cast<int32>( life._health.getHealth() ) );
            }
        }
        _lifeText     = lives.toString();
        _opponentText = opponents.toString();

        // 이벤트가 도는 동안과 누가 쓰러져 있는 동안은 강도의 바닥이 올라간다. 타격 · 일격 처치는 한 번에 올렸다가 식는다(신호는 시작할 때 확인했다)
        (void)_combat.setSignal( hashed_string( Internal::kEventSignal ), _publicEvent.getPhase() == RunState::Running ? 1.0f : 0.0f );
        (void)_combat.setSignal( hashed_string( Internal::kDownedSignal ), bAnyDowned ? 1.0f : 0.0f );
        // 둠의 겹 음악 갈래: 탐색 0 · 산발 1 · 중간 2 · 격전 3. 음악은 단계가 바뀔 때만 파라미터를 받는다
        const int32 intensity = MathUtil::clamp( static_cast<int32>( _combat.getIntensity() + MathUtil::kLooseEpsilon ), 0, Internal::kMaxMusicIntensity );
        if ( intensity != _musicIntensity )
        {
            _musicIntensity = intensity;
            GameSound::setParameter( hashed_string( Internal::kIntensityParameter ), static_cast<float32>( intensity ) );
        }
    }

    void HeroShooterDemoComponent::serializeGameState( StateIO& io )
    {
        io.header( Internal::kStateFormat ); // 상태는 상태 칸이라 `reflectedAs` 가 싣는다
    }
} // namespace sw
