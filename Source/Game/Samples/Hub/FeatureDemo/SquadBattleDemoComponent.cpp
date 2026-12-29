/**
 * @file SquadBattleDemoComponent.cpp
 * @brief 수집형 분대전(`SquadBattle`)의 게임 연결입니다. 폰의 버튼으로 교체 · 엄폐 사격 · 조준 · 버스트를 하고, 탑 · 반복 던전(축복) · 길드 협동 보스 순위 · 일러스트 터치 대화를 돌립니다.
 * @details 시나리오: `dev/game/automation/gameplay/squad_battle.scenario.xml`(무대 maps/gameplay/squad_battle). 폰이 있는 오브젝트에 붙인다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Animation/Component/PlanarSkinComponent.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Character/Combat/Damage/ElementChart.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileDef.h"
#include "Game/Framework/Runtime/Character/Combat/SquadBattle.h"
#include "Game/Framework/Runtime/Character/Combat/Weapon/WeaponCatalog.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Dialogue/DialogueRunnerComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PeriodicProgress.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunUpgradeCatalog.h"

#include "Foundation/Base/GameObjectHandle.h"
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
        PROPERTY( NoSave )
        SquadBattle _battle{};
        PROPERTY( NoSave )
        float32 _elapsed{ 0.0f };
        PROPERTY( NoSave )
        bool _bRunning{ false }; // NOLINT(sw-bool-flag): 저장하지 않는 판 상태다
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

    namespace
    {
        struct SquadBattleDemoComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "FDSQ" };
            static constexpr int32           kChoiceCount         = 3;
            static constexpr float32         kCoverHeight         = 0.55f; ///< 엄폐(뒷모습 웅크림) 때 모형 높이 배율
            static constexpr float32         kSpringStiffness     = 180.0f;
            static constexpr float32         kSpringDamping       = 12.0f;
            static constexpr float32         kShotKick            = 0.6f; ///< 발사 한 번의 반동 속도(m/s)
            static constexpr float32         kTouchKick           = 1.5f;
            static constexpr float32         kMillimetersPerMeter = 1000.0f;
            static constexpr int32           kNoPart              = -1; ///< 감시 값이 "없는 부위" 를 알리는 수

            /** @brief 던전 축복(`_boonPath`)이 주는 능력치의 이름입니다. */
            static constexpr utf8        kDamageBoon[] = "damage";
            static constexpr utf8        kCoverBoon[]  = "cover";
            static constexpr utf8        kBurstBoon[]  = "burst";
            static constexpr const utf8* kArrBoon[]    = { kDamageBoon, kCoverBoon, kBurstBoon };

            /** @brief 낀 장비가 주는 능력치의 이름입니다(백분율). 여러 게임이 함께 쓰는 아이템 표라 이름에 분대를 붙인다. */
            static constexpr utf8 kDamageGear[] = "squadDamage";
            static constexpr utf8 kCoverGear[]  = "squadCover";
            static constexpr utf8 kBurstGear[]  = "squadBurst";
        };
    } // namespace

    SquadBattleDemoComponent::SquadBattleDemoComponent( GameObject& owner )
        : GameModeComponent{ owner }
    {
    }

    SquadBattleDemoComponent::~SquadBattleDemoComponent() = default;

    bool SquadBattleDemoComponent::startGame()
    {
        if ( loadRequired( _weaponPath, _pWeapons ) == false || loadRequired( _projectilePath, _pProjectiles ) == false )
            return false;
        if ( loadRequired( _elementPath, _pElements ) == false || loadRequired( _boonPath, _pBoons ) == false )
            return false;
        if ( _pBoons->validateStatNames( SquadBattleDemoComponentInternal::kArrBoon ) == false )
            return false;

        _boonRandom.setSeed( _seed );
        _listBasePosition.clear();
        _listBaseScale.clear();
        for ( const GameObjectHandle handle : _listMemberObject )
        {
            const MeshComponent* const pMesh = findOn<MeshComponent>( handle );
            if ( pMesh == nullptr )
            {
                SW_LOG_ERROR_ID( "SquadBattleDemo.MemberModelMissing", "분대원 모형 오브젝트에 MeshComponent 가 없다" );
                return false;
            }
            _listBasePosition.push_back( pMesh->getLocalPosition() );
            _listBaseScale.push_back( pMesh->getLocalScale() );
        }
        const SkeletalMeshComponent* const pPortrait = findOn<SkeletalMeshComponent>( _portraitObject );
        if ( pPortrait == nullptr )
        {
            SW_LOG_ERROR_ID( "SquadBattleDemo.PortraitMissing", "일러스트 오브젝트에 SkeletalMeshComponent 가 없다" );
            return false;
        }
        _listBasePosition.push_back( pPortrait->getLocalPosition() );
        _listBaseScale.push_back( pPortrait->getLocalScale() );
        _listSpringOffset.assign( _listBasePosition.size(), 0.0f );
        _listSpringSpeed.assign( _listBasePosition.size(), 0.0f );
        _listLastAmmo.assign( _listMemberObject.size(), 0 );
        _bRunning = false; // 판은 Start 버튼이 연다(입장 횟수를 쓰지 않고 판이 열리는 길이 없다)
        return true;
    }

    void SquadBattleDemoComponent::updateGame( GameSeconds frameTime )
    {
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr )
            return;
        static const hashed_string s_modeButton{ CommonInputActions::kSquadMode };
        static const hashed_string s_startButton{ CommonInputActions::kSquadStart };
        static const hashed_string s_pick1Button{ CommonInputActions::kSquadPick1 };
        static const hashed_string s_pick2Button{ CommonInputActions::kSquadPick2 };
        static const hashed_string s_pick3Button{ CommonInputActions::kSquadPick3 };
        static const hashed_string s_touchButton{ CommonInputActions::kSquadTouch };
        static const hashed_string s_switchButton{ CommonInputActions::kSquadSwitch };
        static const hashed_string s_aimModeButton{ CommonInputActions::kSquadAimMode };
        static const hashed_string s_aimNextButton{ CommonInputActions::kSquadAimNext };
        static const hashed_string s_burstButton{ CommonInputActions::kSquadBurst };
        static const hashed_string s_reloadButton{ CommonInputActions::kSquadReload };
        static const hashed_string s_fireButton{ CommonInputActions::kSquadFire };

        if ( pPawn->wasNamedButtonTriggered( s_modeButton ) )
            changeMode();
        if ( pPawn->wasNamedButtonTriggered( s_startButton ) )
            startRound();
        if ( pPawn->wasNamedButtonTriggered( s_pick1Button ) )
            pick( 0 );
        if ( pPawn->wasNamedButtonTriggered( s_pick2Button ) )
            pick( 1 );
        if ( pPawn->wasNamedButtonTriggered( s_pick3Button ) )
            pick( 2 );
        if ( pPawn->wasNamedButtonTriggered( s_touchButton ) )
            touchPortrait();

        if ( _bRunning )
        {
            if ( pPawn->wasNamedButtonTriggered( s_switchButton ) )
                _battle.switchControlled();
            if ( pPawn->wasNamedButtonTriggered( s_aimModeButton ) )
                _battle.toggleAimMode();
            if ( pPawn->wasNamedButtonTriggered( s_aimNextButton ) )
                _battle.cycleAim( _setup );
            if ( pPawn->wasNamedButtonTriggered( s_burstButton ) )
                (void)_battle.burst( _setup ); // 맡은 분대원이 없으면 아무 일도 없다
            if ( pPawn->wasNamedButtonTriggered( s_reloadButton ) )
                _battle.reload();

            const bool bFire = pPawn->isNamedButtonDown( s_fireButton );
            _battle.update( _setup, _pElements.get(), bFire, frameTime );
            _elapsed += frameTime.count();
            const bool bTimeOver = _mode == SquadMode::GuildBoss && _elapsed >= _guildTimeLimit.toSecondsFloat32();
            if ( _battle.getResult() != MatchResult::Ongoing || bTimeOver )
                finishRound();
        }
        updateViews( frameTime );
    }

    void SquadBattleDemoComponent::startRound()
    {
        if ( _bRunning || _listChoice.empty() == false ) // 축복을 고르기 전에는 다음 방이 없다
            return;
        if ( _mode == SquadMode::GuildBoss )
        {
            // 상용 서비스처럼 벽시계의 하루 경계(`_resetHour`)에서 입장 횟수가 다시 찬다
            _guild.advanceDay( _guildRules, PeriodicProgress::computeDay( DeterministicRunUtil::nowUnixMilliseconds().toSeconds(), _guildRules._resetHour ) );
            if ( _guild.trySpend( _guildRules, _guildAllowance, 1 ) == false )
                return;
        }

        SquadBattle::Modifiers modifiers{};
        if ( _mode == SquadMode::Tower )
        {
            if ( _bCleared )
                ++_floor;
            if ( _listTowerScale.empty() == false )
                modifiers._bossHPScale = _listTowerScale[static_cast<size_t>( MathUtil::min( _floor, static_cast<int32>( _listTowerScale.size() ) ) - 1 )];
        }
        else if ( _mode == SquadMode::Dungeon )
        {
            if ( _bCleared )
                ++_room;
            StatBlock stats;
            _build.computeStats( *_pBoons, stats );
            modifiers._damageScale        = 1.0f + stats.getValue( hashed_string( SquadBattleDemoComponentInternal::kDamageBoon ) );
            modifiers._coverScale         = 1.0f + stats.getValue( hashed_string( SquadBattleDemoComponentInternal::kCoverBoon ) );
            modifiers._burstDurationScale = 1.0f + stats.getValue( hashed_string( SquadBattleDemoComponentInternal::kBurstBoon ) );
        }
        else if ( _mode == SquadMode::GuildBoss )
        {
            modifiers._bossHPScale = _guildBossScale;
        }
        applyGear( modifiers );

        _bCleared = false;
        _elapsed  = 0.0f;
        _bRunning = _battle.start( _setup, *_pWeapons, *_pProjectiles, modifiers, _seed );
        if ( _bRunning == false )
        {
            SW_LOG_ERROR_ID( "SquadBattleDemo.StartFailed", "분대전을 열지 못했다. 분대 · 부위 · 무기 표를 확인한다" );
            return;
        }
        for ( size_t member = 0; member < _listLastAmmo.size(); ++member )
        {
            const SquadMemberState* const pState = _battle.findMember( static_cast<int32>( member ) );
            _listLastAmmo[member]                = pState != nullptr ? pState->_weapon.getMagazineAmmo() : 0;
        }
    }

    void SquadBattleDemoComponent::applyGear( SquadBattle::Modifiers& inoutModifiers )
    {
        const CharacterEquipmentComponent* const pGear = getOwner().getComponent<CharacterEquipmentComponent>();
        if ( pGear == nullptr )
            return;
        const auto percent = [pGear]( const utf8* pStat )
        { return pGear->computeEquippedStat( hashed_string( pStat ) ); };
        const float32 damage = percent( SquadBattleDemoComponentInternal::kDamageGear );
        inoutModifiers._damageScale *= 1.0f + damage / constant::ratio::kPercent<float32>;
        inoutModifiers._coverScale *= 1.0f + percent( SquadBattleDemoComponentInternal::kCoverGear ) / constant::ratio::kPercent<float32>;
        inoutModifiers._burstDurationScale *= 1.0f + percent( SquadBattleDemoComponentInternal::kBurstGear ) / constant::ratio::kPercent<float32>;
        _gearDamagePercent = static_cast<int32>( damage );
    }

    void SquadBattleDemoComponent::finishRound()
    {
        _bRunning       = false;
        const bool bWin = _battle.getResult() == MatchResult::Win;
        _bCleared       = bWin;
        if ( _mode == SquadMode::Tower && bWin )
        {
            _highestFloor = MathUtil::max( _highestFloor, _floor );
        }
        else if ( _mode == SquadMode::Dungeon && bWin )
        {
            _build.roll( *_pBoons, RunBuild::makeMask( RunUpgradeType::Boon ), SquadBattleDemoComponentInternal::kChoiceCount, _boonRandom, _listChoice );
        }
        else if ( _mode == SquadMode::Dungeon )
        {
            _build.clear();
            _boonCount = 0;
            _room      = 1;
        }
        else if ( _mode == SquadMode::GuildBoss )
        {
            _guildBest = MathUtil::max( _guildBest, _battle.getTotalDamage() );
        }
    }

    void SquadBattleDemoComponent::changeMode()
    {
        _mode     = _mode == SquadMode::GuildBoss ? SquadMode::Boss : static_cast<SquadMode>( static_cast<uint8>( _mode ) + 1 );
        _bRunning = false;
        _bCleared = false;
        _listChoice.clear();
    }

    void SquadBattleDemoComponent::pick( int32 index )
    {
        if ( _listChoice.empty() == false )
        {
            if ( index < static_cast<int32>( _listChoice.size() ) && _build.take( *_pBoons, _listChoice[static_cast<size_t>( index )] ) )
            {
                ++_boonCount;
                _listChoice.clear();
            }
            return;
        }
        DialogueRunnerComponent* const pRunner = findOn<DialogueRunnerComponent>( _portraitObject );
        if ( pRunner != nullptr )
            (void)pRunner->selectChoice( index ); // 선택을 기다리는 때만 듣는다
    }

    void SquadBattleDemoComponent::touchPortrait()
    {
        DialogueRunnerComponent* const pRunner = findOn<DialogueRunnerComponent>( _portraitObject );
        if ( pRunner == nullptr || pRunner->getState() == DialogueRunnerState::WaitingForChoice )
            return;
        if ( _listSpringSpeed.empty() == false )
            _listSpringSpeed.back() += SquadBattleDemoComponentInternal::kTouchKick;
        PlanarSkinComponent* const pSkin = findOn<PlanarSkinComponent>( _portraitObject );
        if ( pSkin != nullptr )
            pSkin->playReaction();
        if ( pRunner->getState() == DialogueRunnerState::ShowingDialogue )
        {
            (void)pRunner->advance();
            return;
        }
        pRunner->setListener( getOwner().getHandle() );
        if ( pRunner->startDialogue() )
            ++_touches;
    }

    void SquadBattleDemoComponent::updateViews( GameSeconds frameTime )
    {
        const float32 step = frameTime.count();
        for ( size_t index = 0; index < _listSpringOffset.size(); ++index )
        {
            float32& speed  = _listSpringSpeed[index];
            float32& offset = _listSpringOffset[index];
            speed += ( -SquadBattleDemoComponentInternal::kSpringStiffness * offset - SquadBattleDemoComponentInternal::kSpringDamping * speed ) * step;
            offset += speed * step;
        }
        for ( size_t member = 0; member < _listMemberObject.size(); ++member )
        {
            MeshComponent* const          pMesh  = findOn<MeshComponent>( _listMemberObject[member] );
            const SquadMemberState* const pState = _battle.findMember( static_cast<int32>( member ) );
            if ( pMesh == nullptr || pState == nullptr )
                continue;
            const int32 ammo = pState->_weapon.getMagazineAmmo();
            if ( ammo < _listLastAmmo[member] )
                _listSpringSpeed[member] += SquadBattleDemoComponentInternal::kShotKick;
            _listLastAmmo[member] = ammo;

            const float32 height = pState->_cover._bFiring ? 1.0f : SquadBattleDemoComponentInternal::kCoverHeight;
            float3        scale  = _listBaseScale[member];
            scale._y *= height;
            float3 position = _listBasePosition[member];
            position._x += _listSpringOffset[member];
            position._y *= height;
            pMesh->setLocalScale( scale );
            pMesh->setLocalPosition( position );
        }
        SkeletalMeshComponent* const pPortrait = findOn<SkeletalMeshComponent>( _portraitObject );
        if ( pPortrait != nullptr && _listBasePosition.empty() == false )
        {
            float3 position = _listBasePosition.back();
            position._x += _listSpringOffset.back();
            pPortrait->setLocalPosition( position );
        }
    }

    int32 SquadBattleDemoComponent::getPartHP( const hashed_string& partID ) const
    {
        for ( size_t part = 0; part < _setup._listPart.size(); ++part )
        {
            if ( _setup._listPart[part]._id == partID )
                return _battle.getPartHP( static_cast<int32>( part ) );
        }
        return SquadBattleDemoComponentInternal::kNoPart;
    }

    int32 SquadBattleDemoComponent::getAimedPart() const
    {
        const optional<int32> part = _battle.findAimedPart( _setup );
        return part.has_value() ? *part : SquadBattleDemoComponentInternal::kNoPart;
    }

    int32 SquadBattleDemoComponent::getAmmo() const
    {
        const SquadMemberState* const pState = _battle.findMember( _battle.getControlled() );
        return pState != nullptr ? pState->_weapon.getMagazineAmmo() : 0;
    }

    int32 SquadBattleDemoComponent::getPosture() const
    {
        const SquadMemberState* const pState = _battle.findMember( _battle.getControlled() );
        return pState != nullptr && pState->_cover._bFiring ? 1 : 0;
    }

    int32 SquadBattleDemoComponent::getSway() const
    {
        float32 largest = 0.0f;
        for ( const float32 offset : _listSpringOffset )
        {
            largest = MathUtil::max( largest, MathUtil::abs( offset ) );
        }
        return MathUtil::roundToIntClamped<int32>( largest * SquadBattleDemoComponentInternal::kMillimetersPerMeter );
    }

    int32 SquadBattleDemoComponent::getGuildTries() const
    {
        return _guild.getRemaining( _guildRules, _guildAllowance );
    }

    int32 SquadBattleDemoComponent::getGuildRank() const
    {
        if ( _guildBest <= 0 )
            return 0;
        int32 rank = 1;
        for ( const int32 damage : _listGuildDamage )
        {
            if ( damage > _guildBest )
                ++rank;
        }
        return rank;
    }

    void SquadBattleDemoComponent::serializeGameState( StateIO& io )
    {
        io.header( SquadBattleDemoComponentInternal::kStateFormat ); // 진행은 상태 칸이라 `reflectedAs` 가 싣는다
    }
} // namespace sw

#include "SquadBattleDemoComponent.cpp.gen.inl"
