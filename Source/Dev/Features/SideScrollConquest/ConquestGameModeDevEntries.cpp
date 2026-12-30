#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Strategy/SideScrollConquest/Component/ConquestGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kConquestField{};
        template <>
        constexpr PrivateField<&ConquestGameModeComponent::_simulation> kConquestField<struct Simulation>{};
    } // namespace

    /**
     * @struct ConquestGameModeDevEntries
     * @brief `ConquestGameModeComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct ConquestGameModeDevEntries final : DevEntryExtension<ConquestGameModeDevEntries, ConquestGameModeComponent>
    {
        REFLECT_BODY();

        /** @brief 아래 감시 값은 판이 열리기 전이면 빈 값입니다(판이 아직 없다). */
        FUNCTION( Watch = "Conquest.Territory", Tooltip = "Sites the player owns" )
        optional<int32> findTerritory() const { return getSimulation().transform( &ConquestSimulation::computeTerritory ); }
        FUNCTION( Watch = "Conquest.Squad", Tooltip = "Soldiers in the commander's squad" )
        optional<int32> findSquadSize() const { return getSimulation().transform( &ConquestSimulation::getSquadSize ); }
        FUNCTION( Watch = "Conquest.CommanderX", Tooltip = "Commander X (m)" )
        optional<float32> findCommanderX() const { return getSimulation().transformWith( getTarget(), &ConquestGameModeComponent::getCommanderX ); }
        FUNCTION( Watch = "Conquest.Buildings", Tooltip = "Buildings the player has built (the start building counts)" )
        optional<int32> findBuildingCount() const
        {
            return getSimulation().transform( []( const ConquestSimulation& world )
            { return static_cast<int32>( world.getBuildings().size() ); } );
        }
        FUNCTION( Watch = "Conquest.FreeWorkers", Tooltip = "Workers of the owned sites not assigned to any building" )
        optional<int32> findFreeWorkers() const { return getSimulation().transform( &ConquestSimulation::computeFreeWorkers ); }
        FUNCTION( Watch = "Conquest.PopulationUsed", Tooltip = "Population of the player's soldiers, the ones in training included" )
        optional<int32> findPopulation() const { return getSimulation().transform( &ConquestSimulation::computePopulation ); }
        FUNCTION( Watch = "Conquest.PopulationMax", Tooltip = "Population cap of the player" )
        optional<int32> findPopulationCap() const { return getSimulation().transform( &ConquestSimulation::computePopulationCap ); }
        FUNCTION( Watch = "Conquest.Morale", Tooltip = "Soldiers fighting under the commander's morale bonus" )
        optional<int32> findMoraleBuffCount() const { return getSimulation().transform( &ConquestSimulation::computeMoraleBuffCount ); }
        FUNCTION( Watch = "Conquest.EnemyCount", Tooltip = "Enemy soldiers alive" )
        optional<int32> findEnemyCount() const
        {
            return getSimulation().transform( []( const ConquestSimulation& world )
            { return world.computeUnitCount( kEnemyTeam ); } );
        }
        FUNCTION( Watch = "Conquest.CommanderDown", Tooltip = "1 while the commander waits to respawn" )
        optional<bool> findCommanderDown() const
        {
            return getSimulation().transform( []( const ConquestSimulation& world )
            { return world.getCommander()._bAlive == SW_FALSE; } );
        }

    private:
        const optional<ConquestSimulation>& getSimulation() const { return kConquestField<Simulation>.read( getTarget() ); }
    };
} // namespace sw

#include "ConquestGameModeDevEntries.cpp.gen.inl"
