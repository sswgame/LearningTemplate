#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Action/SeaVoyage/Component/SeaVoyageGameModeComponent.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kSeaVoyageField{};
        template <>
        constexpr PrivateField<&SeaVoyageGameModeComponent::_sailTrim> kSeaVoyageField<struct SailTrim>{};
        template <>
        constexpr PrivateField<&SeaVoyageGameModeComponent::_simulation> kSeaVoyageField<struct Simulation>{};
        template <>
        constexpr PrivateField<&SeaVoyageGameModeComponent::_session> kSeaVoyageField<struct Session>{};
        template <>
        constexpr PrivateField<&SeaVoyageSimulation::_arrShip> kSeaVoyageField<struct Ships>{};
    } // namespace

    /**
     * @struct SeaVoyageGameModeDevEntries
     * @brief `SeaVoyageGameModeComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct SeaVoyageGameModeDevEntries final : DevEntryExtension<SeaVoyageGameModeDevEntries, SeaVoyageGameModeComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "SeaVoyage.Hits", Tooltip = "Cannon balls that hit the enemy ship" )
        optional<int32> findHitCount() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<int32>{ getTarget().getSimulation().getHitCount() };
        }
        FUNCTION( Watch = "SeaVoyage.EnemyHull", Tooltip = "Remaining hull of the enemy ship (1 = intact)" )
        optional<float32> findEnemyHull() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<float32>{ getTarget().getSimulation().getShip( SeaVoyageSimulation::kEnemyShip ).computeHull() };
        }
        FUNCTION( Watch = "SeaVoyage.PlayerFlood", Tooltip = "Average water in the player ship (0..1)" )
        optional<float32> findPlayerFlood() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<float32>{ getTarget().getSimulation().getShip( SeaVoyageSimulation::kPlayerShip ).computeFlood() };
        }
        FUNCTION( Watch = "SeaVoyage.Charted", Tooltip = "Sites already on the sea chart" )
        optional<int32> findChartedCount() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<int32>{ getTarget().getSimulation().getChartedCount() };
        }
        FUNCTION( Watch = "SeaVoyage.Boarding", Tooltip = "1 while crews fight on one deck" )
        optional<int32> findBoarding() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<int32>{ getTarget().getSimulation().isBoarding() ? 1 : 0 };
        }
        FUNCTION( Watch = "SeaVoyage.Gold", Tooltip = "Gold salvaged from wrecks" )
        optional<int32> findGold() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<int32>{ getTarget().getSimulation().getGold() };
        }
        FUNCTION( Watch = "SeaVoyage.InPort", Tooltip = "1 while the player ship is inside a harbour" )
        optional<int32> findInPort() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<int32>{ getTarget().getSimulation().isInPort() ? 1 : 0 };
        }
        FUNCTION( Watch = "SeaVoyage.Docks", Tooltip = "Times the ship was repaired in a harbour" )
        optional<int32> findDockCount() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<int32>{ getTarget().getSimulation().getDockCount() };
        }
        FUNCTION( Watch = "SeaVoyage.Upgrades", Tooltip = "Ship upgrades bought in harbours" )
        optional<int32> findUpgradeCount() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<int32>{ getTarget().getSimulation().getUpgradeCount() };
        }
        FUNCTION( Watch = "SeaVoyage.Fish", Tooltip = "Fish caught from the deck" )
        optional<int32> findFishCount() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<int32>{ getTarget().getSimulation().getFishCount() };
        }
        FUNCTION( Watch = "SeaVoyage.Biting", Tooltip = "1 while a fish is on the hook and can be pulled" )
        optional<int32> findBiting() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<int32>{ getTarget().getSimulation().isBiting() ? 1 : 0 };
        }
        FUNCTION( Watch = "SeaVoyage.DeckForward", Tooltip = "Player position along the deck toward the bow, in metres" )
        optional<float32> findDeckForward() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<float32>{ getTarget().getSimulation().getPlayer()._deck._y };
        }
        FUNCTION( Watch = "SeaVoyage.Depth", Tooltip = "Sea depth under the player ship, in metres" )
        optional<float32> findDepth() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<float32>{ getTarget().getSimulation().computeDepth( getTarget().getSimulation().getShip( SeaVoyageSimulation::kPlayerShip )._pose._position ) };
        }
        FUNCTION( Watch = "SeaVoyage.SailTrim", Tooltip = "How far the sail boom is let out (0 hauled in, 1 let out)" )
        float32 getSailTrim() const { return kSeaVoyageField<SailTrim>.read( getTarget() ); }
        FUNCTION( Watch = "SeaVoyage.Grounded", Tooltip = "1 while the player ship sits on a shoal" )
        optional<int32> findGrounded() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<int32>{ getTarget().getSimulation().isAground( SeaVoyageSimulation::kPlayerShip ) ? 1 : 0 };
        }
        FUNCTION( Watch = "SeaVoyage.PlayerHealth", Tooltip = "Health of the player on deck" )
        optional<float32> findPlayerHealth() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<float32>{ getTarget().getSimulation().getPlayer()._health };
        }
        FUNCTION( Watch = "SeaVoyage.PlayerDeck", Tooltip = "Ship whose deck the player stands on (0 own, 1 enemy after boarding it)" )
        optional<int32> findPlayerDeck() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<int32>{ getTarget().getSimulation().getPlayerDeck() };
        }
        FUNCTION( Watch = "SeaVoyage.Diving", Tooltip = "1 while the player dives" )
        optional<int32> findDiving() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return optional<int32>{ getTarget().getSimulation().isDiving() ? 1 : 0 };
        }
        FUNCTION( Watch = "SeaVoyageNet.SnapshotTick", Tooltip = "Tick of the last ship state received from the host (no value on the host or in a solo match)" )
        optional<int32> findNetSnapshotTick() const
        {
            const SeaVoyageSnapshot* const pSnapshot = kSeaVoyageField<Session>.read( getTarget() ).findRemote();
            return pSnapshot != nullptr ? optional<int32>{ static_cast<int32>( pSnapshot->_tick ) } : nullopt;
        }
        [[nodiscard]] FUNCTION( DevCommand = "seavoyage.flood", Tooltip = "Fill every section of the player ship with water (0..1)" )
        bool devFlood( float32 water )
        {
            if ( ReflectedMethod<bool()>::call( getTarget(), "isMatchInProgress" ) == false )
                return false;
            for ( float32& section : kSeaVoyageField<Ships>.edit( kSeaVoyageField<Simulation>.edit( getTarget() ) )[SeaVoyageSimulation::kPlayerShip]._arrWater )
            {
                section = MathUtil::saturate( water );
            }
            return true;
        }
    };
} // namespace sw

#include "SeaVoyageGameModeDevEntries.cpp.gen.inl"
