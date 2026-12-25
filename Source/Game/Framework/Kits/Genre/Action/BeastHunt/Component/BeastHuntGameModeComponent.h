/**
 * @file BeastHuntGameModeComponent.h
 * @brief 수렵 키트(`Game_BeastHunt`)의 디렉터 — 출발 준비(무기 · 방어구 · 식사 · 동행 수)와 사냥 한 판(`BeastHuntEncounter`)을 진행합니다.
 * @details 토벌(갈무리 뒤) · 포획이면 `Win`, 쓰러짐이 한도를 넘으면 `Lose` 로 끝냅니다. 시나리오: `dev/game/automation/beast_hunt/`.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/AssetRef.h"

#include "Game/Framework/Kits/Genre/Action/BeastHunt/BeastHuntBoard.h"
#include "Game/Framework/Kits/Genre/Action/BeastHunt/BeastHuntCamp.h"
#include "Game/Framework/Kits/Genre/Action/BeastHunt/BeastHuntEncounter.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/LootCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class BeastHuntCatalog;

    /** @brief 출발 준비에서 고르는 칸입니다. */
    ENUM()
    enum class BeastHuntChoice : uint8
    {
        Weapon = 0,
        Loadout,
        Meal,
        Allies
    };

    /**
     * @class BeastHuntGameModeComponent
     * @brief 준비 → 사냥 → 결과를 진행합니다.
     */
    REFLECT( Category = "BeastHunt", DisplayName = "Beast Hunt Game Mode", Tooltip = "Hunts one large beast: pick a weapon, armor set, meal and helpers, then break parts, mount, trap, capture or slay and carve" )
    class SW_KIT_API BeastHuntGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit BeastHuntGameModeComponent( GameObject& owner );
        ~BeastHuntGameModeComponent() override;

        // ---- 명령(게임 스레드) ----
        /** @brief 준비 칸 @p choice 를 다음 값으로 넘깁니다. 사냥 중에는 아무것도 하지 않습니다. */
        void cycleChoice( BeastHuntChoice choice );
        /** @brief 고른 것으로 사냥을 시작합니다. 요리가 필요한 식사를 요리해 두지 않았으면 시작하지 않습니다. */
        void startHunt();
        /** @brief 준비 중에 캠프 말판을 폅니다. 끝난 판이면 새로 놓습니다. */
        void openBoard();
        void closeBoard() { _bBoard = SW_FALSE; }
        void moveBoardCursor( int32 stepX, int32 stepY );
        void confirmBoard();
        void endBoardTurn();
        /** @brief 고른 식사를 야영지 재료로 요리합니다. 사냥 중에는 아무것도 하지 않습니다. */
        void cookMeal();
        /** @brief 이번 걸음의 명령입니다. 누름은 다음 갱신 한 번에만 씁니다. */
        void setCommand( const BeastHuntCommand& command ) { _command = command; }

        // ---- 읽기 ----
        bool                      hasRun() const { return _bReady == SW_TRUE; }
        bool                      isPreparing() const { return _bPreparing == SW_TRUE; }
        bool                      isHunting() const { return hasRun() && _bPreparing == SW_FALSE; }
        bool                      isAcceptingInput() const override { return isStarted() && isMatchEnded() == false && isAutoPlayOn() == false; }
        const BeastHuntEncounter& getEncounter() const { return _encounter; }
        const BeastHuntCatalog*   findCatalog() const { return _pCatalog.get(); }
        const BeastHuntBuild&     getBuild() const { return _build; }
        const BeastHuntCamp&      getCamp() const { return _camp; }
        bool                      isBoardOpen() const { return isPreparing() && _bBoard == SW_TRUE; }
        const BeastHuntBoard&     getBoard() const { return _board; }

        FUNCTION( Watch = "BeastHunt.Board", Tooltip = "1 while the camp board game is open" )
        optional<int32> findBoardOpen() const;
        FUNCTION( Watch = "BeastHunt.BoardCursor", Tooltip = "Board cursor cell: row times size plus column" )
        optional<int32> findBoardCursor() const;
        FUNCTION( Watch = "BeastHunt.BoardSelected", Tooltip = "1 while a piece is picked" )
        optional<int32> findBoardSelected() const;
        FUNCTION( Watch = "BeastHunt.BoardTurns", Tooltip = "Finished board turns" )
        optional<int32> findBoardTurnCount() const;

        FUNCTION( Watch = "BeastHunt.Preparing", Tooltip = "1 while the gear is being chosen" )
        optional<int32> findPreparing() const;
        FUNCTION( Watch = "BeastHunt.Stage", Tooltip = "BeastHuntPhase name" )
        optional<BeastHuntPhase> findStage() const;
        FUNCTION( Watch = "BeastHunt.Mood", Tooltip = "BeastHuntMonsterState name of the beast" )
        optional<BeastHuntMonsterState> findMood() const;
        FUNCTION( Watch = "BeastHunt.Weapon", Tooltip = "Chosen weapon index" )
        optional<int32> findWeaponIndex() const;
        FUNCTION( Watch = "BeastHunt.Loadout", Tooltip = "Chosen armor set index" )
        optional<int32> findLoadoutIndex() const;
        FUNCTION( Watch = "BeastHunt.Meal", Tooltip = "Chosen meal index" )
        optional<int32> findMealIndex() const;
        FUNCTION( Watch = "BeastHunt.Members", Tooltip = "Hunter plus helpers" )
        optional<int32> findMembers() const;
        FUNCTION( Watch = "BeastHunt.QuarryMaxHealth", Tooltip = "Beast health after party scaling" )
        optional<float32> findMonsterMaxHealth() const;
        FUNCTION( Watch = "BeastHunt.QuarryHealth", Tooltip = "Beast health ratio, 0 to 1" )
        optional<float32> findMonsterHealth() const;
        FUNCTION( Watch = "BeastHunt.HunterMaxHealth", Tooltip = "Hunter max health with armor and meal" )
        optional<float32> findHunterMaxHealth() const;
        FUNCTION( Watch = "BeastHunt.HunterHealth", Tooltip = "Hunter health ratio, 0 to 1" )
        optional<float32> findHunterHealth() const;
        FUNCTION( Watch = "BeastHunt.AttackBonus", Tooltip = "Damage bonus from armor skills and meal" )
        optional<float32> findAttackBonus() const;
        FUNCTION( Watch = "BeastHunt.Sharpness", Tooltip = "Sharpness points left" )
        optional<int32> findSharpness() const;
        FUNCTION( Watch = "BeastHunt.Ammo", Tooltip = "Rounds in the magazine" )
        optional<int32> findAmmo() const;
        FUNCTION( Watch = "BeastHunt.Reloads", Tooltip = "Finished reloads" )
        optional<int32> findReloadCount() const;
        FUNCTION( Watch = "BeastHunt.Sharpens", Tooltip = "Finished whetstone uses" )
        optional<int32> findSharpenCount() const;
        FUNCTION( Watch = "BeastHunt.Bounces", Tooltip = "Hits that bounced off hard parts" )
        optional<int32> findBounceCount() const;
        FUNCTION( Watch = "BeastHunt.Broken", Tooltip = "Broken parts" )
        optional<int32> findBrokenCount() const;
        FUNCTION( Watch = "BeastHunt.Severed", Tooltip = "Severed parts" )
        optional<int32> findSeveredCount() const;
        FUNCTION( Watch = "BeastHunt.WoundBursts", Tooltip = "Wounds burst with a heavy hit" )
        optional<int32> findWoundBurstCount() const;
        FUNCTION( Watch = "BeastHunt.Topples", Tooltip = "Times the beast was knocked down" )
        optional<int32> findToppleCount() const;
        FUNCTION( Watch = "BeastHunt.TrapCatches", Tooltip = "Times the beast stepped into a trap" )
        optional<int32> findTrapCatchCount() const;
        FUNCTION( Watch = "BeastHunt.TurfWars", Tooltip = "Turf wars with the rival" )
        optional<int32> findTurfWarCount() const;
        FUNCTION( Watch = "BeastHunt.Flees", Tooltip = "Times the beast fled to its nest" )
        optional<int32> findFleeCount() const;
        FUNCTION( Watch = "BeastHunt.Sleeps", Tooltip = "Times the beast fell asleep" )
        optional<int32> findSleepCount() const;
        FUNCTION( Watch = "BeastHunt.Rages", Tooltip = "Times the beast became enraged" )
        optional<int32> findRageCount() const;
        FUNCTION( Watch = "BeastHunt.Faints", Tooltip = "Times the hunter fainted" )
        optional<int32> findFaintCount() const;
        FUNCTION( Watch = "BeastHunt.Carves", Tooltip = "Finished carves" )
        optional<int32> findCarveCount() const;
        FUNCTION( Watch = "BeastHunt.Haul", Tooltip = "Materials obtained" )
        optional<int32> findHaulCount() const;
        FUNCTION( Watch = "BeastHunt.Focusing", Tooltip = "1 while the hunter is in focus mode" )
        optional<int32> findFocusing() const;
        FUNCTION( Watch = "BeastHunt.Wounds", Tooltip = "Open wounds on the beast" )
        optional<int32> findOpenWoundCount() const;
        FUNCTION( Watch = "BeastHunt.Hunts", Tooltip = "Hunts finished at this camp" )
        optional<int32> findHuntCount() const;
        FUNCTION( Watch = "BeastHunt.MealReady", Tooltip = "1 when the chosen meal needs no cooking or is cooked" )
        optional<int32> findMealReady() const;

        FUNCTION( Watch = "BeastHunt.Alerted", Tooltip = "1 once the beast has noticed the hunter" )
        optional<int32> findAlerted() const;
        FUNCTION( Watch = "BeastHunt.Scans", Tooltip = "Times the detector was used" )
        optional<int32> findScanCount() const;
        FUNCTION( Watch = "BeastHunt.WireTriggers", Tooltip = "Times the beast ran into a tripwire" )
        optional<int32> findWireTriggerCount() const;
        FUNCTION( Watch = "BeastHunt.HeavyAmmo", Tooltip = "Shots left in the torn-off weapon" )
        optional<int32> findHeavyAmmo() const;
        FUNCTION( Watch = "BeastHunt.HeavyShots", Tooltip = "Shots fired with torn-off weapons" )
        optional<int32> findHeavyShotCount() const;
        FUNCTION( Watch = "BeastHunt.ElementProcs", Tooltip = "Element effects triggered on the beast" )
        optional<int32> findElementProcCount() const;
        FUNCTION( Watch = "BeastHunt.ElementThreshold", Tooltip = "Gauge the loaded element needs, rises with each trigger" )
        optional<float32> findElementThreshold() const;
        FUNCTION( Watch = "BeastHunt.StunRemaining", Tooltip = "Seconds of stun left on the beast" )
        optional<float32> findStunRemaining() const;

        FUNCTION( Watch = "BeastHunt.Diving", Tooltip = "1 while the hunter is under water" )
        optional<int32> findDiving() const;
        FUNCTION( Watch = "BeastHunt.Glides", Tooltip = "Times the hunter glided on the shield" )
        optional<int32> findGlideCount() const;

        // 시나리오 · 확인용 — 자리 잡기와 긴 싸움을 건너뛴다. 판정은 평소 규칙 그대로다.
        FUNCTION( DevCommand = "beasthunt.stance", Tooltip = "Put the hunter next to the beast: 0 in front, 1 behind" )
        void placeHunterByMonster( int32 bBehind );
        FUNCTION( DevCommand = "beasthunt.pacify", Tooltip = "1 keeps the beast still and harmless" )
        void setMonsterPacified( int32 bPacified );
        FUNCTION( DevCommand = "beasthunt.weaken", Tooltip = "Cut beast health down to this percent" )
        void weakenMonster( int32 percent );
        FUNCTION( DevCommand = "beasthunt.place", Tooltip = "Move the beast to the arena point x z" )
        void placeMonster( int32 x, int32 z );
        FUNCTION( DevCommand = "beasthunt.hurt", Tooltip = "Hit the hunter for this much damage" )
        void hurtHunter( float32 damage );
        FUNCTION( DevCommand = "beasthunt.season", Tooltip = "Pick the season index of the next hunt while preparing" )
        [[nodiscard]] bool chooseSeason( int32 season );
        FUNCTION( Watch = "BeastHunt.Potions", Tooltip = "Potions left" )
        optional<int32> findPotionCount() const;
        FUNCTION( Watch = "BeastHunt.Slow", Tooltip = "Seconds of slow left on the beast" )
        optional<float32> findSlowRemaining() const;
        FUNCTION( Watch = "BeastHunt.Season", Tooltip = "Season index of the next hunt" )
        optional<int32> findSeason() const;
        FUNCTION( Watch = "BeastHunt.BoardResult", Tooltip = "BeastHuntBoardResult name of the open board" )
        optional<BeastHuntBoardResult> findBoardResult() const;

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 걸음 뒤의 일(소리 · 결과 로그 · 끝내기)을 합니다. */
        void settle( BeastHuntPhase before, float32 quarryHealth, float32 hunterHealth, int32 roarCount );
        /** @brief 포효(분노 · 도주 · 영역 다툼) 횟수입니다. */
        int32 countRoars() const;
        /** @brief 저장한 야영지를 읽습니다. 저장이 없으면 첫 야영지이고, 깨진 저장은 오류를 남기고 첫 야영지로 둡니다. */
        void openCamp();
        void saveCamp() const;

    private:
        PROPERTY( Category = "Hunt", DisplayName = "Seed" )
        uint32 _seed{ DeterministicRandom32::kDefaultSeed };
        PROPERTY( Required, Category = "Hunt", DisplayName = "Monster", Tooltip = "Monster id in the hunt catalog" )
        hashed_string _monster{};
        PROPERTY( Required, Category = "Hunt", DisplayName = "Loot Tables", Tooltip = "Loot catalog holding the carve and capture tables" )
        AssetRef<LootCatalog> _lootPath{};
        PROPERTY( Category = "Match", DisplayName = "Auto Play Interval", Tooltip = "Time before auto play leaves the preparation", Min = 0.01, Units = s )
        Duration _autoPlayInterval{ Duration::fromMilliseconds( 500 ) };
        PROPERTY( Required, Category = "Sound", DisplayName = "Choose Sound" )
        hashed_string _chooseSound{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Hit Sound" )
        hashed_string _hitSound{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Hurt Sound" )
        hashed_string _hurtSound{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Roar Sound" )
        hashed_string _roarSound{};

        BoundAssetRef<BeastHuntCatalog> _pCatalog;
        BoundAssetRef<LootCatalog>      _pLoot;
        PROPERTY( CustomState )
        BeastHuntEncounter _encounter;
        PROPERTY( CustomState )
        BeastHuntBuild _build;
        PROPERTY( CustomState )
        BeastHuntBoard _board;
        PROPERTY( Transient )
        BeastHuntCamp _camp; ///< 플랫폼 저장 파일이 정본이라 판 상태 바이트에 싣지 않는다
        PROPERTY( RuntimeState )
        Countdown _autoPlayTimer{};
        PROPERTY( Transient )
        BeastHuntCommand _command;
        PROPERTY( Transient )
        uint8 _bReady : 1;
        PROPERTY( CustomState )
        uint8 _bPreparing : 1;
        PROPERTY( CustomState )
        uint8                  _bBoard   : 1;
        [[maybe_unused]] uint8 _reserved : 5;
    };
} // namespace sw
