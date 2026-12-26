/**
 * @file SquadBattleDemoComponent.h
 * @brief 수집형 분대전(`SquadBattle`)의 게임 연결입니다. 폰의 버튼으로 교체 · 엄폐 사격 · 조준 · 버스트를 하고, 탑 · 반복 던전(축복) · 길드 협동 보스 순위 · 일러스트 터치 대화를 돌립니다.
 * @details 시나리오: `dev/game/automation/gameplay/squad_battle.scenario.xml`(무대 maps/gameplay/squad_battle). 폰이 있는 오브젝트에 붙인다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/AssetRef.h"

#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Character/Combat/Damage/ElementChart.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileDef.h"
#include "Game/Framework/Runtime/Character/Combat/SquadBattle.h"
#include "Game/Framework/Runtime/Character/Combat/Weapon/WeaponCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PeriodicProgress.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunUpgradeCatalog.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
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

        FUNCTION( Watch = "Squad.Mode", Tooltip = "Mode number: 0 boss, 1 tower, 2 dungeon, 3 guild boss" )
        int32 getMode() const { return static_cast<int32>( _mode ); }
        FUNCTION( Watch = "Squad.Running", Tooltip = "1 while a round is being fought" )
        int32 getRunning() const { return _bRunning ? 1 : 0; }
        FUNCTION( Watch = "Squad.Result", Tooltip = "0 ongoing, 1 win, 2 lose" )
        int32 getResult() const { return static_cast<int32>( _battle.getResult() ); }
        FUNCTION( Watch = "Squad.Controlled", Tooltip = "Index of the controlled member" )
        int32 getControlled() const { return _battle.getControlled(); }
        FUNCTION( Watch = "Squad.ManualAim", Tooltip = "1 while aiming by hand" )
        int32 getManualAim() const { return _battle.isManualAim() ? 1 : 0; }
        FUNCTION( Watch = "Squad.AimedPart", Tooltip = "Index of the part a shot would hit" )
        int32 getAimedPart() const;
        FUNCTION( Watch = "Squad.PartHP", Tooltip = "Hit points of a boss part" )
        int32 getPartHP( const hashed_string& partID ) const;
        FUNCTION( Watch = "Squad.BrokenParts", Tooltip = "Boss parts broken in this round" )
        int32 getBrokenParts() const { return _battle.countBrokenParts(); }
        FUNCTION( Watch = "Squad.BossAttack", Tooltip = "Damage of the next boss attack; broken parts lower it" )
        int32 getBossAttack() const { return _battle.computeBossAttack( _setup ); }
        FUNCTION( Watch = "Squad.Damage", Tooltip = "Damage dealt to the boss in this round" )
        int32 getDamage() const { return _battle.getTotalDamage(); }
        FUNCTION( Watch = "Squad.Reactions", Tooltip = "Element reactions triggered in this round" )
        int32 getReactions() const { return _battle.getReactionCount(); }
        FUNCTION( Watch = "Squad.BurstStage", Tooltip = "Current burst stage" )
        int32 getBurstPhase() const { return _battle.getBurstPhase(); }
        FUNCTION( Watch = "Squad.FullBurst", Tooltip = "1 while full burst is on" )
        int32 getFullBurst() const { return _battle.isFullBurst() ? 1 : 0; }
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

    protected:
        void               serializeGameState( StateIO& io ) override;
        [[nodiscard]] bool startGame() override;
        void               updateGame( GameSeconds frameTime ) override;

    private:
        void startRound();
        /** @brief 낀 장비의 부옵션(`squadDamage` · `squadCover` · `squadBurst`, 백분율)을 이번 판의 배율에 곱합니다. */
        void applyGear( SquadModifiers& inoutModifiers );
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
        PROPERTY( Category = "Squad", DisplayName = "Guild Damage", Tooltip = "Best damage of the other guild members (client damage is not submitted to a server, so the ranking is local)" )
        vector<int32> _listGuildDamage{};
        PROPERTY( Category = "Squad", DisplayName = "Seed", Min = 1 )
        uint32 _seed{ 7 };
        PROPERTY( Category = "Squad", DisplayName = "Member Models", Tooltip = "One model per member, in setup order" )
        vector<GameObjectHandle> _listMemberObject{};
        PROPERTY( Category = "Squad", DisplayName = "Illustration", Tooltip = "Object with the 2D skin and the dialogue runner" )
        GameObjectHandle _portraitObject{};

        BoundAssetRef<WeaponCatalog>     _pWeapons{};
        BoundAssetRef<ProjectileCatalog> _pProjectiles{};
        BoundAssetRef<ElementChart>      _pElements{};
        BoundAssetRef<RunUpgradeCatalog> _pBoons{};

        // 판 안의 상태는 저장하지 않는다. 복원하면 `startGame` 이 새 판을 연다(`WeaponState` 의 정의를 다시 묶지 않는다).
        PROPERTY( Transient )
        SquadBattle _battle{};
        PROPERTY( Transient )
        float32 _elapsed{ 0.0f };
        PROPERTY( Transient )
        bool _bRunning{ false }; // NOLINT(sw-bool-flag): 저장하지 않는 판 상태다
        PROPERTY( Transient, ReadOnly, Watch = "Squad.GearDamage", Tooltip = "Damage bonus percent the worn gear gave the current round" )
        int32 _gearDamagePercent{ 0 };
        PROPERTY( Transient )
        vector<float3> _listBasePosition{}; ///< 분대원 모형 자리, 마지막은 일러스트
        PROPERTY( Transient )
        vector<float3> _listBaseScale{};
        PROPERTY( Transient )
        vector<float32> _listSpringOffset{}; ///< `_listBasePosition` 과 같은 차례의 가로 변위(m)
        PROPERTY( Transient )
        vector<float32> _listSpringSpeed{};
        PROPERTY( Transient )
        vector<int32> _listLastAmmo{};

        PROPERTY( RuntimeState )
        SquadMode _mode{ SquadMode::Boss };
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
        PROPERTY( RuntimeState, Min = 0, Watch = "Squad.Touches", Tooltip = "Conversations opened by touching the illustration" )
        int32 _touches{ 0 };
        PROPERTY( RuntimeState )
        bool _bCleared{ false }; // NOLINT(sw-bool-flag): 상태 칸이다
        PROPERTY( RuntimeState )
        RunBuild _build{};
        PROPERTY( RuntimeState )
        vector<hashed_string> _listChoice{};
        PROPERTY( RuntimeState )
        PeriodicProgress _guild{};
        PROPERTY( RuntimeState )
        DeterministicRandom32 _boonRandom{};
    };
} // namespace sw
