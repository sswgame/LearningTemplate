#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/Component/AdventureGameModeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLogComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kAdventureField{};
        template <>
        constexpr PrivateField<&AdventureGameModeComponent::_graph> kAdventureField<struct Graph>{};
        template <>
        constexpr PrivateField<&AdventureGameModeComponent::_worldMap> kAdventureField<struct WorldMap>{};
        template <>
        constexpr PrivateField<&AdventureGameModeComponent::_elements> kAdventureField<struct Elements>{};
        template <>
        constexpr PrivateField<&AdventureGameModeComponent::_campaign> kAdventureField<struct Campaign>{};
        template <>
        constexpr PrivateField<&AdventureGameModeComponent::_orbReward> kAdventureField<struct OrbReward>{};
        template <>
        constexpr PrivateField<&AdventureGameModeComponent::_fallCount> kAdventureField<struct FallCount>{};
        template <>
        constexpr PrivateField<&AdventureGameModeComponent::_villagers> kAdventureField<struct Villagers>{};
        template <>
        constexpr PrivateField<&AdventureGameModeComponent::_currentRegion> kAdventureField<struct CurrentRegion>{};
    } // namespace

    /**
     * @struct AdventureGameModeDevEntries
     * @brief `AdventureGameModeComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct AdventureGameModeDevEntries final : DevEntryExtension<AdventureGameModeDevEntries, AdventureGameModeComponent>
    {
        REFLECT_BODY();

        /** @brief 개발 명령의 입구입니다. 쓰러졌는지는 명령의 성공 · 실패가 아니라 감시 값으로 본다. */
        FUNCTION( DevCommand = "adventure.hurt", Tooltip = "Damage the player by this many quarter hearts" )
        void hurtPlayer( int32 quarters ) { (void)getTarget().applyPlayerDamage( quarters ); }
        FUNCTION( Watch = "Adventure.MapAreas", Tooltip = "Rooms of the area graph shown on the map" )
        int32 getDiscoveredAreaCount() const
        {
            int32 discoveredCount = 0;
            for ( const AreaDef& area : kAdventureField<Graph>.read( getTarget() ).getAreas() )
            {
                if ( kAdventureField<Graph>.read( getTarget() ).isDiscovered( area._id ) )
                    ++discoveredCount;
            }
            return discoveredCount;
        }
        FUNCTION( Watch = "Adventure.Orbs", Tooltip = "Shrine orbs not yet exchanged for a heart container" )
        int32 getOrbCount() const { return kAdventureField<WorldMap>.read( getTarget() ).has_value() ? kAdventureField<WorldMap>.read( getTarget() )->getOrbCount() : 0; }
        FUNCTION( Watch = "Adventure.BurningCells", Tooltip = "Cells of the grass patch that are burning" )
        int32 getBurningCount() const { return kAdventureField<Elements>.read( getTarget() ).has_value() ? kAdventureField<Elements>.read( getTarget() )->countBurning() : 0; }
        FUNCTION( Watch = "Adventure.PlayerX", Tooltip = "Adventure player plane X (m)" )
        float32 getPlayerX() const { return getTarget().getPlayerPosition()._x; }
        FUNCTION( Watch = "Adventure.PlayerZ", Tooltip = "Adventure player plane Z (m)" )
        float32 getPlayerZ() const { return getTarget().getPlayerPosition()._y; }
        FUNCTION( Watch = "Adventure.Health", Tooltip = "Adventure player health in quarter hearts" )
        int32 getHealthQuarters() const { return getCampaign().getVitals().computeHealthQuarters(); }
        FUNCTION( Watch = "Adventure.Hearts", Tooltip = "Adventure player heart containers" )
        int32 getHeartCount() const { return getCampaign().getVitals().getHeartCount(); }
        FUNCTION( Watch = "Adventure.Stamina", Tooltip = "Adventure player stamina left" )
        float32 getStamina() const { return getCampaign().getVitals().getStamina(); }
        FUNCTION( Watch = "Adventure.StaminaMax", Tooltip = "Adventure player stamina wheel size, vessels included" )
        float32 getStaminaMax() const { return getCampaign().getVitals().getStaminaMax(); }
        FUNCTION( Watch = "Adventure.Altitude", Tooltip = "Height of the player above the ground (m): climbing, updrafts, gliding, ceilings" )
        float32 getAltitude() const { return getTarget().getRelicState().getAltitude(); }
        FUNCTION( Watch = "Adventure.Gliding", Tooltip = "1 while an updraft or the glide after it holds the player in the air" )
        int32 getGlidingValue() const { return getTarget().getRelicState().isGliding() ? 1 : 0; }
        FUNCTION( Watch = "Adventure.OrbReward", Tooltip = "Vessel the shrine orbs are exchanged for at a camp" )
        optional<string> getOrbRewardName() const { return string( EnumNameCache::getEnumName( kAdventureField<OrbReward>.read( getTarget() ) ) ); }
        FUNCTION( Watch = "Adventure.Falls", Tooltip = "Times the adventure player fell this game" )
        int32 getFallCount() const { return kAdventureField<FallCount>.read( getTarget() ); }
        FUNCTION( Watch = "Adventure.Power", Tooltip = "Selected relic power" )
        optional<string> getPowerName() const { return string( EnumNameCache::getEnumName( getTarget().getRelicState().getPower() ) ); }
        FUNCTION( Watch = "Adventure.Mask", Tooltip = "Mask worn by the player" )
        optional<string> getMaskName() const { return string( EnumNameCache::getEnumName( getTarget().getRelicState().getMask() ) ); }
        FUNCTION( Watch = "Adventure.HeldProp", Tooltip = "Id of the prop the magnet holds (empty: none)" )
        optional<string> getHeldPropName() const { return string( getTarget().getRelicState().getHeldProp().c_str() ); }
        FUNCTION( Watch = "Adventure.FrozenProp", Tooltip = "Id of the prop stopped in time (empty: none)" )
        optional<string> getFrozenPropName() const { return string( getTarget().getRelicState().getFrozenProp().c_str() ); }
        FUNCTION( Watch = "Adventure.PropX", Tooltip = "Plane X (m) of the prop given as key" )
        optional<float32> findPropX( const hashed_string& propID ) const
        {
            const AdventurePropState* const pProp = getTarget().getRelicState().findProp( propID );
            if ( pProp == nullptr )
                return nullopt;
            return pProp->_position._x;
        }
        FUNCTION( Watch = "Adventure.NpcX", Tooltip = "Plane X (m) of the villager given as key at the current time of day" )
        optional<float32> findNPCPositionX( const hashed_string& npcID ) const
        {
            const optional<int32> villagerIndex = kAdventureField<Villagers>.read( getTarget() ).findNPCIndex( npcID );
            if ( villagerIndex.has_value() == false )
                return nullopt;
            return getTarget().computeVillagerPosition( *villagerIndex )._x;
        }
        FUNCTION( Watch = "Adventure.PropsBroken", Tooltip = "Rocks and ice pillars broken by bombs" )
        int32 getBrokenPropCount() const { return getTarget().getRelicState().getBrokenCount(); }
        FUNCTION( Watch = "Adventure.Pillars", Tooltip = "Ice pillars standing on water" )
        int32 getPillarCount() const { return getTarget().getRelicState().countPillar(); }
        FUNCTION( Watch = "Adventure.Riding", Tooltip = "1 while riding an attached device" )
        int32 getRidingValue() const { return getTarget().getRelicState().isRiding() ? 1 : 0; }
        FUNCTION( Watch = "Adventure.Copies", Tooltip = "Objects summoned by copying" )
        int32 getCopyCount() const { return getTarget().getRelicState().getCopyCount(); }
        FUNCTION( Watch = "Adventure.High", Tooltip = "1 while above a ceiling" )
        int32 getHighValue() const { return getTarget().getRelicState().isHigh() ? 1 : 0; }
        FUNCTION( Watch = "Adventure.SurfCharges", Tooltip = "Shield surfs left before the shield wears out" )
        int32 getSurfCharges() const { return getTarget().getRelicState().getSurfCharges(); }
        FUNCTION( Watch = "Adventure.Night", Tooltip = "1 during the night half of the day" )
        int32 getNightValue() const { return getTarget().getRelicState().isNight( getTarget().getRelicRules() ) ? 1 : 0; }
        FUNCTION( Watch = "Adventure.Day", Tooltip = "Day of the current time loop, from 0" )
        int32 getDay() const { return getTarget().getRelicState().getDay(); }
        FUNCTION( Watch = "Adventure.Loops", Tooltip = "Times the days ran out and the world returned to the first day" )
        int32 getLoopCount() const { return getTarget().getRelicState().getLoopCount(); }
        FUNCTION( Watch = "Adventure.Storm", Tooltip = "1 while the storm song holds" )
        int32 getStormValue() const { return getTarget().getRelicState().isStorming() ? 1 : 0; }
        FUNCTION( Watch = "Adventure.Sparks", Tooltip = "1 while sparks warn that lightning will strike the carried metal" )
        int32 getSparkValue() const { return getTarget().getRelicState().isSparking() ? 1 : 0; }
        FUNCTION( Watch = "Adventure.World", Tooltip = "World layer the adventure player is in (Light, Shadow)" )
        optional<string> getWorldLayerName() const { return string( EnumNameCache::getEnumName( getTarget().getShadowWorld().getLayer() ) ); }
        FUNCTION( Watch = "Adventure.Transformed", Tooltip = "1 while the player entered the shadow world without the charm and cannot use powers" )
        int32 getTransformedValue() const { return getTarget().getShadowWorld().isTransformed() ? 1 : 0; }
        FUNCTION( Watch = "Adventure.ReturnPortal", Tooltip = "1 while the mirror left a portal back into the shadow world" )
        int32 getReturnPortalValue() const { return getTarget().getShadowWorld().hasReturnPortal() ? 1 : 0; }
        FUNCTION( Watch = "Adventure.Fragments", Tooltip = "Shadow world fragments collected this game" )
        int32 getCollectedFragmentCount() const { return getTarget().getShadowWorld().getFragmentCount(); }
        /** @brief 지금 지역 id 입니다. 디렉터는 씬에 하나라 씬에 둘이면 값이 없다(번호가 작은 쪽을 고르지 않는다, `findUnique`). */
        FUNCTION( Watch = "Adventure.Region", Tooltip = "Region id the adventure player stands in" )
        optional<string> findUniqueCurrentRegion() const
        {
            if ( isUniqueInScene() == false )
                return nullopt;
            return string( kAdventureField<CurrentRegion>.read( getTarget() ).c_str() );
        }
        /** @brief 쓰러진 뒤 일어설 지역 id 입니다. 씬에 디렉터가 둘이면 값이 없다(`findUniqueCurrentRegion` 과 같다). */
        FUNCTION( Watch = "Adventure.Respawn", Tooltip = "Region id the adventure player rises in after a fall" )
        optional<string> findUniqueRespawnRegion() const
        {
            if ( isUniqueInScene() == false )
                return nullopt;
            return string( getTarget().getRespawnRegion().c_str() );
        }

    private:
        const AdventureCampaign& getCampaign() const { return kAdventureField<Campaign>.read( getTarget() ); }
        /** @brief 씬의 디렉터가 이것 하나뿐이면 true 입니다(둘이면 `findUnique` 가 오류를 남긴다). */
        bool isUniqueInScene() const
        {
            const GameObjectManager* const pManager = getTarget().findManager();
            return pManager != nullptr && pManager->getComponentRegistry().findUnique<AdventureGameModeComponent>() == &getTarget();
        }
    };
} // namespace sw

#include "AdventureGameModeDevEntries.cpp.gen.inl"
