#include "pch.h"

#include "Core/Math/OrientationUtil.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Casual/KartRacing/Component/KartGameModeComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kKartField{};
        template <>
        constexpr PrivateField<&KartGameModeComponent::_playerCount> kKartField<struct PlayerCount>{};
        template <>
        constexpr PrivateField<&KartGameModeComponent::_arrPlayerEventCount> kKartField<struct PlayerEventCount>{};
        template <>
        constexpr PrivateField<&KartGameModeComponent::_raceSettings> kKartField<struct RaceSettings>{};
        template <>
        constexpr PrivateField<&KartGameModeComponent::_race> kKartField<struct Race>{};
        template <>
        constexpr PrivateField<&KartGameModeComponent::_pItemCatalog> kKartField<struct BoundItemCatalog>{};

        /** @brief @p race 의 카트 가운데 @p predicate 가 참인 수입니다. */
        template <typename TPredicate>
        int32 countRacerIf( const KartRace& race, TPredicate predicate )
        {
            int32 count = 0;
            for ( int32 racer = 0; racer < race.getRacerCount(); ++racer )
            {
                const KartRace::Racer* const pRacer = race.findRacer( racer );
                if ( pRacer != nullptr && predicate( *pRacer ) )
                    ++count;
            }
            return count;
        }
    } // namespace

    /**
     * @struct KartGameModeDevEntries
     * @brief `KartGameModeComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct KartGameModeDevEntries final : DevEntryExtension<KartGameModeDevEntries, KartGameModeComponent>
    {
        REFLECT_BODY();

        // ---- 읽기(클라이언트 모듈 · 감시 값) ----
        /** @brief 이 판의 사람 수입니다(화면 분할이면 2). */
        FUNCTION( Watch = "KartRacing.PlayerCount", Tooltip = "Local players in this race (2 is split screen)" )
        int32 getPlayerCount() const { return kKartField<PlayerCount>.read( getTarget() ); }
        FUNCTION( Watch = "KartRacing.Phase", Tooltip = "MatchPhase name of the race (Warmup is the countdown)" )
        MatchPhase getPhase() const { return getTarget().getRace().getPhase(); }
        FUNCTION( Watch = "KartRacing.PlayerSpeed", Tooltip = "Forward speed of the player kart (m/s)" )
        float32 getPlayerSpeed() const
        {
            const KartRace::Racer* const pPlayer = getTarget().getRace().findRacer( KartGameModeComponent::kPlayerRacer );
            return pPlayer != nullptr ? pPlayer->_motor.getForwardSpeed() : 0.0f;
        }
        FUNCTION( Watch = "KartRacing.FinishedCount", Tooltip = "Karts with a final place" )
        int32 getFinishedCount() const { return getTarget().getRace().getFinishedCount(); }
        FUNCTION( Watch = "KartRacing.AirborneCount", Tooltip = "Karts in the air right now (glide pad or ledge)" )
        int32 getAirborneCount() const
        {
            return countRacerIf( getTarget().getRace(), []( const KartRace::Racer& racer )
            { return racer._motor.isAirborne(); } );
        }
        FUNCTION( Watch = "KartRacing.Countdown", Tooltip = "Seconds left of the countdown" )
        float32 getCountdown() const { return getTarget().getRace().getCountdown(); }
        FUNCTION( Watch = "KartRacing.SlipstreamCount", Tooltip = "Slipstream boosts given this race" )
        int32 getSlipstreamCount() const { return sumByRacer( &KartRace::Racer::_slipstreamCount ); }
        FUNCTION( Watch = "KartRacing.StartBoostCount", Tooltip = "Karts that got a start boost" )
        int32 getStartBoostCount() const { return sumByRacer( &KartRace::Racer::_startBoostCount ); }
        FUNCTION( Watch = "KartRacing.SpinBoostCount", Tooltip = "Boosts given by karts touching in an anti-gravity zone" )
        int32 getSpinBoostCount() const { return sumByRacer( &KartRace::Racer::_spinBoostCount ); }
        FUNCTION( Watch = "KartRacing.TopSpeedScale", Tooltip = "Highest rubber-band speed scale of the karts right now (1 = no help)" )
        float32 getTopSpeedScale() const
        {
            float32 topScale = 0.0f;
            for ( int32 racer = 0; racer < getTarget().getRace().getRacerCount(); ++racer )
            {
                topScale = MathUtil::max( topScale, getTarget().getRace().findRacer( racer )->_speedScale );
            }
            return topScale;
        }
        FUNCTION( Watch = "KartRacing.PlayerItem", Tooltip = "Item id the player kart holds (empty text when it holds nothing)" )
        optional<hashed_string> findPlayerItem() const
        {
            const KartRace::Racer* const pPlayer = getTarget().getRace().findRacer( KartGameModeComponent::kPlayerRacer );
            return pPlayer != nullptr ? optional<hashed_string>{ pPlayer->_itemID } : nullopt; // 빈손은 빈 이름이다
        }
        FUNCTION( Watch = "KartRacing.PlayerSpinning", Tooltip = "1 while the player kart spins from a hit" )
        bool isPlayerSpinning() const
        {
            const KartRace::Racer* const pPlayer = getTarget().getRace().findRacer( KartGameModeComponent::kPlayerRacer );
            return pPlayer != nullptr && pPlayer->_spinTime.isActive();
        }
        FUNCTION( Watch = "KartRacing.PlayerLap", Tooltip = "Lap the player kart is on (0 before the start line)" )
        int32 getPlayerLap() const
        {
            const KartRace::Racer* const pPlayer = getTarget().getRace().findRacer( KartGameModeComponent::kPlayerRacer );
            return pPlayer != nullptr ? pPlayer->_lap : 0;
        }
        FUNCTION( Watch = "KartRacing.PlayerBestLap", Tooltip = "Best lap time of the player kart in seconds (none until a lap is done)" )
        optional<float32> findPlayerBestLap() const
        {
            const KartRace::Racer* const pPlayer = getTarget().getRace().findRacer( KartGameModeComponent::kPlayerRacer );
            return pPlayer != nullptr ? pPlayer->_bestLapTime : nullopt;
        }
        FUNCTION( Watch = "KartRacing.PlayerEventCount", Tooltip = "Race events of the player kart so far; key: KartRaceEventType name" )
        optional<int32> findPlayerEventCount( const hashed_string& typeName ) const
        {
            const optional<KartRaceEventType> type = EnumNameCache::tryParseEnum<KartRaceEventType>( typeName.c_str() );
            return type.has_value() && *type != KartRaceEventType::Count ? optional<int32>{ kKartField<PlayerEventCount>.read( getTarget() )[*type] } : nullopt;
        }
        FUNCTION( Watch = "KartRacing.CoinCount", Tooltip = "Coins the karts hold" )
        int32 getCoinCount() const { return sumByRacer( &KartRace::Racer::_coinCount ); }
        FUNCTION( Watch = "KartRacing.GuardHeldCount", Tooltip = "Drivers holding the guard button" )
        int32 getGuardHeldCount() const
        {
            return countRacerIf( getTarget().getRace(), []( const KartRace::Racer& racer )
            { return racer._input._bGuardItem != SW_FALSE; } );
        }
        FUNCTION( Watch = "KartRacing.GhostRunning", Tooltip = "1 while this race runs the saved best run as a ghost" )
        int32 getGhostRunning() const { return getTarget().findGhostMotor() != nullptr ? 1 : 0; }
        FUNCTION( Watch = "KartRacing.AntiGravityCount", Tooltip = "Karts in an anti-gravity zone right now" )
        int32 getAntiGravityCount() const { return countByZone( KartZoneType::AntiGravity ); }
        FUNCTION( Watch = "KartRacing.UnderwaterCount", Tooltip = "Karts in an underwater zone right now" )
        int32 getUnderwaterCount() const { return countByZone( KartZoneType::Water ); }
        FUNCTION( Watch = "KartRacing.BalloonLostCount", Tooltip = "Balloons popped so far in a battle" )
        int32 getBalloonLostCount() const
        {
            int32 lost = 0;
            for ( int32 racer = 0; racer < getTarget().getRace().getRacerCount(); ++racer )
            {
                const KartRace::Racer* const pRacer = getTarget().getRace().findRacer( racer );
                if ( pRacer != nullptr && getTarget().getRace().isBattle() )
                    lost += kKartField<RaceSettings>.read( getTarget() )._balloonCount - pRacer->_balloonCount;
            }
            return lost;
        }
        FUNCTION( Watch = "KartRacing.EliminatedCount", Tooltip = "Karts knocked out of a knockout race or a battle" )
        int32 getEliminatedCount() const { return getTarget().getRace().getEliminatedCount(); }

        // ---- 개발 명령 ----
        [[nodiscard]] FUNCTION( DevCommand = "kart.giveitem", Tooltip = "Put an item in the hands of a kart (0 is the player)" )
        bool giveRacerItem( int32 racer, const hashed_string& itemID )
        {
            const bool bKnownItem = kKartField<BoundItemCatalog>.read( getTarget() ).get() != nullptr && kKartField<BoundItemCatalog>.read( getTarget() )->findFragment<KartItemFragment>( itemID ) != nullptr;
            if ( bKnownItem == false || getTarget().getRace().findRacer( racer ) == nullptr )
                return false;
            kKartField<Race>.edit( getTarget() ).giveItem( racer, itemID );
            return true;
        }
        [[nodiscard]] FUNCTION( DevCommand = "kart.place", Tooltip = "Stop a kart and put it on the track: racer, place on the centre line (0..1), offset to the right (m), 1 to face forward or -1 backward" )
        bool placeRacerOnTrack( int32 racer, float32 trackRatio, float32 offset, int32 facing )
        {
            const bool bFacingValid = MathUtil::abs( facing ) == 1;
            if ( bFacingValid == false || getTarget().getRace().findRacer( racer ) == nullptr )
                return false;
            const KartTrack::Frame frame = getTarget().getTrack().sample( trackRatio * getTarget().getTrack().getLength() );
            kKartField<Race>.edit( getTarget() ).placeRacer( racer, frame.makePoint( offset ), OrientationUtil::computeYaw( frame._tangent * static_cast<float32>( facing ) ) );
            return true;
        }

    private:
        /** @brief 차마다의 횟수 칸을 더합니다. */
        int32 sumByRacer( int32 KartRace::Racer::* pCount ) const
        {
            int32 sum = 0;
            for ( int32 racer = 0; racer < getTarget().getRace().getRacerCount(); ++racer )
            {
                const KartRace::Racer* const pRacer = getTarget().getRace().findRacer( racer );
                sum += pRacer != nullptr ? pRacer->*pCount : 0;
            }
            return sum;
        }
        int32 countByZone( KartZoneType type ) const
        {
            return countRacerIf( getTarget().getRace(), [this, type]( const KartRace::Racer& racer )
            { return getTarget().getTrack().findZoneAt( racer._motor.getPosition(), type ) != nullptr; } );
        }
    };
} // namespace sw

#include "KartGameModeDevEntries.cpp.gen.inl"
