#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Action/ExtractionRaid/Component/ExtractionRaidGameModeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kExtractionRaidField{};
        template <>
        constexpr PrivateField<&ExtractionRaidGameModeComponent::_run> kExtractionRaidField<struct Run>{};
    } // namespace

    /**
     * @struct ExtractionRaidGameModeDevEntries
     * @brief `ExtractionRaidGameModeComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct ExtractionRaidGameModeDevEntries final : DevEntryExtension<ExtractionRaidGameModeDevEntries, ExtractionRaidGameModeComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "ExtractionRaid.Phase", Tooltip = "ExtractionRaidPhase name: Base, Raid or Settled" )
        optional<ExtractionRaidPhase> findPhase() const { return getRun().transform( &ExtractionRaidRun::getPhase ); }
        FUNCTION( Watch = "ExtractionRaid.Result", Tooltip = "ExtractionRaidResult name: why the raid ended" )
        optional<ExtractionRaidResult> findResult() const { return getRun().transform( &ExtractionRaidRun::getResult ); }
        FUNCTION( Watch = "ExtractionRaid.PlayerHealth", Tooltip = "Player health" )
        optional<float32> findPlayerHealth() const
        {
            return getRun().transform( []( const ExtractionRaidRun& run )
            { return run.getPlayer()._health.getHealth(); } );
        }
        FUNCTION( Watch = "ExtractionRaid.PlayerX", Tooltip = "Player position x" )
        optional<float32> findPlayerX() const
        {
            return getRun().transform( []( const ExtractionRaidRun& run )
            { return run.getPosition()._x; } );
        }
        FUNCTION( Watch = "ExtractionRaid.PlayerZ", Tooltip = "Player position z" )
        optional<float32> findPlayerZ() const
        {
            return getRun().transform( []( const ExtractionRaidRun& run )
            { return run.getPosition()._y; } );
        }
        FUNCTION( Watch = "ExtractionRaid.BleedCount", Tooltip = "Bleed stacks on the player" )
        optional<int32> findBleedCount() const
        {
            return getRun().transform( []( const ExtractionRaidRun& run )
            { return run.getPlayer()._bleedCount; } );
        }
        FUNCTION( Watch = "ExtractionRaid.ArmorTier", Tooltip = "Tier of the armor worn in the equipment slot (0: none)" )
        optional<int32> findArmorTier() const { return getRun().transform( &ExtractionRaidRun::computeArmorTier ); }
        FUNCTION( Watch = "ExtractionRaid.BagItems", Tooltip = "Items carried in the raid bag" )
        optional<int32> findBagItemCount() const
        {
            return getRun().transform( []( const ExtractionRaidRun& run )
            { return run.getStash().countBagItems(); } );
        }
        FUNCTION( Watch = "ExtractionRaid.StashItems", Tooltip = "Items kept in the stash" )
        optional<int32> findStashItemCount() const
        {
            return getRun().transform( []( const ExtractionRaidRun& run )
            { return run.getStash().countVaultItems(); } );
        }
        FUNCTION( Watch = "ExtractionRaid.VisibleBots", Tooltip = "Living bots inside the player's vision cone or near radius" )
        optional<int32> findVisibleBotCount() const { return getRun().transform( &ExtractionRaidRun::countVisibleBots ); }
        FUNCTION( Watch = "ExtractionRaid.LivingBots", Tooltip = "Bots still standing" )
        optional<int32> findLivingBotCount() const { return getRun().transform( &ExtractionRaidRun::countLivingBots ); }
        FUNCTION( Watch = "ExtractionRaid.Shots", Tooltip = "Rounds the player fired in this raid" )
        optional<int32> findShotCount() const { return getRun().transform( &ExtractionRaidRun::getShotCount ); }
        FUNCTION( Watch = "ExtractionRaid.BlockedShots", Tooltip = "Player rounds stopped by a bot's armor in this raid" )
        optional<int32> findBlockedShotCount() const { return getRun().transform( &ExtractionRaidRun::getBlockedCount ); }
        FUNCTION( Watch = "ExtractionRaid.RaidTimeLeft", Tooltip = "Seconds left to extract (0 in the base)" )
        optional<float32> findRaidTimeLeft() const { return getRun().transform( &ExtractionRaidRun::getRaidTimeLeft ); }
        FUNCTION( Watch = "ExtractionRaid.KeptItems", Tooltip = "Items the settlement moved into the stash" )
        optional<int32> findKeptItemCount() const
        {
            return getRun().transform( []( const ExtractionRaidRun& run )
            { return run.getSettlement()._keptCount; } );
        }
        FUNCTION( Watch = "ExtractionRaid.LostItems", Tooltip = "Items the settlement lost" )
        optional<int32> findLostItemCount() const
        {
            return getRun().transform( []( const ExtractionRaidRun& run )
            { return run.getSettlement()._lostCount; } );
        }
        FUNCTION( Watch = "ExtractionRaid.Cursor", Tooltip = "Selected stash slot, or slot count + counter offer number" )
        optional<int32> findCursor() const { return getRun().transform( &ExtractionRaidRun::getCursor ); }
        FUNCTION( Watch = "ExtractionRaid.Money", Tooltip = "Balance in the counter shop's currency" )
        optional<int64> findMoney() const { return getRun().transform( &ExtractionRaidRun::computeMoney ); }
        FUNCTION( Watch = "ExtractionRaid.QuestsDone", Tooltip = "Counter orders completed" )
        optional<int32> findCompletedQuestCount() const { return getRun().transform( &ExtractionRaidRun::countCompletedQuests ); }
        FUNCTION( Watch = "ExtractionRaid.WeaponTier", Tooltip = "Tier of the gun worn in the equipment slot (0: the starting gun)" )
        optional<int32> findWeaponTier() const { return getRun().transform( &ExtractionRaidRun::computeWeaponTier ); }
        // 시나리오 · 확인용 — 자리 잡기와 긴 싸움을 건너뛴다. 판정은 평소 규칙 그대로다.
        FUNCTION( DevCommand = "extractionraid.place", Tooltip = "Put the player at x, z" )
        void placePlayer( float32 x, float32 z )
        {
            if ( ReflectedMethod<bool()>::call( getTarget(), "isMatchInProgress" ) )
                ReflectedMethod<ExtractionRaidRun&()>::call( getTarget(), "requireRun" ).placePlayer( float2{ x, z } );
        }
        FUNCTION( DevCommand = "extractionraid.face", Tooltip = "Turn the player toward the direction x, z" )
        void facePlayer( float32 x, float32 z )
        {
            if ( ReflectedMethod<bool()>::call( getTarget(), "isMatchInProgress" ) )
                ReflectedMethod<ExtractionRaidRun&()>::call( getTarget(), "requireRun" ).facePlayer( float2{ x, z } );
        }
        FUNCTION( DevCommand = "extractionraid.hurt", Tooltip = "Deal this much damage to the player" )
        void hurtPlayer( int32 damage )
        {
            if ( ReflectedMethod<bool()>::call( getTarget(), "isMatchInProgress" ) )
                ReflectedMethod<ExtractionRaidRun&()>::call( getTarget(), "requireRun" ).hurtPlayer( static_cast<float32>( damage ) );
        }
        FUNCTION( DevCommand = "extractionraid.clock", Tooltip = "Set the seconds left to extract" )
        void setRaidClock( int32 remainingSeconds )
        {
            if ( ReflectedMethod<bool()>::call( getTarget(), "isMatchInProgress" ) && remainingSeconds > 0 )
                ReflectedMethod<ExtractionRaidRun&()>::call( getTarget(), "requireRun" ).setRaidClock( Duration::fromSeconds( remainingSeconds ) );
        }
        FUNCTION( DevCommand = "extractionraid.reset_stash", Tooltip = "Empty the stash, the bag, the money and the orders, hand out the supplies again and write the stash file" )
        void resetStash()
        {
            if ( ReflectedMethod<bool()>::call( getTarget(), "isMatchInProgress" ) == false )
                return;
            optional<ExtractionRaidRun> run = ReflectedMethod<optional<ExtractionRaidRun>()>::call( getTarget(), "makeEmptyRun" );
            if ( run.has_value() == false )
                return;
            kExtractionRaidField<Run>.edit( getTarget() ).emplace( std::move( *run ) );
            PlayerStatsSubsystem::resetProgress( getTarget(), getTarget().getRun().getStash().getAccount() );
        }

    private:
        const optional<ExtractionRaidRun>& getRun() const { return kExtractionRaidField<Run>.read( getTarget() ); }
    };
} // namespace sw

#include "ExtractionRaidGameModeDevEntries.cpp.gen.inl"
