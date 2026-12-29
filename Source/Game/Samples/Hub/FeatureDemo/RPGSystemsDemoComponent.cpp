/**
 * @file RPGSystemsDemoComponent.cpp
 * @brief RPG 공용 규칙(주기 진행 · 챕터 · 직업 · 패시브 · 뽑기 · 부옵션 · 원소 반응 · 분대 버스트)의 시연입니다. 개발 명령 `rpg.*` 가 움직입니다.
 * @details 시나리오: `dev/game/automation/gameplay/rpg_systems.scenario.xml`(무대 maps/gameplay/rpg_systems).
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Character/Combat/Damage/ElementChart.h"
#include "Game/Framework/Runtime/Character/Combat/SquadBurst.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemOptionDef.h"
#include "Game/Framework/Runtime/Gameplay/Progression/GachaState.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/JobTree.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/PassiveLoadout.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PeriodicProgress.h"
#include "Game/Framework/Runtime/Gameplay/Progression/StoryRoster.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 규칙 데이터는 컴포넌트 칸이고 진행은 상태 칸이다(세이브 · 불러오기에 실린다). */
    REFLECT( Category = "FeatureDemo", DisplayName = "RPG Systems Demo", Tooltip = "Daily limits, chapters, jobs, passives, draws, reactions and squad burst driven by rpg.* dev commands" )
    class RPGSystemsDemoComponent : public GameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit RPGSystemsDemoComponent( GameObject& owner );
        ~RPGSystemsDemoComponent() override;

        // ---- 주기 진행 ----
        FUNCTION( DevCommand = "rpg.day", Tooltip = "Advance the daily reset to a day number" )
        void advanceDay( int32 day ) { _live.advanceDay( _liveRules, day ); }
        [[nodiscard]] FUNCTION( DevCommand = "rpg.spend", Tooltip = "Spend one of a daily or weekly allowance" )
        bool spend( const hashed_string& id ) { return _live.trySpend( _liveRules, id, 1 ); }
        FUNCTION( DevCommand = "rpg.stat", Tooltip = "Add to a mission stat" )
        void addStat( const hashed_string& stat, int32 amount ) { _live.addStat( _liveRules, stat, amount ); }
        [[nodiscard]] FUNCTION( DevCommand = "rpg.claim", Tooltip = "Claim a finished mission" )
        bool claim( const hashed_string& id ) { return _live.tryClaim( _liveRules, id ); }
        [[nodiscard]] FUNCTION( DevCommand = "rpg.attend", Tooltip = "Check in for today" )
        bool claimDailyCheckIn() { return _live.tryClaimDailyCheckIn( _liveRules ).has_value(); }
        FUNCTION( DevCommand = "rpg.idle", Tooltip = "Claim the idle reward at a unix time in seconds" )
        void claimIdleReward( int32 unixSeconds ) { _idleTotal += _live.claimIdle( _liveRules, unixSeconds ); }

        // ---- 챕터 · 직업 · 패시브 ----
        [[nodiscard]] FUNCTION( DevCommand = "rpg.hero", Tooltip = "Switch the played character" )
        bool switchHero( const hashed_string& id ) { return _story.switchTo( _storyRules, id ); }
        [[nodiscard]] FUNCTION( DevCommand = "rpg.chapter", Tooltip = "Finish the played character's next chapter" )
        bool finishChapter() { return _story.completeChapter( _storyRules ).has_value(); }
        [[nodiscard]] FUNCTION( DevCommand = "rpg.chat", Tooltip = "Play the next party chat of the whole party" )
        bool playChat();
        [[nodiscard]] FUNCTION( DevCommand = "rpg.job", Tooltip = "Set the main job" )
        bool setMainJob( const hashed_string& id ) { return _job.setMainJob( _jobRules, id ); }
        [[nodiscard]] FUNCTION( DevCommand = "rpg.subjob", Tooltip = "Set the sub job" )
        bool setSecondaryJob( const hashed_string& id ) { return _job.setSecondaryJob( _jobRules, id ); }
        FUNCTION( DevCommand = "rpg.joblevel", Tooltip = "Add levels to the main job" )
        void addJobLevel( int32 levels ) { _job.addLevel( levels ); }
        FUNCTION( DevCommand = "rpg.battle", Tooltip = "Finish a battle with the worn gear passives" )
        void finishBattle() { _passive.finishBattle( _passiveRules, _listWornPassive ); }
        [[nodiscard]] FUNCTION( DevCommand = "rpg.equip", Tooltip = "Equip a learned passive within the cost budget" )
        bool equipPassive( const hashed_string& id ) { return _passive.equip( _passiveRules, id ); }

        // ---- 뽑기 · 부옵션 · 속성 · 분대 ----
        [[nodiscard]] FUNCTION( DevCommand = "rpg.draw", Tooltip = "Draw once from the banner (server roll in an online game)" )
        bool draw() { return _draw.draw( _banner ).has_value(); }
        FUNCTION( DevCommand = "rpg.reroll", Tooltip = "Reroll the gear options, keeping the first locked ones" )
        void reroll( int32 lockedCount ) { ItemOptionDef::reroll( _listOptionDef, _optionCount, lockedCount, _optionRandom, _listRoll ); }
        FUNCTION( DevCommand = "rpg.element", Tooltip = "Hit the target with an element; reports the reaction" )
        void hitElement( const hashed_string& element ) { _lastReaction = _pChart->applyElement( _aura, element )._reaction; }
        [[nodiscard]] FUNCTION( DevCommand = "rpg.burst", Tooltip = "Use a squad burst stage (1, 2, 3 in order)" )
        bool burst( int32 stage ) { return _burst.tryBurst( stage, _fullBurstDuration ); }
        FUNCTION( DevCommand = "rpg.fire", Tooltip = "1 leaves cover and fires, 0 takes cover" )
        void setFiring( int32 firing ) { _cover._bFiring = firing != 0; }
        FUNCTION( DevCommand = "rpg.damage", Tooltip = "Damage the squad member or the cover in front" )
        void damageCover( int32 damage ) { _cover.takeDamage( damage ); }

        // ---- 감시 값 ----
        FUNCTION( Watch = "RPG.Remaining", Tooltip = "Remaining count of an allowance" )
        int32 getRemaining( const hashed_string& id ) const { return _live.getRemaining( _liveRules, id ); }
        FUNCTION( Watch = "RPG.Mission", Tooltip = "Progress of a mission this period" )
        int32 getMissionProgress( const hashed_string& id ) const { return _live.getMissionProgress( id ); }
        FUNCTION( Watch = "RPG.HasTitle", Tooltip = "1 when the title is held" )
        int32 hasTitle( const hashed_string& id ) const { return _live.hasTitle( id ) ? 1 : 0; }
        FUNCTION( Watch = "RPG.Attendance", Tooltip = "Cumulative check-in days" )
        int32 getCheckInCount() const { return _live.getCheckInCount(); }
        FUNCTION( Watch = "RPG.Idle", Tooltip = "Idle reward collected in total" )
        int32 getIdleTotal() const { return _idleTotal; }
        FUNCTION( Watch = "RPG.Chapters", Tooltip = "Chapters a character finished" )
        int32 getChapters( const hashed_string& id ) const { return _story.getCompletedCount( id ); }
        FUNCTION( Watch = "RPG.JobLevel", Tooltip = "Level of a job" )
        int32 getJobLevel( const hashed_string& id ) const { return _job.getLevel( id ); }
        FUNCTION( Watch = "RPG.PassiveCost", Tooltip = "Cost used by the equipped passives" )
        int32 getPassiveCost() const { return _passive.computeUsedCost( _passiveRules ); }
        FUNCTION( Watch = "RPG.Owned", Tooltip = "Copies drawn of an entry" )
        int32 getOwned( const hashed_string& id ) const { return _draw.getOwnedCount( id ); }
        FUNCTION( Watch = "RPG.Breakthrough", Tooltip = "Breakthrough level of an entry from duplicates" )
        int32 getLimitBreakLevel( const hashed_string& id ) const { return _draw.getLimitBreakLevel( _banner, id ); }
        FUNCTION( Watch = "RPG.OptionValue", Tooltip = "Value of a rolled gear option (0 when absent)" )
        int32 getOptionValue( const hashed_string& id ) const;
        FUNCTION( Watch = "RPG.Reaction", Tooltip = "1 when the last element hit caused this reaction" )
        int32 isLastReaction( const hashed_string& id ) const { return _lastReaction == id ? 1 : 0; }
        FUNCTION( Watch = "RPG.BurstStage", Tooltip = "Current squad burst stage" )
        int32 getBurstPhase() const { return _burst.getStage(); }
        FUNCTION( Watch = "RPG.FullBurst", Tooltip = "1 while full burst is on" )
        int32 getFullBurst() const { return _burst.isFullBurst() ? 1 : 0; }
        FUNCTION( Watch = "RPG.CoverHP", Tooltip = "Cover hit points" )
        int32 getCoverHP() const { return _cover._coverHP; }
        FUNCTION( Watch = "RPG.MemberHP", Tooltip = "Squad member hit points" )
        int32 getMemberHP() const { return _cover._memberHP; }

    protected:
        void               serializeGameState( StateIO& io ) override;
        [[nodiscard]] bool startGame() override;
        void               updateGame( GameSeconds frameTime ) override { _burst.update( frameTime ); }

    private:
        PROPERTY( Category = "RPG", DisplayName = "Live Rules" )
        PeriodicProgressRules _liveRules{};
        PROPERTY( Category = "RPG", DisplayName = "Story Rules" )
        StoryRules _storyRules{};
        PROPERTY( Category = "RPG", DisplayName = "Job Rules" )
        JobTreeRules _jobRules{};
        PROPERTY( Category = "RPG", DisplayName = "Passive Rules" )
        PassiveRules _passiveRules{};
        PROPERTY( Category = "RPG", DisplayName = "Worn Passives", Tooltip = "Passives the worn gear gives" )
        vector<hashed_string> _listWornPassive{};
        PROPERTY( Category = "RPG", DisplayName = "Banner" )
        DrawBannerDef _banner{};
        PROPERTY( Category = "RPG", DisplayName = "Option Pool" )
        vector<ItemOptionDef> _listOptionDef{};
        PROPERTY( Category = "RPG", DisplayName = "Option Count", Min = 1 )
        int32 _optionCount{ 2 };
        PROPERTY( Category = "RPG", DisplayName = "Element Chart", Tooltip = "Shared affinity table (required)" )
        AssetRef<ElementChart> _elementChart{};
        PROPERTY( Category = "RPG", DisplayName = "Full Burst", Units = s )
        Duration _fullBurstDuration{ Duration::fromSeconds( 10 ) };
        PROPERTY( Category = "RPG", DisplayName = "Seed", Min = 1 )
        uint32 _seed{ 7 };

        BoundAssetRef<ElementChart> _pChart{};

        PROPERTY( RuntimeState )
        PeriodicProgress _live{};
        PROPERTY( RuntimeState )
        StoryRoster _story{};
        PROPERTY( RuntimeState )
        JobTree _job{};
        PROPERTY( RuntimeState )
        PassiveLoadout _passive{};
        PROPERTY( RuntimeState )
        GachaState _draw{};
        PROPERTY( RuntimeState )
        vector<RolledOption> _listRoll{};
        PROPERTY( RuntimeState )
        DeterministicRandom32 _optionRandom{};
        PROPERTY( RuntimeState )
        SquadBurst _burst{};
        PROPERTY( RuntimeState )
        SquadCover _cover{};
        PROPERTY( RuntimeState )
        hashed_string _aura{};
        PROPERTY( RuntimeState )
        hashed_string _lastReaction{};
        PROPERTY( RuntimeState, Min = 0 )
        int32 _idleTotal{ 0 };
    };

    namespace
    {
        struct RPGSystemsDemoComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "FDRS" };
        };
    } // namespace

    RPGSystemsDemoComponent::RPGSystemsDemoComponent( GameObject& owner )
        : GameModeComponent{ owner }
    {
    }

    RPGSystemsDemoComponent::~RPGSystemsDemoComponent() = default;

    bool RPGSystemsDemoComponent::startGame()
    {
        if ( loadRequired( _elementChart.path(), _pChart ) == false )
            return false;
        _draw.setSeed( _seed );
        _optionRandom.setSeed( _seed );
        return true;
    }

    bool RPGSystemsDemoComponent::playChat()
    {
        vector<hashed_string> listParty;
        for ( const StoryCharacterDef& character : _storyRules._listCharacter )
        {
            listParty.push_back( character._id );
        }
        return _story.playPartyChat( _storyRules, listParty ).has_value();
    }

    int32 RPGSystemsDemoComponent::getOptionValue( const hashed_string& id ) const
    {
        const RolledOption* const pOption = VectorUtil::findBy<&RolledOption::_id>( _listRoll, id );
        return pOption != nullptr ? pOption->_value : 0;
    }

    void RPGSystemsDemoComponent::serializeGameState( StateIO& io )
    {
        io.header( RPGSystemsDemoComponentInternal::kStateFormat ); // 진행은 상태 칸이라 `reflectedAs` 가 싣는다
    }
} // namespace sw

#include "RPGSystemsDemoComponent.cpp.gen.inl"
