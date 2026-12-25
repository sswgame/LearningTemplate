#include "pch.h"

#include "Game/Samples/Hub/FeatureDemo/HeroShooterDemoComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"

namespace sw
{
    namespace
    {
        struct HeroShooterDemoComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "FDHS" };
            static constexpr const utf8*     kIntensityParameter = "hero.intensity";
            static constexpr int32           kPointsPerTier      = 100;
            static constexpr float32         kPercent            = 100.0f;

            static const utf8* describePhase( PublicEventPhase phase )
            {
                switch ( phase )
                {
                    case PublicEventPhase::Running:
                    {
                        return "running";
                    }
                    case PublicEventPhase::Succeeded:
                    {
                        return "succeeded";
                    }
                    case PublicEventPhase::Failed:
                    {
                        return "failed";
                    }
                    case PublicEventPhase::Idle:
                    {
                        break;
                    }
                }
                return "idle";
            }
        };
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
        if ( _speed.initialize( _speedRange ) == false )
            return false; // 까닭은 `GameSpeedControl` 이 남긴다
        _progress.advanceDay( _liveRules, _seasonDay );
        if ( _music.empty() == false )
            (void)GameSound::playAdaptiveMusic( _music.getAssetID() ); // 오디오 창구가 없는 구성(전용 서버)은 소리 없이 돈다
        refreshState();
        return true;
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
        refreshState();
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
        if ( _bRewardGranted == SW_TRUE || _publicEvent.getPhase() != PublicEventPhase::Succeeded )
            return;
        _bRewardGranted = SW_TRUE;
        _progress.addSeasonPoints( _liveRules, _publicEvent.computeRewardTier( _eventRules, 0 ) * HeroShooterDemoComponentInternal::kPointsPerTier );
    }

    void HeroShooterDemoComponent::refreshState()
    {
        StringBuilder<constant::buffer::kMax256> seats;
        for ( int32 seatIndex = 0; seatIndex < _roster.getSeatCount(); ++seatIndex )
        {
            const HeroSeat* pSeat   = _roster.findSeat( seatIndex );
            const float32   percent = _roster.getUltimateFill( _rosterRules, seatIndex ) * HeroShooterDemoComponentInternal::kPercent;
            seats.appendFormat( "%#%#:%#", seatIndex > 0 ? " " : "", pSeat->_hero.empty() ? "-" : pSeat->_hero.c_str(), static_cast<int32>( percent + 0.5f ) );
        }
        _heroText = seats.toString();

        StringBuilder<constant::buffer::kMax128> text;
        text.appendFormat( "%# %# tier %#", HeroShooterDemoComponentInternal::describePhase( _publicEvent.getPhase() ), _publicEvent.getProgress(),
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

        const int32 intensity = _publicEvent.getPhase() == PublicEventPhase::Running ? 1 : 0;
        if ( intensity != _musicIntensity )
        {
            _musicIntensity = intensity;
            GameSound::setParameter( hashed_string( HeroShooterDemoComponentInternal::kIntensityParameter ), static_cast<float32>( intensity ) );
        }
    }

    void HeroShooterDemoComponent::serializeGameState( StateIO& io )
    {
        io.header( HeroShooterDemoComponentInternal::kStateFormat ); // 상태는 상태 칸이라 `reflectedAs` 가 싣는다
    }
} // namespace sw
