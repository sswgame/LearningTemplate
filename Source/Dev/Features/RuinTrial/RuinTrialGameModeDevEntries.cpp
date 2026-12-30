#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Action/RuinTrial/Component/RuinTrialGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Action/RuinTrial/RuinTrialCatalog.h"

#include "Foundation/Reflection/ReflectedFieldRead.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kRuinTrialField{};
        template <>
        constexpr PrivateField<&RuinTrialGameModeComponent::_encounter> kRuinTrialField<struct Encounter>{};
        template <>
        constexpr PrivateField<&RuinTrialGameModeComponent::_pCatalog> kRuinTrialField<struct Catalog>{};

        template <typename T>
        optional<T> makeOptionalWhen( bool bCondition, T value )
        {
            return bCondition ? optional<T>{ value } : nullopt;
        }
    } // namespace

    /**
     * @struct RuinTrialGameModeDevEntries
     * @brief `RuinTrialGameModeComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct RuinTrialGameModeDevEntries final : DevEntryExtension<RuinTrialGameModeDevEntries, RuinTrialGameModeComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "RuinTrial.Phase", Tooltip = "RuinTrialPhase name" )
        optional<RuinTrialPhase> findStage() const { return makeOptionalWhen( getTarget().isEncounterOpen(), getTarget().getEncounter().getPhase() ); }
        FUNCTION( Watch = "RuinTrial.Cue", Tooltip = "RuinTrialCue name of the standoff" )
        optional<RuinTrialCue> findCue() const { return makeOptionalWhen( getTarget().isEncounterOpen(), getTarget().getEncounter().getCue() ); }
        FUNCTION( Watch = "RuinTrial.Gear", Tooltip = "Chosen gear index" )
        optional<int32> findGear() const { return makeOptionalWhen<int32>( getTarget().isStarted(), getTarget().getGear() ); }
        FUNCTION( Watch = "RuinTrial.PlayerHealth", Tooltip = "Player health ratio, 0 to 1" )
        optional<float32> findPlayerHealth() const { return makeOptionalWhen( getTarget().isEncounterOpen(), getTarget().getEncounter().getPlayerHealth().getHealthRatio() ); }
        FUNCTION( Watch = "RuinTrial.BossHealth", Tooltip = "Giant health ratio, 0 to 1" )
        optional<float32> findBossHealth() const { return makeOptionalWhen( getTarget().isEncounterOpen(), getTarget().getEncounter().getBossHealth().getHealthRatio() ); }
        FUNCTION( Watch = "RuinTrial.BossWindup", Tooltip = "Seconds until the giant's telegraphed blow lands (0: no blow coming)" )
        optional<float32> findBossWindup() const { return makeOptionalWhen( getTarget().isEncounterOpen(), getTarget().getEncounter().getBossWindup() ); }
        FUNCTION( Watch = "RuinTrial.Parries", Tooltip = "Blows parried in this run" )
        optional<int32> findParries() const { return makeOptionalWhen( getTarget().isEncounterOpen(), getTarget().getEncounter().getStats()._parries ); }
        FUNCTION( Watch = "RuinTrial.CounterMove", Tooltip = "CounterMove that answers the perilous blow coming at the player (None: no such blow)" )
        optional<CounterMove> findCounterMove() const { return makeOptionalWhen( getTarget().isEncounterOpen(), getTarget().getEncounter().findCounterMove() ); }
        FUNCTION( Watch = "RuinTrial.Counters", Tooltip = "Perilous blows answered with their counter move in this run" )
        optional<int32> findCounters() const { return makeOptionalWhen( getTarget().isEncounterOpen(), getTarget().getEncounter().getStats()._counters ); }
        FUNCTION( Watch = "RuinTrial.GuardCounters", Tooltip = "Guard counters landed in this run" )
        optional<int32> findGuardCounters() const { return makeOptionalWhen( getTarget().isEncounterOpen(), getTarget().getEncounter().getStats()._guardCounters ); }
        FUNCTION( Watch = "RuinTrial.Criticals", Tooltip = "Hits landed on a poise-broken target in this run" )
        optional<int32> findCriticals() const { return makeOptionalWhen( getTarget().isEncounterOpen(), getTarget().getEncounter().getStats()._criticals ); }
        FUNCTION( Watch = "RuinTrial.PlayerX", Tooltip = "Player position x" )
        optional<float32> findPlayerX() const { return makeOptionalWhen( getTarget().isEncounterOpen(), getTarget().getEncounter().getPosition()._x ); }
        FUNCTION( Watch = "RuinTrial.PlayerZ", Tooltip = "Player position z" )
        optional<float32> findPlayerZ() const { return makeOptionalWhen( getTarget().isEncounterOpen(), getTarget().getEncounter().getPosition()._y ); }
        FUNCTION( Watch = "RuinTrial.WindX", Tooltip = "Guiding wind direction x" )
        optional<float32> findWindX() const { return makeOptionalWhen( getTarget().isEncounterOpen(), getTarget().getEncounter().computeWind()._x ); }
        FUNCTION( Watch = "RuinTrial.Ash", Tooltip = "Ash the player carries" )
        optional<int32> findAsh() const { return makeOptionalWhen( getTarget().isEncounterOpen(), getTarget().getEncounter().getAsh() ); }
        FUNCTION( Watch = "RuinTrial.Stain", Tooltip = "1 while a bloodstain waits to be recovered" )
        optional<int32> findStain() const { return makeOptionalWhen<int32>( getTarget().isEncounterOpen(), getTarget().getEncounter().hasStain() ? 1 : 0 ); }
        FUNCTION( Watch = "RuinTrial.Mounted", Tooltip = "1 while the player rides" )
        optional<int32> findMounted() const { return makeOptionalWhen<int32>( getTarget().isEncounterOpen(), getTarget().getEncounter().isMounted() ? 1 : 0 ); }
        FUNCTION( Watch = "RuinTrial.Climbing", Tooltip = "1 while the player climbs" )
        optional<int32> findClimbing() const { return makeOptionalWhen<int32>( getTarget().isEncounterOpen(), getTarget().getEncounter().isClimbing() ? 1 : 0 ); }
        FUNCTION( Watch = "RuinTrial.Stance", Tooltip = "Index of the current stance" )
        optional<int32> findStance() const { return makeOptionalWhen( getTarget().isEncounterOpen(), getTarget().getEncounter().getStance() ); }
        FUNCTION( Watch = "RuinTrial.Transformed", Tooltip = "1 while the player is transformed" )
        optional<int32> findTransformed() const { return makeOptionalWhen<int32>( getTarget().isEncounterOpen(), getTarget().getEncounter().isTransformed() ? 1 : 0 ); }
        FUNCTION( Watch = "RuinTrial.Clones", Tooltip = "Player clones still fighting" )
        optional<int32> findClones() const { return makeOptionalWhen( getTarget().isEncounterOpen(), getTarget().getEncounter().countClones() ); }
        FUNCTION( Watch = "RuinTrial.Immobilized", Tooltip = "1 while the giant is held in place" )
        optional<int32> findImmobilized() const { return makeOptionalWhen<int32>( getTarget().isEncounterOpen(), getTarget().getEncounter().isBossImmobilized() ? 1 : 0 ); }
        FUNCTION( Watch = "RuinTrial.Messages", Tooltip = "Player messages in the level" )
        optional<int32> findMessages() const { return makeOptionalWhen( getTarget().isEncounterOpen(), static_cast<int32>( getTarget().getEncounter().getMessages().size() ) ); }
        FUNCTION( Watch = "RuinTrial.Kills", Tooltip = "Foes killed in this run" )
        optional<int32> findKills() const { return makeOptionalWhen( getTarget().isEncounterOpen(), getTarget().getEncounter().getStats()._kills ); }
        FUNCTION( Watch = "RuinTrial.Rolls", Tooltip = "Dodge rolls in this run" )
        optional<int32> findRolls() const { return makeOptionalWhen( getTarget().isEncounterOpen(), getTarget().getEncounter().getStats()._rolls ); }
        FUNCTION( Watch = "RuinTrial.Summons", Tooltip = "Allies summoned in this run" )
        optional<int32> findSummons() const { return makeOptionalWhen( getTarget().isEncounterOpen(), getTarget().getEncounter().getStats()._summons ); }
        FUNCTION( Watch = "RuinTrial.Invasions", Tooltip = "Invasions in this run" )
        optional<int32> findInvasions() const { return makeOptionalWhen( getTarget().isEncounterOpen(), getTarget().getEncounter().getStats()._invasions ); }
        FUNCTION( Watch = "RuinTrial.Deaths", Tooltip = "Player deaths in this run" )
        optional<int32> findDeaths() const { return makeOptionalWhen( getTarget().isEncounterOpen(), getTarget().getEncounter().getStats()._deaths ); }
        FUNCTION( Watch = "RuinTrial.Revives", Tooltip = "Player revives in this run" )
        optional<int32> findRevives() const { return makeOptionalWhen( getTarget().isEncounterOpen(), getTarget().getEncounter().getStats()._revives ); }
        FUNCTION( Watch = "RuinTrial.Dismounts", Tooltip = "Times a heavy hit threw the player off the mount in this run" )
        optional<int32> findDismounts() const { return makeOptionalWhen( getTarget().isEncounterOpen(), getTarget().getEncounter().getStats()._dismounts ); }
        FUNCTION( Watch = "RuinTrial.Flasks", Tooltip = "Healing flasks left in this life" )
        optional<int32> findFlasks() const { return makeOptionalWhen( getTarget().isEncounterOpen(), getTarget().getEncounter().getFlasks() ); }
        FUNCTION( Watch = "RuinTrial.Recoveries", Tooltip = "Bloodstains recovered in this run" )
        optional<int32> findRecoveries() const { return makeOptionalWhen( getTarget().isEncounterOpen(), getTarget().getEncounter().getStats()._recoveries ); }
        FUNCTION( Watch = "RuinTrial.StandoffWins", Tooltip = "Standoffs won in this run" )
        optional<int32> findStandoffWins() const { return makeOptionalWhen( getTarget().isEncounterOpen(), getTarget().getEncounter().getStats()._standoffWins ); }
        FUNCTION( Watch = "RuinTrial.Terrified", Tooltip = "Foes sent fleeing" )
        optional<int32> findTerrified() const { return makeOptionalWhen( getTarget().isEncounterOpen(), getTarget().getEncounter().getStats()._terrified ); }
        FUNCTION( Watch = "RuinTrial.Climbs", Tooltip = "Climbs finished in this run" )
        optional<int32> findClimbs() const { return makeOptionalWhen( getTarget().isEncounterOpen(), getTarget().getEncounter().getStats()._climbs ); }
        FUNCTION( Watch = "RuinTrial.Monochrome", Tooltip = "1 while the picture is black and white" )
        optional<int32> findMonochrome() const { return makeOptionalWhen<int32>( getTarget().isStarted(), ReflectedFieldRead::read<bool>( getTarget(), "_bMonochrome" ) ? 1 : 0 ); }
        // 시나리오 · 확인용 — 자리 잡기와 긴 싸움을 건너뛴다. 판정은 평소 규칙 그대로다.
        FUNCTION( DevCommand = "ruintrial.boss", Tooltip = "Put the player next to the giant: 0 in front, 1 behind" )
        void placeByBoss( int32 bBehind )
        {
            if ( getTarget().isEncounterOpen() )
                kRuinTrialField<Encounter>.edit( getTarget() ).placeByBoss( bBehind != 0 );
        }
        FUNCTION( DevCommand = "ruintrial.foe", Tooltip = "Put the player next to the foe with this index" )
        void placeByFoe( int32 foeIndex )
        {
            if ( getTarget().isEncounterOpen() )
                kRuinTrialField<Encounter>.edit( getTarget() ).placeByFoe( foeIndex );
        }
        FUNCTION( DevCommand = "ruintrial.sign", Tooltip = "Put the player on the summon sign" )
        void placeBySummonSign( int32 /*unused*/ )
        {
            if ( getTarget().isEncounterOpen() )
                kRuinTrialField<Encounter>.edit( getTarget() ).placePlayer( float2{ kRuinTrialField<Catalog>.read( getTarget() )->getSummon()._x, kRuinTrialField<Catalog>.read( getTarget() )->getSummon()._z } );
        }
        FUNCTION( DevCommand = "ruintrial.weaken", Tooltip = "Cut giant health down to this percent" )
        void weakenBoss( int32 percent )
        {
            if ( getTarget().isEncounterOpen() )
                kRuinTrialField<Encounter>.edit( getTarget() ).weakenBoss( static_cast<float32>( percent ) / constant::ratio::kPercent<float32> );
        }
        FUNCTION( DevCommand = "ruintrial.hurt", Tooltip = "Deal this much damage to the player" )
        void hurtPlayer( int32 damage )
        {
            if ( getTarget().isEncounterOpen() )
                kRuinTrialField<Encounter>.edit( getTarget() ).hurtPlayer( static_cast<float32>( damage ) );
        }
        FUNCTION( DevCommand = "ruintrial.focus", Tooltip = "Fill the focus gauge" )
        void fillFocus( int32 /*unused*/ )
        {
            if ( getTarget().isEncounterOpen() )
                kRuinTrialField<Encounter>.edit( getTarget() ).fillFocus();
        }
    };
} // namespace sw

#include "RuinTrialGameModeDevEntries.cpp.gen.inl"
