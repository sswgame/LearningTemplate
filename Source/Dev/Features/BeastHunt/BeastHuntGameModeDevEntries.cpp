#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Action/BeastHunt/Component/BeastHuntGameModeComponent.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kBeastHuntField{};
        template <>
        constexpr PrivateField<&BeastHuntGameModeComponent::_pCatalog> kBeastHuntField<struct Catalog>{};
        template <>
        constexpr PrivateField<&BeastHuntGameModeComponent::_encounter> kBeastHuntField<struct Encounter>{};
        template <>
        constexpr PrivateField<&BeastHuntGameModeComponent::_camp> kBeastHuntField<struct Camp>{};
        template <>
        constexpr PrivateField<&BeastHuntCamp::_huntCount> kBeastHuntField<struct HuntCount>{};
    } // namespace

    /**
     * @struct BeastHuntGameModeDevEntries
     * @brief `BeastHuntGameModeComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct BeastHuntGameModeDevEntries final : DevEntryExtension<BeastHuntGameModeDevEntries, BeastHuntGameModeComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "BeastHunt.Board", Tooltip = "1 while the camp board game is open" )
        optional<int32> findBoardOpen() const { return getTarget().isStarted() ? optional<int32>{ getTarget().isBoardOpen() ? 1 : 0 } : nullopt; }
        FUNCTION( Watch = "BeastHunt.BoardCursor", Tooltip = "Board cursor cell: row times size plus column" )
        optional<int32> findBoardCursor() const
        {
            return getTarget().isBoardOpen() ? optional<int32>{ getTarget().getBoard().getCursorY() * getCatalog()->getBoard()._size + getTarget().getBoard().getCursorX() } : nullopt;
        }
        FUNCTION( Watch = "BeastHunt.BoardSelected", Tooltip = "1 while a piece is picked" )
        optional<int32> findBoardSelected() const { return getTarget().isBoardOpen() ? optional<int32>{ getTarget().getBoard().findSelected().has_value() ? 1 : 0 } : nullopt; }
        FUNCTION( Watch = "BeastHunt.BoardTurns", Tooltip = "Finished board turns" )
        optional<int32> findBoardTurnCount() const { return getTarget().isBoardOpen() ? optional<int32>{ getTarget().getBoard().getTurnCount() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.Stage", Tooltip = "BeastHuntPhase name" )
        optional<BeastHuntPhase> findStage() const { return getTarget().isEncounterOpen() ? optional<BeastHuntPhase>{ getTarget().getEncounter().getPhase() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.Mood", Tooltip = "BeastHuntMonsterState name of the beast" )
        optional<BeastHuntMonsterState> findMood() const { return getTarget().isEncounterOpen() ? optional<BeastHuntMonsterState>{ getTarget().getEncounter().getMonsterState() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.Weapon", Tooltip = "Chosen weapon index" )
        optional<int32> findWeaponIndex() const { return getTarget().isStarted() ? optional<int32>{ getTarget().getBuild()._weapon } : nullopt; }
        FUNCTION( Watch = "BeastHunt.Loadout", Tooltip = "Chosen armor set index" )
        optional<int32> findLoadoutIndex() const { return getTarget().isStarted() ? optional<int32>{ getTarget().getBuild()._loadout } : nullopt; }
        FUNCTION( Watch = "BeastHunt.Meal", Tooltip = "Chosen meal index" )
        optional<int32> findMealIndex() const { return getTarget().isStarted() ? optional<int32>{ getTarget().getBuild()._meal } : nullopt; }
        FUNCTION( Watch = "BeastHunt.Members", Tooltip = "Hunter plus helpers" )
        optional<int32> findMembers() const { return getTarget().isStarted() ? optional<int32>{ getTarget().getBuild()._allies + 1 } : nullopt; }
        FUNCTION( Watch = "BeastHunt.QuarryMaxHealth", Tooltip = "Beast health after party scaling" )
        optional<float32> findMonsterMaxHealth() const { return getTarget().isEncounterOpen() ? optional<float32>{ getTarget().getEncounter().getMonsterHealth().getSettings()._maxHealth } : nullopt; }
        FUNCTION( Watch = "BeastHunt.QuarryHealth", Tooltip = "Beast health ratio, 0 to 1" )
        optional<float32> findMonsterHealth() const { return getTarget().isEncounterOpen() ? optional<float32>{ getTarget().getEncounter().getMonsterHealth().getHealthRatio() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.HunterMaxHealth", Tooltip = "Hunter max health with armor and meal" )
        optional<float32> findHunterMaxHealth() const { return getTarget().isEncounterOpen() ? optional<float32>{ getTarget().getEncounter().getHunterHealth().getSettings()._maxHealth } : nullopt; }
        FUNCTION( Watch = "BeastHunt.HunterHealth", Tooltip = "Hunter health ratio, 0 to 1" )
        optional<float32> findHunterHealth() const { return getTarget().isEncounterOpen() ? optional<float32>{ getTarget().getEncounter().getHunterHealth().getHealthRatio() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.AttackBonus", Tooltip = "Damage bonus from armor skills and meal" )
        optional<float32> findAttackBonus() const { return getTarget().isEncounterOpen() ? optional<float32>{ getTarget().getEncounter().getEffects().get( BeastHuntSkillEffect::Attack ) } : nullopt; }
        FUNCTION( Watch = "BeastHunt.Sharpness", Tooltip = "Sharpness points left" )
        optional<int32> findSharpness() const { return getTarget().isEncounterOpen() ? optional<int32>{ getTarget().getEncounter().getSharpness() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.Ammo", Tooltip = "Rounds in the magazine" )
        optional<int32> findAmmo() const { return getTarget().isEncounterOpen() ? optional<int32>{ getTarget().getEncounter().getAmmo() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.Reloads", Tooltip = "Finished reloads" )
        optional<int32> findReloadCount() const { return getTarget().isEncounterOpen() ? optional<int32>{ getTarget().getEncounter().getReloadCount() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.Sharpens", Tooltip = "Finished whetstone uses" )
        optional<int32> findSharpenCount() const { return getTarget().isEncounterOpen() ? optional<int32>{ getTarget().getEncounter().getSharpenCount() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.Bounces", Tooltip = "Hits that bounced off hard parts" )
        optional<int32> findBounceCount() const { return getTarget().isEncounterOpen() ? optional<int32>{ getTarget().getEncounter().getBounces() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.Broken", Tooltip = "Broken parts" )
        optional<int32> findBrokenCount() const { return getTarget().isEncounterOpen() ? optional<int32>{ getTarget().getEncounter().countBrokenParts() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.Severed", Tooltip = "Severed parts" )
        optional<int32> findSeveredCount() const { return getTarget().isEncounterOpen() ? optional<int32>{ getTarget().getEncounter().countSeveredParts() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.WoundBursts", Tooltip = "Wounds burst with a heavy hit" )
        optional<int32> findWoundBurstCount() const { return getTarget().isEncounterOpen() ? optional<int32>{ getTarget().getEncounter().getWoundBursts() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.Topples", Tooltip = "Times the beast was knocked down" )
        optional<int32> findToppleCount() const { return getTarget().isEncounterOpen() ? optional<int32>{ getTarget().getEncounter().getTopples() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.TrapCatches", Tooltip = "Times the beast stepped into a trap" )
        optional<int32> findTrapCatchCount() const { return getTarget().isEncounterOpen() ? optional<int32>{ getTarget().getEncounter().getTrapCatches() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.TurfWars", Tooltip = "Turf wars with the rival" )
        optional<int32> findTurfWarCount() const { return getTarget().isEncounterOpen() ? optional<int32>{ getTarget().getEncounter().getTurfWars() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.Flees", Tooltip = "Times the beast fled to its nest" )
        optional<int32> findFleeCount() const { return getTarget().isEncounterOpen() ? optional<int32>{ getTarget().getEncounter().getFlees() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.Sleeps", Tooltip = "Times the beast fell asleep" )
        optional<int32> findSleepCount() const { return getTarget().isEncounterOpen() ? optional<int32>{ getTarget().getEncounter().getSleeps() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.Rages", Tooltip = "Times the beast became enraged" )
        optional<int32> findRageCount() const { return getTarget().isEncounterOpen() ? optional<int32>{ getTarget().getEncounter().getRageCount() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.Faints", Tooltip = "Times the hunter fainted" )
        optional<int32> findFaintCount() const { return getTarget().isEncounterOpen() ? optional<int32>{ getTarget().getEncounter().getFaints() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.Carves", Tooltip = "Finished carves" )
        optional<int32> findCarveCount() const { return getTarget().isEncounterOpen() ? optional<int32>{ getTarget().getEncounter().getCarveCount() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.Haul", Tooltip = "Materials obtained" )
        optional<int32> findHaulCount() const { return getTarget().isEncounterOpen() ? optional<int32>{ static_cast<int32>( getTarget().getEncounter().getHaul().size() ) } : nullopt; }
        FUNCTION( Watch = "BeastHunt.Focusing", Tooltip = "1 while the hunter is in focus mode" )
        optional<int32> findFocusing() const { return getTarget().isEncounterOpen() ? optional<int32>{ getTarget().getEncounter().isFocusing() ? 1 : 0 } : nullopt; }
        FUNCTION( Watch = "BeastHunt.Wounds", Tooltip = "Open wounds on the beast" )
        optional<int32> findOpenWoundCount() const { return getTarget().isEncounterOpen() ? optional<int32>{ getTarget().getEncounter().countOpenWound() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.Hunts", Tooltip = "Hunts finished at this camp" )
        optional<int32> findHuntCount() const { return getTarget().isStarted() ? optional<int32>{ getTarget().getCamp().getHuntCount() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.MealReady", Tooltip = "1 when the chosen meal needs no cooking or is cooked" )
        optional<int32> findMealReady() const
        {
            if ( getTarget().isStarted() == false )
                return nullopt;
            return getTarget().getCamp().isMealReady( getCatalog()->getMeals()[static_cast<size_t>( getTarget().getBuild()._meal )] ) ? 1 : 0;
        }
        FUNCTION( Watch = "BeastHunt.Alerted", Tooltip = "1 once the beast has noticed the hunter" )
        optional<int32> findAlerted() const { return getTarget().isEncounterOpen() ? optional<int32>{ getTarget().getEncounter().isAlerted() ? 1 : 0 } : nullopt; }
        FUNCTION( Watch = "BeastHunt.Scans", Tooltip = "Times the detector was used" )
        optional<int32> findScanCount() const { return getTarget().isEncounterOpen() ? optional<int32>{ getTarget().getEncounter().getScanCount() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.WireTriggers", Tooltip = "Times the beast ran into a tripwire" )
        optional<int32> findWireTriggerCount() const { return getTarget().isEncounterOpen() ? optional<int32>{ getTarget().getEncounter().getWireTriggers() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.HeavyAmmo", Tooltip = "Shots left in the torn-off weapon" )
        optional<int32> findHeavyAmmo() const { return getTarget().isEncounterOpen() ? optional<int32>{ getTarget().getEncounter().getHeavyAmmo() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.HeavyShots", Tooltip = "Shots fired with torn-off weapons" )
        optional<int32> findHeavyShotCount() const { return getTarget().isEncounterOpen() ? optional<int32>{ getTarget().getEncounter().getHeavyShots() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.ElementProcs", Tooltip = "Element effects triggered on the beast" )
        optional<int32> findElementProcCount() const { return getTarget().isEncounterOpen() ? optional<int32>{ getTarget().getEncounter().getElementProcs() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.ElementThreshold", Tooltip = "Gauge the loaded element needs, rises with each trigger" )
        optional<float32> findElementThreshold() const { return getTarget().isEncounterOpen() ? optional<float32>{ getTarget().getEncounter().getElementThreshold() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.StunRemaining", Tooltip = "Seconds of stun left on the beast" )
        optional<float32> findStunRemaining() const { return getTarget().isEncounterOpen() ? optional<float32>{ getTarget().getEncounter().getStunRemaining() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.Diving", Tooltip = "1 while the hunter is under water" )
        optional<int32> findDiving() const { return getTarget().isEncounterOpen() ? optional<int32>{ getTarget().getEncounter().isDiving() ? 1 : 0 } : nullopt; }
        FUNCTION( Watch = "BeastHunt.Glides", Tooltip = "Times the hunter glided on the shield" )
        optional<int32> findGlideCount() const { return getTarget().isEncounterOpen() ? optional<int32>{ getTarget().getEncounter().getGlideCount() } : nullopt; }
        // 시나리오 · 확인용 — 자리 잡기와 긴 싸움을 건너뛴다. 판정은 평소 규칙 그대로다.
        FUNCTION( DevCommand = "beasthunt.stance", Tooltip = "Put the hunter next to the beast: 0 in front, 1 behind" )
        void placeHunterByMonster( int32 bBehind )
        {
            if ( getTarget().isEncounterOpen() )
                kBeastHuntField<Encounter>.edit( getTarget() ).placeHunter( bBehind != 0 ? HitZone::Back : HitZone::Front );
        }
        FUNCTION( DevCommand = "beasthunt.weaken", Tooltip = "Cut beast health down to this percent" )
        void weakenMonster( int32 percent )
        {
            if ( getTarget().isEncounterOpen() )
                kBeastHuntField<Encounter>.edit( getTarget() ).weaken( static_cast<float32>( percent ) / constant::ratio::kPercent<float32> );
        }
        FUNCTION( DevCommand = "beasthunt.place", Tooltip = "Move the beast to the arena point x z" )
        void placeMonster( int32 x, int32 z )
        {
            if ( getTarget().isEncounterOpen() )
                kBeastHuntField<Encounter>.edit( getTarget() ).placeQuarry( float2{ static_cast<float32>( x ), static_cast<float32>( z ) } );
        }
        FUNCTION( DevCommand = "beasthunt.hurt", Tooltip = "Hit the hunter for this much damage" )
        void hurtHunter( float32 damage )
        {
            if ( getTarget().isEncounterOpen() == false )
                return;
            const float32 hunterHealth = getTarget().getEncounter().getHunterHealth().getHealth();
            kBeastHuntField<Encounter>.edit( getTarget() ).hurtHunter( damage );
            ReflectedMethod<void( float32, float32, int32 )>::call( getTarget(), "settle", getTarget().getEncounter().getMonsterHealth().getHealth(), hunterHealth, ReflectedMethod<int32()>::call( getTarget(), "countRoars" ) );
        }
        FUNCTION( DevCommand = "beasthunt.season", Tooltip = "Pick the season index of the next hunt while preparing" )
        [[nodiscard]] bool chooseSeason( int32 season )
        {
            if ( getTarget().isPreparing() == false )
                return false;
            const bool bInRange = 0 <= season && season < static_cast<int32>( getCatalog()->getSeasons().size() );
            if ( bInRange )
                kBeastHuntField<HuntCount>.edit( kBeastHuntField<Camp>.edit( getTarget() ) ) = season;
            return bInRange;
        }
        FUNCTION( Watch = "BeastHunt.Potions", Tooltip = "Potions left" )
        optional<int32> findPotionCount() const { return getTarget().isEncounterOpen() ? optional<int32>{ getTarget().getEncounter().getPotions() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.Slow", Tooltip = "Seconds of slow left on the beast" )
        optional<float32> findSlowRemaining() const { return getTarget().isEncounterOpen() ? optional<float32>{ getTarget().getEncounter().getSlowRemaining() } : nullopt; }
        FUNCTION( Watch = "BeastHunt.Season", Tooltip = "Season index of the next hunt" )
        optional<int32> findSeason() const { return getTarget().isStarted() ? optional<int32>{ getTarget().getCamp().findSeasonIndex( *getCatalog() ) } : nullopt; }
        FUNCTION( Watch = "BeastHunt.BoardResult", Tooltip = "MatchResult name of the open board" )
        optional<MatchResult> findBoardResult() const { return getTarget().isBoardOpen() ? optional<MatchResult>{ getTarget().getBoard().getResult() } : nullopt; }

    private:
        const BoundAssetRef<BeastHuntCatalog>& getCatalog() const { return kBeastHuntField<Catalog>.read( getTarget() ); }
    };
} // namespace sw

#include "BeastHuntGameModeDevEntries.cpp.gen.inl"
