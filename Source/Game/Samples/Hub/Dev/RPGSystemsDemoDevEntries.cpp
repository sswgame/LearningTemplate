#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Samples/Hub/FeatureDemo/RPGSystemsDemoComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kRPGField{};
        template <>
        constexpr PrivateField<&RPGSystemsDemoComponent::_liveRules> kRPGField<struct LiveRules>{};
        template <>
        constexpr PrivateField<&RPGSystemsDemoComponent::_storyRules> kRPGField<struct StoryRuleSet>{};
        template <>
        constexpr PrivateField<&RPGSystemsDemoComponent::_jobRules> kRPGField<struct JobRules>{};
        template <>
        constexpr PrivateField<&RPGSystemsDemoComponent::_passiveRules> kRPGField<struct PassiveRuleSet>{};
        template <>
        constexpr PrivateField<&RPGSystemsDemoComponent::_listWornPassive> kRPGField<struct WornPassives>{};
        template <>
        constexpr PrivateField<&RPGSystemsDemoComponent::_banner> kRPGField<struct Banner>{};
        template <>
        constexpr PrivateField<&RPGSystemsDemoComponent::_listOptionDef> kRPGField<struct OptionDefs>{};
        template <>
        constexpr PrivateField<&RPGSystemsDemoComponent::_optionCount> kRPGField<struct OptionCount>{};
        template <>
        constexpr PrivateField<&RPGSystemsDemoComponent::_fullBurstDuration> kRPGField<struct FullBurstDuration>{};
        template <>
        constexpr PrivateField<&RPGSystemsDemoComponent::_pChart> kRPGField<struct Chart>{};
        template <>
        constexpr PrivateField<&RPGSystemsDemoComponent::_live> kRPGField<struct Live>{};
        template <>
        constexpr PrivateField<&RPGSystemsDemoComponent::_story> kRPGField<struct Story>{};
        template <>
        constexpr PrivateField<&RPGSystemsDemoComponent::_job> kRPGField<struct Job>{};
        template <>
        constexpr PrivateField<&RPGSystemsDemoComponent::_passive> kRPGField<struct Passive>{};
        template <>
        constexpr PrivateField<&RPGSystemsDemoComponent::_draw> kRPGField<struct Draw>{};
        template <>
        constexpr PrivateField<&RPGSystemsDemoComponent::_listRoll> kRPGField<struct Rolls>{};
        template <>
        constexpr PrivateField<&RPGSystemsDemoComponent::_optionRandom> kRPGField<struct OptionRandom>{};
        template <>
        constexpr PrivateField<&RPGSystemsDemoComponent::_burst> kRPGField<struct Burst>{};
        template <>
        constexpr PrivateField<&RPGSystemsDemoComponent::_cover> kRPGField<struct Cover>{};
        template <>
        constexpr PrivateField<&RPGSystemsDemoComponent::_aura> kRPGField<struct Aura>{};
        template <>
        constexpr PrivateField<&RPGSystemsDemoComponent::_lastReaction> kRPGField<struct LastReaction>{};
        template <>
        constexpr PrivateField<&RPGSystemsDemoComponent::_idleTotal> kRPGField<struct IdleTotal>{};
    } // namespace

    /**
     * @struct RPGSystemsDemoDevEntries
     * @brief `RPGSystemsDemoComponent` 의 개발 명령 · 감시 값입니다. 시연은 이 명령으로만 움직인다.
     */
    REFLECT()
    struct RPGSystemsDemoDevEntries final : DevEntryExtension<RPGSystemsDemoDevEntries, RPGSystemsDemoComponent>
    {
        REFLECT_BODY();

        // ---- 주기 진행 ----
        FUNCTION( DevCommand = "rpg.day", Tooltip = "Advance the daily reset to a day number" )
        void advanceDay( int32 day ) { editLive().advanceDay( getLiveRules(), day ); }
        [[nodiscard]] FUNCTION( DevCommand = "rpg.spend", Tooltip = "Spend one of a daily or weekly allowance" )
        bool spend( const hashed_string& id ) { return editLive().trySpend( getLiveRules(), id, 1 ); }
        FUNCTION( DevCommand = "rpg.stat", Tooltip = "Add to a mission stat" )
        void addStat( const hashed_string& stat, int32 amount ) { editLive().addStat( getLiveRules(), stat, amount ); }
        [[nodiscard]] FUNCTION( DevCommand = "rpg.claim", Tooltip = "Claim a finished mission" )
        bool claim( const hashed_string& id ) { return editLive().tryClaim( getLiveRules(), id ); }
        [[nodiscard]] FUNCTION( DevCommand = "rpg.attend", Tooltip = "Check in for today" )
        bool claimDailyCheckIn() { return editLive().tryClaimDailyCheckIn( getLiveRules() ).has_value(); }
        FUNCTION( DevCommand = "rpg.idle", Tooltip = "Claim the idle reward at a unix time in seconds" )
        void claimIdleReward( int32 unixSeconds ) { kRPGField<IdleTotal>.edit( getTarget() ) += editLive().claimIdle( getLiveRules(), unixSeconds ); }

        // ---- 챕터 · 직업 · 패시브 ----
        [[nodiscard]] FUNCTION( DevCommand = "rpg.hero", Tooltip = "Switch the played character" )
        bool switchHero( const hashed_string& id ) { return kRPGField<Story>.edit( getTarget() ).switchTo( getStoryRules(), id ); }
        [[nodiscard]] FUNCTION( DevCommand = "rpg.chapter", Tooltip = "Finish the played character's next chapter" )
        bool finishChapter() { return kRPGField<Story>.edit( getTarget() ).completeChapter( getStoryRules() ).has_value(); }
        [[nodiscard]] FUNCTION( DevCommand = "rpg.chat", Tooltip = "Play the next party chat of the whole party" )
        bool playChat()
        {
            vector<hashed_string> listParty;
            for ( const StoryCharacterDef& character : getStoryRules()._listCharacter )
            {
                listParty.push_back( character._id );
            }
            return kRPGField<Story>.edit( getTarget() ).playPartyChat( getStoryRules(), listParty ).has_value();
        }
        [[nodiscard]] FUNCTION( DevCommand = "rpg.job", Tooltip = "Set the main job" )
        bool setMainJob( const hashed_string& id ) { return kRPGField<Job>.edit( getTarget() ).setMainJob( kRPGField<JobRules>.read( getTarget() ), id ); }
        [[nodiscard]] FUNCTION( DevCommand = "rpg.subjob", Tooltip = "Set the sub job" )
        bool setSecondaryJob( const hashed_string& id ) { return kRPGField<Job>.edit( getTarget() ).setSecondaryJob( kRPGField<JobRules>.read( getTarget() ), id ); }
        FUNCTION( DevCommand = "rpg.joblevel", Tooltip = "Add levels to the main job" )
        void addJobLevel( int32 levels ) { kRPGField<Job>.edit( getTarget() ).addLevel( levels ); }
        FUNCTION( DevCommand = "rpg.battle", Tooltip = "Finish a battle with the worn gear passives" )
        void finishBattle() { kRPGField<Passive>.edit( getTarget() ).finishBattle( getPassiveRules(), kRPGField<WornPassives>.read( getTarget() ) ); }
        [[nodiscard]] FUNCTION( DevCommand = "rpg.equip", Tooltip = "Equip a learned passive within the cost budget" )
        bool equipPassive( const hashed_string& id ) { return kRPGField<Passive>.edit( getTarget() ).equip( getPassiveRules(), id ); }

        // ---- 뽑기 · 부옵션 · 속성 · 분대 ----
        [[nodiscard]] FUNCTION( DevCommand = "rpg.draw", Tooltip = "Draw once from the banner (server roll in an online game)" )
        bool draw() { return kRPGField<Draw>.edit( getTarget() ).draw( kRPGField<Banner>.read( getTarget() ) ).has_value(); }
        FUNCTION( DevCommand = "rpg.reroll", Tooltip = "Reroll the gear options, keeping the first locked ones" )
        void reroll( int32 lockedCount )
        {
            ItemOptionDef::reroll( kRPGField<OptionDefs>.read( getTarget() ), kRPGField<OptionCount>.read( getTarget() ), lockedCount, kRPGField<OptionRandom>.edit( getTarget() ), kRPGField<Rolls>.edit( getTarget() ) );
        }
        FUNCTION( DevCommand = "rpg.element", Tooltip = "Hit the target with an element; reports the reaction" )
        void hitElement( const hashed_string& element )
        { kRPGField<LastReaction>.edit( getTarget() ) = kRPGField<Chart>.read( getTarget() )->applyElement( kRPGField<Aura>.edit( getTarget() ), element )._reaction; }
        [[nodiscard]] FUNCTION( DevCommand = "rpg.burst", Tooltip = "Use a squad burst stage (1, 2, 3 in order)" )
        bool burst( int32 stage ) { return kRPGField<Burst>.edit( getTarget() ).tryBurst( stage, kRPGField<FullBurstDuration>.read( getTarget() ) ); }
        FUNCTION( DevCommand = "rpg.fire", Tooltip = "1 leaves cover and fires, 0 takes cover" )
        void setFiring( int32 firing ) { kRPGField<Cover>.edit( getTarget() )._bFiring = firing != 0; }
        FUNCTION( DevCommand = "rpg.damage", Tooltip = "Damage the squad member or the cover in front" )
        void damageCover( int32 damage ) { kRPGField<Cover>.edit( getTarget() ).takeDamage( damage ); }

        // ---- 감시 값 ----
        FUNCTION( Watch = "RPG.Remaining", Tooltip = "Remaining count of an allowance" )
        int32 getRemaining( const hashed_string& id ) const { return getLive().getRemaining( getLiveRules(), id ); }
        FUNCTION( Watch = "RPG.Mission", Tooltip = "Progress of a mission this period" )
        int32 getMissionProgress( const hashed_string& id ) const { return getLive().getMissionProgress( id ); }
        FUNCTION( Watch = "RPG.HasTitle", Tooltip = "1 when the title is held" )
        int32 hasTitle( const hashed_string& id ) const { return getLive().hasTitle( id ) ? 1 : 0; }
        FUNCTION( Watch = "RPG.Attendance", Tooltip = "Cumulative check-in days" )
        int32 getCheckInCount() const { return getLive().getCheckInCount(); }
        FUNCTION( Watch = "RPG.Idle", Tooltip = "Idle reward collected in total" )
        int32 getIdleTotal() const { return kRPGField<IdleTotal>.read( getTarget() ); }
        FUNCTION( Watch = "RPG.Chapters", Tooltip = "Chapters a character finished" )
        int32 getChapters( const hashed_string& id ) const { return kRPGField<Story>.read( getTarget() ).getCompletedCount( id ); }
        FUNCTION( Watch = "RPG.JobLevel", Tooltip = "Level of a job" )
        int32 getJobLevel( const hashed_string& id ) const { return kRPGField<Job>.read( getTarget() ).getLevel( id ); }
        FUNCTION( Watch = "RPG.PassiveCost", Tooltip = "Cost used by the equipped passives" )
        int32 getPassiveCost() const { return kRPGField<Passive>.read( getTarget() ).computeUsedCost( getPassiveRules() ); }
        FUNCTION( Watch = "RPG.Owned", Tooltip = "Copies drawn of an entry" )
        int32 getOwned( const hashed_string& id ) const { return kRPGField<Draw>.read( getTarget() ).getOwnedCount( id ); }
        FUNCTION( Watch = "RPG.Breakthrough", Tooltip = "Breakthrough level of an entry from duplicates" )
        int32 getLimitBreakLevel( const hashed_string& id ) const { return kRPGField<Draw>.read( getTarget() ).getLimitBreakLevel( kRPGField<Banner>.read( getTarget() ), id ); }
        FUNCTION( Watch = "RPG.OptionValue", Tooltip = "Value of a rolled gear option (0 when absent)" )
        int32 getOptionValue( const hashed_string& id ) const
        {
            const RolledOption* const pOption = VectorUtil::findBy<&RolledOption::_id>( kRPGField<Rolls>.read( getTarget() ), id );
            return pOption != nullptr ? pOption->_value : 0;
        }
        FUNCTION( Watch = "RPG.Reaction", Tooltip = "1 when the last element hit caused this reaction" )
        int32 isLastReaction( const hashed_string& id ) const { return kRPGField<LastReaction>.read( getTarget() ) == id ? 1 : 0; }
        FUNCTION( Watch = "RPG.BurstStage", Tooltip = "Current squad burst stage" )
        int32 getBurstPhase() const { return kRPGField<Burst>.read( getTarget() ).getStage(); }
        FUNCTION( Watch = "RPG.FullBurst", Tooltip = "1 while full burst is on" )
        int32 getFullBurst() const { return kRPGField<Burst>.read( getTarget() ).isFullBurst() ? 1 : 0; }
        FUNCTION( Watch = "RPG.CoverHP", Tooltip = "Cover hit points" )
        int32 getCoverHP() const { return kRPGField<Cover>.read( getTarget() )._coverHP; }
        FUNCTION( Watch = "RPG.MemberHP", Tooltip = "Squad member hit points" )
        int32 getMemberHP() const { return kRPGField<Cover>.read( getTarget() )._memberHP; }

    private:
        const PeriodicProgress&      getLive() const { return kRPGField<Live>.read( getTarget() ); }
        PeriodicProgress&            editLive() { return kRPGField<Live>.edit( getTarget() ); }
        const PeriodicProgressRules& getLiveRules() const { return kRPGField<LiveRules>.read( getTarget() ); }
        const StoryRules&            getStoryRules() const { return kRPGField<StoryRuleSet>.read( getTarget() ); }
        const PassiveRules&          getPassiveRules() const { return kRPGField<PassiveRuleSet>.read( getTarget() ); }
    };
} // namespace sw

#include "RPGSystemsDemoDevEntries.cpp.gen.inl"
