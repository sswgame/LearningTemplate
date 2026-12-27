/**
 * @file VelmoraHeroGameModeComponent.h
 * @brief 벨모라의 영웅 규칙 — 회수 무기 · 분노와 처형 · 듣기 · 동행 · 능력 장치 · 수집품 · 현장 제작과 무기 개조, 서로 부르고 동료의 몸에 반응하는 적.
 * @details 규칙은 `Runtime` 의 것(`ReturningWeapon` · `FinisherRule` · `ListenMode` · `BarkState` · `GadgetSlot` · `CollectibleLog` · `Crafter`)이고 여기서는 벨모라의 판에 잇는다.
 *          지역(`AdventureGameModeComponent`)과 지역 전투(`VelmoraEncounterGameModeComponent`) 뒤에 같은 오브젝트에 붙는다. 적은 룸의 것이라 전투 디렉터를 거쳐 친다.
 *          입력 · 그리기 · 카메라는 `VelmoraHeroViewComponent` 다. 시나리오: `dev/game/automation/velmora/velmora_hero.scenario.xml`.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Gameplay/Behavior/FlagName.h"
#include "Engine/Platform/Input/Feedback/HapticEffectDef.h"

#include "Game/Framework/Kits/Genre/Action/ActionCombat/ActionCombatRoom.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Character/AI/ListenMode.h"
#include "Game/Framework/Runtime/Character/Combat/AwakeningGauge.h"
#include "Game/Framework/Runtime/Character/Combat/FinisherRule.h"
#include "Game/Framework/Runtime/Character/Combat/Weapon/ReturningWeapon.h"
#include "Game/Framework/Runtime/Character/Movement/GadgetSlot.h"
#include "Game/Framework/Runtime/Gameplay/Dialogue/BarkState.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/RecipeCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Collection/CollectibleLog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AdventureGameModeComponent;
    class VelmoraEncounterGameModeComponent;

    /** @brief 영웅 입력 한 프레임치입니다. 누름은 걸음이 쓸 때까지 모으고, 누르고 있음은 마지막 값을 쓴다. */
    struct VelmoraHeroCommand
    {
        bool _bThrow{ false };      ///< 던지기 · 불러들이기
        bool _bRage{ false };       ///< 분노
        bool _bFinish{ false };     ///< 처형
        bool _bAssist{ false };     ///< 동행에게 도움 요청
        bool _bSwapGadget{ false }; ///< 장치 갈아 끼우기
        bool _bGadget{ false };     ///< 장치 쓰기 누름(팔)
        bool _bCraft{ false };      ///< 만들기 · 작업대 개조
        bool _bGadgetHeld{ false }; ///< 장치를 누르고 있다(분사)
        bool _bListenHeld{ false }; ///< 듣기를 누르고 있다
    };

    /** @brief 지역에 숨긴 수집품 하나입니다. */
    REFLECT()
    struct VelmoraCollectibleDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Units = m, Tooltip = "Plane (x, z) position" )
        float2 _position{};
    };

    /**
     * @class VelmoraHeroGameModeComponent
     * @brief 영웅의 재주와 동행을 벨모라의 판에 잇습니다.
     */
    REFLECT( Category = "Velmora", DisplayName = "Velmora Hero Game Mode",
             Tooltip = "Returning weapon, rage and finisher, listen mode, companion, gadgets, collectibles, field crafting and enemy alarm of Velmora" )
    class VelmoraHeroGameModeComponent : public GameModeComponent
    {
    public:
        REFLECT_BODY();

        static constexpr StateFormatDesc kStateFormat{ "VLHR" };

        explicit VelmoraHeroGameModeComponent( GameObject& owner );
        ~VelmoraHeroGameModeComponent() override;

        /** @brief 이번 프레임의 영웅 입력을 넘깁니다. 판이 열리지 않았으면 false 입니다. */
        [[nodiscard]] bool submitHeroInput( const VelmoraHeroCommand& command );

        // ---- 읽기(클라이언트 · 감시 값) ----
        const ReturningWeapon&               getWeapon() const { return _weapon; }
        const float2&                        getCompanionPosition() const { return _companionPosition; }
        const vector<float2>&                getHeardPositions() const { return _listHeardPosition; }
        const vector<VelmoraCollectibleDef>& getCollectibleDefs() const { return _listCollectible; }
        const CollectibleLog&                getCollected() const { return _collected; }
        const float2&                        getWorkbenchPosition() const { return _workbenchPosition; }
        const float2&                        getLeverPosition() const { return _leverPosition; }
        float32                              getHeight() const { return _height; }
        bool                                 isFinisherShot() const { return _finisherShot.isActive(); }
        bool                                 isUpgrading() const { return _upgrading.isActive(); }
        FUNCTION( Watch = "VelmoraHero.Weapon", Tooltip = "ReturningWeaponPhase name of the thrown weapon" )
        ReturningWeaponPhase getWeaponPhase() const { return _weapon.getPhase(); }
        FUNCTION( Watch = "VelmoraHero.WeaponHits", Tooltip = "Hits of the thrown weapon this game" )
        int32 getWeaponHitCount() const { return _weaponHitCount; }
        FUNCTION( Watch = "VelmoraHero.Enraged", Tooltip = "1 while the rage holds" )
        int32 getEnragedValue() const { return _rage.isActive() ? 1 : 0; }
        FUNCTION( Watch = "VelmoraHero.Finishers", Tooltip = "Finishers performed" )
        int32 getFinisherCount() const { return _finisherCount; }
        FUNCTION( Watch = "VelmoraHero.Heard", Tooltip = "Enemies shown by listen mode" )
        int32 getHeardCount() const { return static_cast<int32>( _listHeardPosition.size() ); }
        FUNCTION( Watch = "VelmoraHero.Awake", Tooltip = "Living enemies that noticed the player" )
        int32 getAwakeCount() const { return _awakeCount; }
        FUNCTION( Watch = "VelmoraHero.Calls", Tooltip = "Enemies woken by another enemy's call" )
        int32 getCallCount() const { return _callCount; }
        FUNCTION( Watch = "VelmoraHero.Bodies", Tooltip = "Enemies woken by finding a body" )
        int32 getBodyFoundCount() const { return _bodyFoundCount; }
        FUNCTION( Watch = "VelmoraHero.Collected", Tooltip = "Collectibles found" )
        int32 getCollectedCount() const { return static_cast<int32>( _collected.getCount() ); }
        FUNCTION( Watch = "VelmoraHero.Crafted", Tooltip = "Field crafts" )
        int32 getCraftCount() const { return _craftCount; }
        FUNCTION( Watch = "VelmoraHero.Mods", Tooltip = "Weapon modifications" )
        int32 getModCount() const { return _modCount; }
        FUNCTION( Watch = "VelmoraHero.Gadget", Tooltip = "GadgetKind name of the gadget" )
        GadgetKind getGadgetKind() const { return _gadgetKind; }
        FUNCTION( Watch = "VelmoraHero.Height", Tooltip = "Height of the jet hover (m)" )
        float32 getHeightValue() const { return _height; }
        FUNCTION( Watch = "VelmoraHero.Punches", Tooltip = "Hits of the extending arm" )
        int32 getPunchCount() const { return _punchCount; }
        FUNCTION( Watch = "VelmoraHero.Line", Tooltip = "Last bark line" )
        string describeLastLine() const { return string( _lineID.c_str() ); }

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateGame( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        void updateAwareness( const float2& player, VelmoraEncounterGameModeComponent& encounter );
        void updateWeapon( GameSeconds frameTime, const AdventureGameModeComponent& director, VelmoraEncounterGameModeComponent& encounter );
        void updateListen( GameSeconds frameTime, const float2& player, bool bHeld );
        void updateGadget( GameSeconds frameTime, const VelmoraHeroCommand& command, const float2& player, VelmoraEncounterGameModeComponent& encounter );
        void updateCompanion( GameSeconds frameTime, const float2& player, AdventureGameModeComponent& director );
        void updatePickups( const float2& player, AdventureGameModeComponent& director );
        void updateBench( GameSeconds frameTime );
        void finishEnemy( const float2& player, AdventureGameModeComponent& director, VelmoraEncounterGameModeComponent& encounter );
        void assist( const float2& player, VelmoraEncounterGameModeComponent& encounter );
        void craft( const float2& player );
        /** @brief 적 @p index 를 치고 알아채게 합니다. 분노 게이지가 찹니다. 맞았으면 true 입니다. */
        bool hitEnemy( uint32 index, float32 damage, VelmoraEncounterGameModeComponent& encounter );
        /** @brief @p from 에서 가장 가까운 산 적입니다. 없으면 nullptr 입니다. */
        const ActionCombatRoomEnemy* findNearestEnemy( const float2& from ) const;
        void                         speak( const utf8* pEventName );
        void                         playHaptic( const BoundAssetRef<HapticEffectDef>& pEffect );

    private:
        PROPERTY( Required, Category = "Data", DisplayName = "Hit Haptic" )
        AssetRef<HapticEffectDef> _hitHaptic{};
        PROPERTY( Required, Category = "Data", DisplayName = "Metal Haptic" )
        AssetRef<HapticEffectDef> _metalHaptic{};
        PROPERTY( Required, Category = "Data", DisplayName = "Wood Haptic" )
        AssetRef<HapticEffectDef> _woodHaptic{};
        PROPERTY( Category = "Data", DisplayName = "Bark Lines", Tooltip = "Speaker and line id are the subtitle text, or localization keys" )
        vector<BarkLineDef> _listBarkLine{};
        PROPERTY( Category = "World", DisplayName = "Collectibles" )
        vector<VelmoraCollectibleDef> _listCollectible{};
        PROPERTY( Category = "World", DisplayName = "Collection Gold", Tooltip = "Paid once when every collectible is found", Min = 0 )
        int32 _collectionGold{ 30 };
        PROPERTY( Category = "World", DisplayName = "Workbench", Units = m )
        float2 _workbenchPosition{};
        PROPERTY( Category = "World", DisplayName = "Lever", Units = m )
        float2 _leverPosition{};
        PROPERTY( Category = "World", DisplayName = "Lever Flag" )
        FlagName _leverFlag{};
        PROPERTY( Category = "World", DisplayName = "Lever Gold", Min = 0 )
        int32 _leverGold{ 15 };
        PROPERTY( Category = "World", DisplayName = "Barrel Object" )
        hashed_string _barrelName{};
        PROPERTY( Category = "Alarm", DisplayName = "Dormant Region", Tooltip = "Enemies of this region start unaware" )
        hashed_string _dormantRegion{};
        PROPERTY( Category = "Alarm", DisplayName = "Sight Radius", Min = 0.0, Units = m )
        float32 _sightRadius{ 5.0f };
        PROPERTY( Category = "Alarm", DisplayName = "Call Radius", Min = 0.0, Units = m )
        float32 _callRadius{ 4.0f };
        PROPERTY( Category = "Alarm", DisplayName = "Corpse Radius", Min = 0.0, Units = m )
        float32 _corpseRadius{ 6.0f };
        PROPERTY( Category = "Alarm", DisplayName = "Awake Noise Radius", Min = 0.0, Units = m )
        float32 _awakeNoiseRadius{ 20.0f };
        PROPERTY( Category = "Alarm", DisplayName = "Unaware Noise Radius", Min = 0.0, Units = m )
        float32 _dormantNoiseRadius{ 14.0f };
        PROPERTY( Category = "Rules", DisplayName = "Weapon" )
        ReturningWeaponRules _weaponRules{};
        PROPERTY( Category = "Rules", DisplayName = "Rage" )
        AwakeningRules _rageRules{};
        PROPERTY( Category = "Rules", DisplayName = "Finisher" )
        FinisherRule _finisherRule{};
        PROPERTY( Category = "Rules", DisplayName = "Listen" )
        ListenModeRules _listenModeRules{};
        PROPERTY( Category = "Rules", DisplayName = "Gadget" )
        GadgetRules _gadgetRules{};
        PROPERTY( Category = "Rules", DisplayName = "Field Recipe" )
        hashed_string _fieldRecipe{};
        PROPERTY( Category = "Rules", DisplayName = "Modification Recipe" )
        hashed_string _modRecipe{};
        PROPERTY( Required, Category = "Rules", DisplayName = "Workbench Station", Tooltip = "Station (Recipe station) the workbench stands for when the weapon is modified" )
        hashed_string _workbenchStation{};
        PROPERTY( Category = "Rules", DisplayName = "Upgrade Time", Min = 0.0, Units = s )
        Duration _upgradeTime{ Duration::fromSeconds( 1.5f ) };
        PROPERTY( Category = "Rules", DisplayName = "Modified Damage Scale", Min = 1.0 )
        float32 _modDamageScale{ 1.5f };
        PROPERTY( Category = "Rules", DisplayName = "Assist Range", Min = 0.0, Units = m )
        float32 _assistRange{ 8.0f };
        PROPERTY( Category = "Rules", DisplayName = "Assist Stagger", Min = 0.0, Units = s )
        Duration _assistStagger{ Duration::fromSeconds( 4 ) };

        PROPERTY( RuntimeState )
        AwakeningGauge _rage{};
        PROPERTY( RuntimeState )
        CollectibleLog _collected{};
        PROPERTY( RuntimeState )
        float2 _companionPosition{};
        PROPERTY( RuntimeState )
        float32 _height{ 0.0f };
        PROPERTY( RuntimeState )
        GadgetKind _gadgetKind{ GadgetKind::None };
        PROPERTY( RuntimeState )
        int32 _weaponHitCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _finisherCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _punchCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _craftCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _modCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _callCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _bodyFoundCount{ 0 };

        // `Transient` 칸은 저장하지 않는다 — `startGame` 이 처음 값으로 둔다.
        // shortcut: 날던 무기 · 장치 연료 · 대사 대기는 싣지 않아 전투 중 키 복원 뒤 무기는 손에, 연료는 가득이다. 던지기 중 리플레이 키가 어긋나면 `ReturningWeapon` · `GadgetSlot` 에 상태 칸을 단다.
        BoundAssetRef<RecipeCatalog>   _pRecipes;
        BoundAssetRef<HapticEffectDef> _pHitHaptic;
        BoundAssetRef<HapticEffectDef> _pMetalHaptic;
        BoundAssetRef<HapticEffectDef> _pWoodHaptic;
        PROPERTY( Transient )
        unique_ptr<Crafter> _pCrafter;
        PROPERTY( Transient )
        ReturningWeapon _weapon;
        PROPERTY( Transient )
        BarkState _barkState;
        PROPERTY( Transient )
        ListenMode _listenMode;
        PROPERTY( Transient )
        GadgetSlot _gadget;
        PROPERTY( Transient )
        VelmoraHeroCommand _command;
        PROPERTY( Transient )
        vector<ActionCombatRoomEnemy> _listEnemy; ///< 걸음마다 다시 채우는 룸의 적
        PROPERTY( Transient )
        vector<float2> _listHeardPosition;
        PROPERTY( RuntimeState )
        vector<uint32> _listNewlyAwake{}; ///< 다음 걸음에 외칠 적
        PROPERTY( RuntimeState )
        Countdown _finisherShot{};
        PROPERTY( RuntimeState )
        Countdown _upgrading{};
        PROPERTY( Transient )
        hashed_string _lineID;
        PROPERTY( Transient )
        int32 _awakeCount;
        PROPERTY( RuntimeState )
        uint8 _bFightSeen : 1; ///< 이 싸움의 적을 이미 처음 상태로 두었다
        PROPERTY( RuntimeState )
        uint8 _bLeverOrdered : 1;
    };
} // namespace sw
