/**
 * @file RuinTrialGameModeComponent.h
 * @brief 폐허 시련 키트(`Game_RuinTrial`)의 디렉터 — 장비를 고르고 한 판(`RuinTrialEncounter`)을 진행합니다.
 * @details 거인을 쓰러뜨리면 `Win`, 죽음이 한도를 넘으면 `Lose` 입니다. 흑백 화면(고스트 오브 쓰시마의 쿠로사와 모드)은 규칙이 아닌 화면 설정이라 디렉터가 듭니다.
 *          시나리오: `dev/game/automation/ruin_trial/`.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Kits/Genre/Action/RuinTrial/RuinTrialEncounter.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class RuinTrialCatalog;

    /**
     * @class RuinTrialGameModeComponent
     * @brief 준비(장비) → 시련 → 결과를 진행합니다.
     */
    REFLECT( Category = "RuinTrial", DisplayName = "Ruin Trial Game Mode", Tooltip = "3D soulslike trial: pick gear by weight, fight foes and a giant with stances, arts, mount, climb, standoff and soul recovery" )
    class SW_KIT_API RuinTrialGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit RuinTrialGameModeComponent( GameObject& owner );
        ~RuinTrialGameModeComponent() override;

        // ---- 명령(게임 스레드) ----
        /** @brief 준비 중에 장비를 다음 것으로 넘깁니다. */
        void cycleGear();
        void startTrial();
        /** @brief 이번 걸음의 명령입니다. 누름은 다음 갱신 한 번에만 씁니다. */
        void setCommand( const RuinTrialCommand& command ) { _command = command; }
        void toggleMonochrome() { _bMonochrome = _bMonochrome == SW_TRUE ? SW_FALSE : SW_TRUE; }

        // ---- 읽기 ----
        bool                      hasRun() const { return _bReady == SW_TRUE; }
        bool                      isPreparing() const { return _bPreparing == SW_TRUE; }
        bool                      isPlaying() const { return hasRun() && _bPreparing == SW_FALSE; }
        bool                      isMonochrome() const { return _bMonochrome == SW_TRUE; }
        bool                      isAcceptingInput() const override { return isStarted() && isMatchEnded() == false && isAutoPlayOn() == false; }
        const RuinTrialEncounter& getEncounter() const { return _encounter; }
        const RuinTrialCatalog*   findCatalog() const { return _pCatalog.get(); }
        int32                     getGear() const { return _gear; }

        FUNCTION( Watch = "RuinTrial.Preparing", Tooltip = "1 while the gear is being chosen" )
        optional<int32> findPreparing() const;
        FUNCTION( Watch = "RuinTrial.Phase", Tooltip = "RuinTrialPhase name" )
        optional<RuinTrialPhase> findStage() const;
        FUNCTION( Watch = "RuinTrial.Cue", Tooltip = "RuinTrialCue name of the standoff" )
        optional<RuinTrialCue> findCue() const;
        FUNCTION( Watch = "RuinTrial.Gear", Tooltip = "Chosen gear index" )
        optional<int32> findGear() const;
        FUNCTION( Watch = "RuinTrial.PlayerHealth", Tooltip = "Player health ratio, 0 to 1" )
        optional<float32> findPlayerHealth() const;
        FUNCTION( Watch = "RuinTrial.BossHealth", Tooltip = "Giant health ratio, 0 to 1" )
        optional<float32> findBossHealth() const;
        FUNCTION( Watch = "RuinTrial.BossWindup", Tooltip = "Seconds until the giant's telegraphed blow lands (0: no blow coming)" )
        optional<float32> findBossWindup() const;
        FUNCTION( Watch = "RuinTrial.Parries", Tooltip = "Blows parried in this run" )
        optional<int32> findParries() const;
        FUNCTION( Watch = "RuinTrial.GuardCounters", Tooltip = "Guard counters landed in this run" )
        optional<int32> findGuardCounters() const;
        FUNCTION( Watch = "RuinTrial.Criticals", Tooltip = "Hits landed on a poise-broken target in this run" )
        optional<int32> findCriticals() const;
        FUNCTION( Watch = "RuinTrial.PlayerX", Tooltip = "Player position x" )
        optional<float32> findPlayerX() const;
        FUNCTION( Watch = "RuinTrial.PlayerZ", Tooltip = "Player position z" )
        optional<float32> findPlayerZ() const;
        FUNCTION( Watch = "RuinTrial.WindX", Tooltip = "Guiding wind direction x" )
        optional<float32> findWindX() const;
        FUNCTION( Watch = "RuinTrial.Ash", Tooltip = "Ash the player carries" )
        optional<int32> findAsh() const;
        FUNCTION( Watch = "RuinTrial.Stain", Tooltip = "1 while a bloodstain waits to be recovered" )
        optional<int32> findStain() const;
        FUNCTION( Watch = "RuinTrial.Mounted", Tooltip = "1 while the player rides" )
        optional<int32> findMounted() const;
        FUNCTION( Watch = "RuinTrial.Climbing", Tooltip = "1 while the player climbs" )
        optional<int32> findClimbing() const;
        FUNCTION( Watch = "RuinTrial.Stance", Tooltip = "Index of the current stance" )
        optional<int32> findStance() const;
        FUNCTION( Watch = "RuinTrial.Transformed", Tooltip = "1 while the player is transformed" )
        optional<int32> findTransformed() const;
        FUNCTION( Watch = "RuinTrial.Clones", Tooltip = "Player clones still fighting" )
        optional<int32> findClones() const;
        FUNCTION( Watch = "RuinTrial.Immobilized", Tooltip = "1 while the giant is held in place" )
        optional<int32> findImmobilized() const;
        FUNCTION( Watch = "RuinTrial.Messages", Tooltip = "Player messages in the level" )
        optional<int32> findMessages() const;
        FUNCTION( Watch = "RuinTrial.Kills", Tooltip = "Foes killed in this run" )
        optional<int32> findKills() const;
        FUNCTION( Watch = "RuinTrial.Rolls", Tooltip = "Dodge rolls in this run" )
        optional<int32> findRolls() const;
        FUNCTION( Watch = "RuinTrial.Summons", Tooltip = "Allies summoned in this run" )
        optional<int32> findSummons() const;
        FUNCTION( Watch = "RuinTrial.Invasions", Tooltip = "Invasions in this run" )
        optional<int32> findInvasions() const;
        FUNCTION( Watch = "RuinTrial.Deaths", Tooltip = "Player deaths in this run" )
        optional<int32> findDeaths() const;
        FUNCTION( Watch = "RuinTrial.Revives", Tooltip = "Player revives in this run" )
        optional<int32> findRevives() const;
        FUNCTION( Watch = "RuinTrial.Dismounts", Tooltip = "Times a heavy hit threw the player off the mount in this run" )
        optional<int32> findDismounts() const;
        FUNCTION( Watch = "RuinTrial.Flasks", Tooltip = "Healing flasks left in this life" )
        optional<int32> findFlasks() const;
        FUNCTION( Watch = "RuinTrial.Recoveries", Tooltip = "Bloodstains recovered in this run" )
        optional<int32> findRecoveries() const;
        FUNCTION( Watch = "RuinTrial.StandoffWins", Tooltip = "Standoffs won in this run" )
        optional<int32> findStandoffWins() const;
        FUNCTION( Watch = "RuinTrial.Terrified", Tooltip = "Foes sent fleeing" )
        optional<int32> findTerrified() const;
        FUNCTION( Watch = "RuinTrial.Climbs", Tooltip = "Climbs finished in this run" )
        optional<int32> findClimbs() const;
        FUNCTION( Watch = "RuinTrial.Monochrome", Tooltip = "1 while the picture is black and white" )
        optional<int32> findMonochrome() const;

        // 시나리오 · 확인용 — 자리 잡기와 긴 싸움을 건너뛴다. 판정은 평소 규칙 그대로다.
        FUNCTION( DevCommand = "ruintrial.boss", Tooltip = "Put the player next to the giant: 0 in front, 1 behind" )
        void placeByBoss( int32 bBehind );
        FUNCTION( DevCommand = "ruintrial.foe", Tooltip = "Put the player next to the foe with this index" )
        void placeByFoe( int32 foeIndex );
        FUNCTION( DevCommand = "ruintrial.sign", Tooltip = "Put the player on the summon sign" )
        void placeBySummonSign( int32 unused );
        FUNCTION( DevCommand = "ruintrial.pacify", Tooltip = "1 keeps foes still and harmless" )
        void setPacified( int32 bPacified );
        FUNCTION( DevCommand = "ruintrial.weaken", Tooltip = "Cut giant health down to this percent" )
        void weakenBoss( int32 percent );
        FUNCTION( DevCommand = "ruintrial.hurt", Tooltip = "Deal this much damage to the player" )
        void hurtPlayer( int32 damage );
        FUNCTION( DevCommand = "ruintrial.focus", Tooltip = "Fill the focus gauge" )
        void fillFocus( int32 unused );

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        PROPERTY( Category = "Trial", DisplayName = "Seed" )
        uint32 _seed{ DeterministicRandom32::kDefaultSeed };
        PROPERTY( Category = "Match", DisplayName = "Auto Play Interval", Tooltip = "Time before auto play leaves the preparation", Min = 0.01, Units = s )
        Duration _autoPlayInterval{ Duration::fromMilliseconds( 500 ) };
        PROPERTY( Required, Category = "Sound", DisplayName = "Choose Sound" )
        hashed_string _chooseSound{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Hit Sound" )
        hashed_string _hitSound{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Hurt Sound" )
        hashed_string _hurtSound{};

        BoundAssetRef<RuinTrialCatalog> _pCatalog;
        PROPERTY( CustomState )
        RuinTrialEncounter _encounter;
        PROPERTY( RuntimeState )
        Countdown _autoPlayTimer{};
        PROPERTY( Transient )
        RuinTrialCommand _command;
        PROPERTY( CustomState )
        int32 _gear{ 0 };
        PROPERTY( Transient )
        uint8 _bReady : 1;
        PROPERTY( CustomState )
        uint8 _bPreparing : 1;
        PROPERTY( Transient )
        uint8                  _bMonochrome : 1;
        [[maybe_unused]] uint8 _reserved    : 5;
    };
} // namespace sw
