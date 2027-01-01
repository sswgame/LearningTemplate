#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/Component/ScavengerGameModeComponent.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/World/Environment/WorldClock.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kScavengerField{};
        template <>
        constexpr PrivateField<&ScavengerGameModeComponent::_expedition> kScavengerField<struct Expedition>{};
        template <>
        constexpr PrivateField<&ScavengerGameModeComponent::_listNoise> kScavengerField<struct NoiseValue>{};
        template <>
        constexpr PrivateField<&ScavengerGameModeComponent::_fine> kScavengerField<struct Fine>{};
        template <>
        constexpr PrivateField<&ScavengerGameModeComponent::_threatKillCount> kScavengerField<struct ThreatKillCount>{};
        template <>
        constexpr PrivateField<&ScavengerGameModeComponent::_pCatalog> kScavengerField<struct Catalog>{};
        template <>
        constexpr PrivateField<&ScavengerExpedition::_hoursOnMoon> kScavengerField<struct HoursOnMoon>{};
        template <>
        constexpr PrivateField<&ScavengerExpedition::_pClock> kScavengerField<struct Clock>{};
    } // namespace

    /**
     * @struct ScavengerGameModeDevEntries
     * @brief `ScavengerGameModeComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct ScavengerGameModeDevEntries final : DevEntryExtension<ScavengerGameModeDevEntries, ScavengerGameModeComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Scavenger.CrewSteps", Tooltip = "Areas between crew member 0 and crew member 1; -1 without a path" )
        optional<int32> findCrewSteps() const
        {
            if ( getExpedition().has_value() == false || getExpedition()->findCrewMember( 1 ) == nullptr )
                return nullopt;
            return getTarget().computeCrewSteps( ScavengerGameModeComponent::kPlayer, 1 );
        }
        FUNCTION( Watch = "Scavenger.Quota", Tooltip = "Quota of this cycle" )
        optional<int32> findQuota() const { return getExpedition().transformWith( getTarget(), &ScavengerGameModeComponent::getQuota ); }
        FUNCTION( Watch = "Scavenger.Fulfilled", Tooltip = "Credits sold towards the quota" )
        optional<int32> findFulfilled() const { return getExpedition().transformWith( getTarget(), &ScavengerGameModeComponent::getFulfilled ); }
        FUNCTION( Watch = "Scavenger.DaysLeft", Tooltip = "Days before the deadline day" )
        optional<int32> findDaysLeft() const { return getExpedition().transformWith( getTarget(), &ScavengerGameModeComponent::getDaysLeft ); }
        FUNCTION( Watch = "Scavenger.ShipValue", Tooltip = "Value of the scrap on the ship" )
        optional<int32> findShipValue() const { return getExpedition().transformWith( getTarget(), &ScavengerGameModeComponent::getShipValue ); }
        FUNCTION( Watch = "Scavenger.Credits", Tooltip = "Credits of the crew" )
        optional<int32> findCredits() const { return getExpedition().transformWith( getTarget(), &ScavengerGameModeComponent::getCredits ); }
        FUNCTION( Watch = "Scavenger.GroundScrap", Tooltip = "Scrap left on the moon" )
        optional<int32> findGroundScrapCount() const { return getExpedition().has_value() ? optional<int32>{ ReflectedMethod<int32()>::call( getTarget(), "getGroundScrapCount" ) } : nullopt; }
        FUNCTION( Watch = "Scavenger.Threats", Tooltip = "Threats on the moon" )
        int32 getThreatCount() const { return static_cast<int32>( getTarget().getThreats().size() ); }
        FUNCTION( Watch = "Scavenger.PlayerInShip", Tooltip = "1 while crew member 0 is in the ship" )
        optional<bool> findPlayerInShip() const { return getExpedition().has_value() ? optional<bool>{ ReflectedMethod<bool()>::call( getTarget(), "isPlayerInShip" ) } : nullopt; }
        FUNCTION( Watch = "Scavenger.Carried", Tooltip = "Scrap in the hands of the crew" )
        optional<int32> findCarried() const { return getExpedition().has_value() ? optional<int32>{ ReflectedMethod<int32()>::call( getTarget(), "countCarried" ) } : nullopt; }
        FUNCTION( Watch = "Scavenger.OpenDoors", Tooltip = "Security doors that are open" )
        optional<int32> findOpenDoorCount() const { return getExpedition().transformWith( *this, &ScavengerGameModeDevEntries::getOpenDoorCount ); }
        FUNCTION( Watch = "Scavenger.LightOn", Tooltip = "1 while crew member 0 has the flashlight on" )
        optional<bool> findPlayerLightOn() const { return getExpedition().transformWith( *this, &ScavengerGameModeDevEntries::isPlayerLightOn ); }
        FUNCTION( Watch = "Scavenger.Warned", Tooltip = "Living crew who remember a warning about a threat" )
        optional<int32> findWarned() const { return getExpedition().has_value() ? optional<int32>{ ReflectedMethod<int32()>::call( getTarget(), "countWarned" ) } : nullopt; }
        FUNCTION( Watch = "Scavenger.PlayerWarningSteps", Tooltip = "Areas between crew member 0 and the warned threat; no value without a warning" )
        optional<int32> findPlayerWarningSteps() const
        {
            if ( getExpedition().has_value() == false )
                return nullopt;
            return getExpedition()->computeWarningSteps( ScavengerGameModeComponent::kPlayer );
        }
        FUNCTION( Watch = "Scavenger.Noise", Tooltip = "Sounds that threats can still hear" )
        int32 getNoiseCount() const { return static_cast<int32>( kScavengerField<NoiseValue>.read( getTarget() ).size() ); }
        FUNCTION( Watch = "Scavenger.Weather", Tooltip = "Weather id of the current moon; empty before the first landing" )
        hashed_string getWeather() const
        {
            const GameStateComponent* const pState = GameStateComponent::findOnOwner( getTarget() );
            return pState != nullptr ? pState->getWeather().getCurrent() : hashed_string{};
        }
        FUNCTION( Watch = "Scavenger.ScrapPercent", Tooltip = "Scrap value scale of the weather in percent" )
        int32 getScrapPercent() const { return getTarget().computeWeatherPercent( ScavengerExpedition::getScrapValueWeatherName() ); }
        FUNCTION( Watch = "Scavenger.PlayerHealth", Tooltip = "Health of crew member 0" )
        optional<float32> findPlayerHealth() const { return getExpedition().transformWith( *this, &ScavengerGameModeDevEntries::getPlayerHealth ); }
        FUNCTION( Watch = "Scavenger.AliveCrew", Tooltip = "Living crew members" )
        optional<int32> findAliveCrew() const { return getExpedition().transformWith( *this, &ScavengerGameModeDevEntries::getAliveCrew ); }
        FUNCTION( Watch = "Scavenger.PlayerSpeedScale", Tooltip = "Walk speed scale of crew member 0 under the carried weight" )
        optional<float32> findPlayerSpeedScale() const { return getExpedition().transformWith( *this, &ScavengerGameModeDevEntries::getPlayerSpeedScale ); }
        FUNCTION( Watch = "Scavenger.Fine", Tooltip = "Credits paid for the dead at the last departure that had a fine" )
        int32 getFine() const { return kScavengerField<Fine>.read( getTarget() ); }
        FUNCTION( Watch = "Scavenger.ThreatKills", Tooltip = "Threats the crew killed this match" )
        int32 getThreatKillCount() const { return kScavengerField<ThreatKillCount>.read( getTarget() ); }
        FUNCTION( Watch = "Scavenger.ThreatFrozen", Tooltip = "1 while the first threat of the type (key) stands still because someone watches it; no value without such a threat" )
        optional<bool> findThreatFrozen( const hashed_string& typeID ) const
        {
            const ScavengerThreat* const pThreat = VectorUtil::findBy<&ScavengerThreat::_entryID>( getTarget().getThreats(), typeID );
            if ( pThreat == nullptr )
                return nullopt;
            return pThreat->isFrozen( *kScavengerField<Catalog>.read( getTarget() )->findThreat( typeID ), getTarget().getExpedition() );
        }

        // ---- 개발 명령 ----
        [[nodiscard]] FUNCTION( DevCommand = "scavenger.goto", Tooltip = "Put a crew member in an area of the moon (ship, outside, entrance, room1 ...), past locked doors" )
        bool placeCrew( int32 player, const hashed_string& areaID )
        {
            return getTarget().isAcceptingInput() && kScavengerField<Expedition>.edit( getTarget() ).value( SW_FUNCTION_SIGNATURE ).placeCrew( player, areaID );
        }
        [[nodiscard]] FUNCTION( DevCommand = "scavenger.spawnthreat", Tooltip = "Put a threat of the catalog in an area of the moon" )
        bool spawnThreat( const hashed_string& typeID, const hashed_string& areaID )
        {
            if ( getTarget().isAcceptingInput() == false || kScavengerField<Catalog>.read( getTarget() )->findThreat( typeID ) == nullptr )
                return false;
            const bool bArea = kScavengerField<Expedition>.edit( getTarget() ).value( SW_FUNCTION_SIGNATURE ).getFacility().getGraph().findArea( areaID ) != nullptr; // 궤도의 지도는 비어 있다
            if ( bArea == false || areaID == ScavengerFacility::getShipAreaID() )
                return false;
            ReflectedMethod<void( const hashed_string&, const hashed_string&, uint32, bool )>::call( getTarget(), "addThreat", typeID, areaID, 0, areaID != ScavengerFacility::getOutsideAreaID() ); // 감독의 번호는 1 부터라 0 은 사라져도 감독의 셈을 바꾸지 않는다
            return true;
        }
        [[nodiscard]] FUNCTION( DevCommand = "scavenger.hurt", Tooltip = "Take health from a crew member" )
        bool hurtCrew( int32 player, float32 damage )
        {
            return getTarget().isAcceptingInput() && kScavengerField<Expedition>.edit( getTarget() ).value( SW_FUNCTION_SIGNATURE ).applyDamage( player, damage ) > 0.0f;
        }
        [[nodiscard]] FUNCTION( DevCommand = "scavenger.skiptohour", Tooltip = "Move the day on the moon forward to an hour before the automatic departure" )
        bool skipToHour( float32 hour )
        {
            if ( getTarget().isAcceptingInput() == false )
                return false;
            ScavengerExpedition&   expedition = kScavengerField<Expedition>.edit( getTarget() ).value( SW_FUNCTION_SIGNATURE );
            const ScavengerDayDef& day        = kScavengerField<Catalog>.read( getTarget() )->getDaySettings();
            const bool             bForward   = day._arrivalHour + expedition.getHoursOnMoon() < hour && hour < day._departHour;
            if ( expedition.getPhase() != ScavengerPhase::Landed || bForward == false )
                return false;
            kScavengerField<HoursOnMoon>.edit( expedition ) = hour - day._arrivalHour;
            kScavengerField<Clock>.read( expedition )->advanceToHour( hour );
            return true;
        }

    private:
        const optional<ScavengerExpedition>& getExpedition() const { return kScavengerField<Expedition>.read( getTarget() ); }
        int32                                getOpenDoorCount() const { return getTarget().getExpedition().getFacility().getOpenDoorCount(); }
        /** @brief 승무원 0 의 손전등이 켜졌으면 true 입니다. */
        bool isPlayerLightOn() const
        {
            const ScavengerExpedition::CrewMember* const pPlayer = getTarget().getExpedition().findCrewMember( ScavengerGameModeComponent::kPlayer );
            return pPlayer != nullptr && pPlayer->_bLightOn == SW_TRUE;
        }
        float32 getPlayerHealth() const
        {
            return getTarget().getExpedition().findCrewMember( ScavengerGameModeComponent::kPlayer )->_healthStateMachine.getHealth(); // 승무원은 한 명 이상이다(`ScavengerExpedition::make`)
        }
        int32   getAliveCrew() const { return getTarget().getExpedition().countAlive(); }
        float32 getPlayerSpeedScale() const
        {
            return getTarget().getExpedition().findCrewMember( ScavengerGameModeComponent::kPlayer )->_carry.computeSpeedScale();
        }
    };
} // namespace sw

#include "ScavengerGameModeDevEntries.cpp.gen.inl"
