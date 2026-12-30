/**
 * @file SquadBattleDemoComponent.h
 * @brief 수집형 분대전(`SquadBattle`)의 게임 연결입니다. 폰의 버튼으로 교체 · 엄폐 사격 · 조준 · 버스트를 하고, 탑 · 반복 던전(축복) · 길드 협동 보스 순위 · 일러스트 터치 대화를 돌립니다.
 *        넷 판이면 길드 보스의 입장 · 피해 · 순위는 같은 오브젝트의 `SquadGuildNetSessionComponent` 로 서버가 정합니다.
 * @details 시나리오: `dev/game/automation/gameplay/squad_battle.scenario.xml`(무대 maps/gameplay/squad_battle). 폰이 있는 오브젝트에 붙인다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"
#include "Core/Time/FixedStepTimer.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/AssetRef.h"

#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Character/Combat/Damage/ElementChart.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileDef.h"
#include "Game/Framework/Runtime/Character/Combat/SquadBattle.h"
#include "Game/Framework/Runtime/Character/Combat/SquadTrial.h"
#include "Game/Framework/Runtime/Character/Combat/Weapon/WeaponCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PeriodicProgress.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunUpgradeCatalog.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class SquadGuildNetSessionComponent;
    struct SquadGuildRules;

    /** @brief 분대전을 여는 방식입니다. */
    ENUM()
    enum class SquadMode : uint8
    {
        Boss = 0, ///< 부위 파괴 보스 한 판
        Tower,    ///< 이길 때마다 한 층 오른다(층마다 보스 HP 배율이 다르다)
        Dungeon,  ///< 이길 때마다 축복 셋 중 하나를 고르고 다음 방으로 간다. 지면 축복을 잃는다
        GuildBoss ///< 하루 입장 제한 · 시간 제한의 협동 보스. 준 피해로 순위를 낸다
    };

    REFLECT( Category = "FeatureDemo", DisplayName = "Squad Battle Demo", Tooltip = "Squad battle driven by the pawn buttons: swap, cover, aim, bursts, tower, blessing dungeon, guild boss and an illustration talk" )
    class SquadBattleDemoComponent : public GameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit SquadBattleDemoComponent( GameObject& owner );
        ~SquadBattleDemoComponent() override;

        FUNCTION( DevCommand = "squad.day", Tooltip = "Advance the guild boss daily reset to a day number" )
        void advanceDay( int32 day ) { _guild.advanceDay( _guildRules, day ); }

        /** @brief 넷 판의 길드 보스 규칙입니다. 서버와 클라이언트가 같은 씬 데이터에서 만듭니다. 시연이 열리지 않았으면 비어 있습니다. */
        [[nodiscard]] optional<SquadGuildRules> findGuildRules() const;
        /** @brief 벽시계로 본 오늘의 길드 보스 날짜입니다. 상용 서비스처럼 하루 경계(`_resetHour`)에서 입장 횟수가 다시 찹니다. */
        int64 computeGuildDay() const;
        /** @brief 서버가 입장을 받아들였습니다. 그 사이 다른 방식으로 바꿨으면 판을 열지 않습니다. */
        void startAcceptedGuildRound();

        FUNCTION( Watch = "Squad.Mode", Tooltip = "Mode number: 0 boss, 1 tower, 2 dungeon, 3 guild boss" )
        int32 getMode() const { return static_cast<int32>( _mode ); }
        FUNCTION( Watch = "Squad.Running", Tooltip = "1 while a round is being fought" )
        int32 getRunning() const { return _trial.isRunning() ? 1 : 0; }
        FUNCTION( Watch = "Squad.Result", Tooltip = "0 ongoing, 1 win, 2 lose" )
        int32 getResult() const { return static_cast<int32>( _trial.getBattle().getResult() ); }
        FUNCTION( Watch = "Squad.Controlled", Tooltip = "Index of the controlled member" )
        int32 getControlled() const { return _trial.getBattle().getControlled(); }
        FUNCTION( Watch = "Squad.ManualAim", Tooltip = "1 while aiming by hand" )
        int32 getManualAim() const { return _trial.getBattle().isManualAim() ? 1 : 0; }
        FUNCTION( Watch = "Squad.AimedPart", Tooltip = "Index of the part a shot would hit" )
        int32 getAimedPart() const;
        FUNCTION( Watch = "Squad.PartHP", Tooltip = "Hit points of a boss part" )
        int32 getPartHP( const hashed_string& partID ) const;
        FUNCTION( Watch = "Squad.BrokenParts", Tooltip = "Boss parts broken in this round" )
        int32 getBrokenParts() const { return _trial.getBattle().countBrokenParts(); }
        FUNCTION( Watch = "Squad.BossAttack", Tooltip = "Damage of the next boss attack; broken parts lower it" )
        int32 getBossAttack() const { return _trial.getBattle().computeBossAttack( _setup ); }
        FUNCTION( Watch = "Squad.Damage", Tooltip = "Damage dealt to the boss in this round" )
        int32 getDamage() const { return _trial.getBattle().getTotalDamage(); }
        FUNCTION( Watch = "Squad.Reactions", Tooltip = "Element reactions triggered in this round" )
        int32 getReactions() const { return _trial.getBattle().getReactionCount(); }
        FUNCTION( Watch = "Squad.BurstStage", Tooltip = "Current burst stage" )
        int32 getBurstPhase() const { return _trial.getBattle().getBurstPhase(); }
        FUNCTION( Watch = "Squad.FullBurst", Tooltip = "1 while full burst is on" )
        int32 getFullBurst() const { return _trial.getBattle().isFullBurst() ? 1 : 0; }
        FUNCTION( Watch = "Squad.Ammo", Tooltip = "Magazine of the controlled member" )
        int32 getAmmo() const;
        FUNCTION( Watch = "Squad.Posture", Tooltip = "1 while the controlled member is out of cover" )
        int32 getPosture() const;
        FUNCTION( Watch = "Squad.Sway", Tooltip = "Largest spring offset of the models in millimetres" )
        int32 getSway() const;
        FUNCTION( Watch = "Squad.Choices", Tooltip = "Blessings offered and not yet picked" )
        int32 getChoiceCount() const { return static_cast<int32>( _listChoice.size() ); }
        FUNCTION( Watch = "Squad.GuildTries", Tooltip = "Guild boss entries left today" )
        int32 getGuildTries() const;
        FUNCTION( Watch = "Squad.GuildRank", Tooltip = "Rank of the best guild boss damage, 0 before the first run" )
        int32 getGuildRank() const;
        FUNCTION( Watch = "Squad.GuildBest", Tooltip = "Best guild boss damage; the server decides it in a network session" )
        int32 getGuildBest() const;

    protected:
        void               serializeGameState( StateIO& io ) override;
        [[nodiscard]] bool startGame() override;
        void               updateGame( GameSeconds frameTime ) override;

    private:
        void startRound();
        /** @brief 배율 @p modifiers 로 판을 엽니다. @p timeLimit 이 0 이면 시간 제한이 없습니다. */
        void startTrial( const SquadBattle::Modifiers& modifiers, Duration timeLimit );
        /** @brief 넷 판의 길드 보스 세션입니다. 혼자 하는 판이면 nullptr 입니다. */
        SquadGuildNetSessionComponent* findGuildSession() const;
        /** @brief 낀 장비의 부옵션(`squadDamage` · `squadCover` · `squadBurst`, 백분율)을 이번 판의 배율에 곱합니다. */
        void applyGear( SquadBattle::Modifiers& inoutModifiers );
        void finishRound();
        void changeMode();
        void pick( int32 index );
        void touchPortrait();
        void updateViews( GameSeconds frameTime );

    private:
        PROPERTY( Category = "Squad", DisplayName = "Setup" )
        SquadBattleDef _setup{};
        PROPERTY( Category = "Squad", DisplayName = "Weapons" )
        AssetRef<WeaponCatalog> _weaponPath{};
        PROPERTY( Category = "Squad", DisplayName = "Projectiles" )
        AssetRef<ProjectileCatalog> _projectilePath{};
        PROPERTY( Category = "Squad", DisplayName = "Element Chart" )
        AssetRef<ElementChart> _elementPath{};
        PROPERTY( Category = "Squad", DisplayName = "Blessings" )
        AssetRef<RunUpgradeCatalog> _boonPath{};
        PROPERTY( Category = "Squad", DisplayName = "Tower Boss HP Scales", Tooltip = "Boss HP scale of each floor; the last one repeats" )
        vector<float32> _listTowerScale{};
        PROPERTY( Category = "Squad", DisplayName = "Guild Rules", Tooltip = "Its Guild Allowance entry limits the entries" )
        PeriodicProgressRules _guildRules{};
        PROPERTY( DefaultName, Category = "Squad", DisplayName = "Guild Allowance", Tooltip = "Allowance of the guild rules one guild boss entry spends" )
        hashed_string _guildAllowance{ "GuildBoss" };
        PROPERTY( Category = "Squad", DisplayName = "Guild Time Limit", Units = s, Min = 0.01 )
        Duration _guildTimeLimit{ Duration::fromSeconds( 30 ) };
        PROPERTY( Category = "Squad", DisplayName = "Guild Boss HP Scale", Min = 0.01 )
        float32 _guildBossScale{ 10.0f };
        PROPERTY( Category = "Squad", DisplayName = "Seed", Min = 1 )
        uint32 _seed{ 7 };
        PROPERTY( Category = "Squad", DisplayName = "Guild Damage", Tooltip = "Best damage of the other guild members in single player; a network session ranks the people the server judged" )
        vector<int32> _listGuildDamage{};
        PROPERTY( Category = "Squad", DisplayName = "Member Models", Tooltip = "One model per member, in setup order" )
        vector<GameObjectHandle> _listMemberObject{};
        PROPERTY( Category = "Squad", DisplayName = "Illustration", Tooltip = "Object with the 2D skin and the dialogue runner" )
        GameObjectHandle _portraitObject{};

        BoundAssetRef<WeaponCatalog>     _pWeapons{};
        BoundAssetRef<ProjectileCatalog> _pProjectiles{};
        BoundAssetRef<ElementChart>      _pElements{};
        BoundAssetRef<RunUpgradeCatalog> _pBoons{};

        // 판 안의 상태는 저장하지 않는다. 복원하면 `startGame` 이 새 판을 연다(`WeaponState` 의 정의를 다시 묶지 않는다).
        PROPERTY( NoSave )
        SquadTrial _trial{};
        PROPERTY( NoSave )
        FixedStepTimer _stepTimer{}; ///< 프레임 시간을 판의 걸음(`SquadTrial::kStepSeconds`)으로 바꾼다
        PROPERTY( NoSave )
        uint32 _pendingButtonMask{ 0 }; ///< 다음 걸음에 넣을 누름(걸음이 없는 프레임의 누름을 잃지 않는다)
        PROPERTY( NoSave, ReadOnly, Watch = "Squad.GearDamage", Tooltip = "Damage bonus percent the worn gear gave the current round" )
        int32 _gearDamagePercent{ 0 };
        PROPERTY( NoSave )
        vector<float3> _listBasePosition{}; ///< 분대원 모형 자리, 마지막은 일러스트
        PROPERTY( NoSave )
        vector<float3> _listBaseScale{};
        PROPERTY( NoSave )
        vector<float32> _listSpringOffset{}; ///< `_listBasePosition` 과 같은 차례의 가로 변위(m)
        PROPERTY( NoSave )
        vector<float32> _listSpringSpeed{};
        PROPERTY( NoSave )
        vector<int32> _listLastAmmo{};

        PROPERTY( RuntimeState )
        SquadMode _mode{ SquadMode::Boss };
        PROPERTY( RuntimeState )
        bool _bCleared{ false }; // NOLINT(sw-bool-flag): 상태 칸이다
        PROPERTY( RuntimeState, Min = 1, Watch = "Squad.Floor", Tooltip = "Tower floor being fought" )
        int32 _floor{ 1 };
        PROPERTY( RuntimeState, Min = 0, Watch = "Squad.HighestFloor", Tooltip = "Highest tower floor cleared" )
        int32 _highestFloor{ 0 };
        PROPERTY( RuntimeState, Min = 1, Watch = "Squad.Room", Tooltip = "Dungeon room being fought" )
        int32 _room{ 1 };
        PROPERTY( RuntimeState, Min = 0, Watch = "Squad.Boons", Tooltip = "Blessings held in this dungeon run" )
        int32 _boonCount{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _guildBest{ 0 };
        PROPERTY( RuntimeState )
        RunBuild _build{};
        PROPERTY( RuntimeState )
        vector<hashed_string> _listChoice{};
        PROPERTY( RuntimeState )
        PeriodicProgress _guild{};
        PROPERTY( RuntimeState )
        DeterministicRandom32 _boonRandom{};
        PROPERTY( RuntimeState, Min = 0, Watch = "Squad.Touches", Tooltip = "Conversations opened by touching the illustration" )
        int32 _touches{ 0 };
    };
} // namespace sw
