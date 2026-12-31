/**
 * @file CinematicActionDemoComponent.h
 * @brief 시네마틱 액션 어드벤처 요소의 시연입니다. 회수 무기 · 처형 · 분노 · 듣기 · 동행 · 장치 · 수집품 · 제작 · 진동을 런타임 규칙에 잇습니다.
 * @details 시나리오: `dev/game/automation/gameplay/action_adventure.scenario.xml`(무대 maps/gameplay/action_adventure_demo). 조작은 개발 명령 `cine.*`(`Hub/Dev/CinematicActionDemoDevEntries.cpp`) 입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Platform/Input/Device/MicrophoneDevice.h"
#include "Engine/Platform/Input/Feedback/HapticEffectDef.h"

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
    class InventoryComponent;

    /** @brief 재질 하나를 만졌을 때의 진동입니다. */
    REFLECT()
    struct CinematicSurfaceHaptic
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _surface{};
        PROPERTY()
        AssetRef<HapticEffectDef> _effect{};
    };

    /**
     * @class CinematicActionDemoComponent
     * @brief 씬에 이름으로 놓인 플레이어 · 동행 · 적 · 수집품을 규칙에 잇고 결과를 상태 칸에 적습니다.
     */
    REFLECT( Category = "FeatureDemo", DisplayName = "Cinematic Action Demo", Tooltip = "Returning weapon, finisher, listen mode, companion, gadgets, collectibles and field crafting" )
    class CinematicActionDemoComponent : public GameModeComponent
    {
    public:
        REFLECT_BODY();

        static constexpr float32 kHandHeight = 1.0f; ///< 발에서 손까지의 높이(m)

        explicit CinematicActionDemoComponent( GameObject& owner );
        ~CinematicActionDemoComponent() override;

        /** @brief 플레이어 동의와 연령 제한이 모두 마이크를 허용하는지입니다. */
        FUNCTION( Watch = "Cine.MicrophoneAllowed", Tooltip = "Consent setting and age rating both allow the microphone" )
        bool canUseMicrophone() const;

        /** @brief @p pObject 의 월드 자리입니다. 오브젝트나 씬 컴포넌트가 없으면 원점입니다. */
        static float3 readPosition( const GameObject* pObject );

    protected:
        void               serializeGameState( StateIO& io ) override;
        [[nodiscard]] bool startGame() override;
        void               updateGame( GameSeconds frameTime ) override;

    private:
        FUNCTION( TestCallable )
        GameObject* findByName( const hashed_string& name );
        /** @brief 플레이어의 열린 가방입니다. 플레이어 · 가방이 없거나 열기 전이면 nullptr 입니다. */
        FUNCTION( TestCallable )
        InventoryComponent* findPlayerBag();
        /** @brief 살아 있는 적 @p enemyName 의 번호입니다. 없으면 `_listHealth` 크기입니다. */
        FUNCTION( TestCallable )
        size_t findLivingEnemy( const hashed_string& enemyName ) const;
        /** @brief 적 @p index 에 피해를 줍니다. 0 이하가 되면 쓰러집니다. */
        FUNCTION( TestCallable )
        void damageEnemy( size_t index, float32 damage );
        FUNCTION( TestCallable )
        void speak( const utf8* pEventName );
        FUNCTION( TestCallable )
        void touch( const utf8* pSurface );
        void stockBag();
        void updateWeapon( GameSeconds frameTime, const float3& hand );
        void updateEnemies();
        void updateListen( GameSeconds frameTime, const float3& listener );
        void updateCompanion( GameSeconds frameTime, const float3& playerPosition );
        void updateJet( GameSeconds frameTime, GameObject& player );
        void updatePickups( const float3& playerPosition );
        void updateBench( GameSeconds frameTime );
        void updateBreath( GameSeconds frameTime, const float3& playerPosition );
        /** @brief 입김 한 번을 `_breathPosition` 에서 바람으로 냅니다. 게임 스레드, 틱 밖입니다. */
        void applyBreathWind( GameObjectManager& manager ) const;
        FUNCTION( TestCallable )
        void showFinisherCamera( bool bFinisher );

    private:
        PROPERTY( Category = "Data", DisplayName = "Recipes" )
        AssetRef<RecipeCatalog> _recipePath{};
        PROPERTY( Category = "Data", DisplayName = "Surface Haptics" )
        vector<CinematicSurfaceHaptic> _listSurfaceHaptic{};
        PROPERTY( Required, Category = "Data", DisplayName = "Bark Lines" )
        AssetRef<BarkCatalog> _barkLines{};
        PROPERTY( Category = "Actors", DisplayName = "Player" )
        hashed_string _playerName{};
        PROPERTY( Category = "Actors", DisplayName = "Companion" )
        hashed_string _companionName{};
        PROPERTY( Category = "Actors", DisplayName = "Weapon" )
        hashed_string _weaponName{};
        PROPERTY( Category = "Actors", DisplayName = "Lever" )
        hashed_string _leverName{};
        PROPERTY( Category = "Actors", DisplayName = "Workbench" )
        hashed_string _workbenchName{};
        PROPERTY( Category = "Actors", DisplayName = "Barrel" )
        hashed_string _barrelName{};
        PROPERTY( Category = "Actors", DisplayName = "Camera" )
        hashed_string _cameraName{};
        PROPERTY( Required, Category = "Rules", DisplayName = "Workbench Station", Tooltip = "Station (Recipe station) the workbench stands for when the weapon is modified" )
        hashed_string _workbenchStation{};
        PROPERTY( DefaultName, Category = "Camera", DisplayName = "Follow Preset", Tooltip = "Camera preset (*.cameras.xml) while playing" )
        hashed_string _followPreset{ "follow" };
        PROPERTY( DefaultName, Category = "Camera", DisplayName = "Finisher Preset", Tooltip = "Camera preset shown during a finisher" )
        hashed_string _finisherPreset{ "finisher" };
        PROPERTY( Category = "Actors", DisplayName = "Enemies" )
        vector<hashed_string> _listEnemyName{};
        PROPERTY( Category = "Actors", DisplayName = "Collectibles" )
        vector<hashed_string> _listCollectibleName{};
        PROPERTY( Category = "Items", DisplayName = "Start Items" )
        vector<hashed_string> _listStartItem{};
        PROPERTY( Category = "Rules", DisplayName = "Weapon" )
        ReturningWeaponRules _weaponRules{};
        PROPERTY( Category = "Rules", DisplayName = "Rage" )
        AwakeningRules _rageRules{};
        PROPERTY( Category = "Rules", DisplayName = "Finisher" )
        FinisherRule _finisherRule{};
        PROPERTY( Category = "Rules", DisplayName = "Modified Damage Scale", Min = 1.0 )
        float32 _modDamageScale{ 1.5f };
        PROPERTY( Category = "Rules", DisplayName = "Listen" )
        ListenModeRules _listenModeRules{};
        PROPERTY( Category = "Rules", DisplayName = "Gadget" )
        GadgetRules _gadgetRules{};
        PROPERTY( Category = "Rules", DisplayName = "Breath" )
        BreathRules _breathRules{};
        PROPERTY( Category = "Rules", DisplayName = "Breath Wind Speed", Min = 0.0 )
        float32 _breathWindSpeed{ 6.0f };
        PROPERTY( Category = "Rules", DisplayName = "Enemy Health", Min = 1.0 )
        float32 _enemyHealth{ 100.0f };
        PROPERTY( Category = "Rules", DisplayName = "Upgrade Time", Min = 0.0, Units = s )
        Duration _upgradeTime{ Duration::fromSeconds( 1.5f ) };

        PROPERTY( RuntimeState )
        AwakeningGauge _rage{};
        PROPERTY( RuntimeState )
        CollectibleLog _collected{};
        PROPERTY( RuntimeState )
        float32 _playerHealth{ 50.0f };
        PROPERTY( RuntimeState )
        int32 _finisherCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _barkCount{ 0 };
        PROPERTY( RuntimeState )
        hashed_string _lineID{}; ///< 마지막으로 말한 줄
        PROPERTY( RuntimeState )
        int32 _heardCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _collectedCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _downCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _punchCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _modCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _craftCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _breathCount{ 0 };
        PROPERTY( RuntimeState )
        bool _bPuzzleSolved{ false }; ///< NOLINT(sw-bool-flag): 리플렉션 감시 칸이라 주소가 필요하다
        PROPERTY( RuntimeState )
        bool _bEnraged{ false }; ///< NOLINT(sw-bool-flag): 리플렉션 감시 칸이라 주소가 필요하다
        PROPERTY( RuntimeState )
        bool _bPerfectCatch{ false }; ///< NOLINT(sw-bool-flag): 리플렉션 감시 칸이라 주소가 필요하다
        PROPERTY( RuntimeState )
        hashed_string _weaponPhase{};
        PROPERTY( RuntimeState )
        hashed_string _surfaceName{}; ///< 마지막으로 진동을 낸 재질

        PROPERTY( NoSave )
        uint8 _bGroundRead : 1;
        PROPERTY( NoSave )
        uint8 _bBagFilled : 1;
        PROPERTY( NoSave )
        bool _bListenHeld{ false }; ///< NOLINT(sw-bool-flag): 개발 명령의 짝 클래스가 `PrivateField` 로 써서 주소가 필요하다
        PROPERTY( NoSave )
        bool _bJetHeld{ false }; ///< NOLINT(sw-bool-flag): 개발 명령의 짝 클래스가 `PrivateField` 로 써서 주소가 필요하다
        PROPERTY( NoSave )
        bool                         _bPuzzleOrdered{ false }; ///< NOLINT(sw-bool-flag): 개발 명령의 짝 클래스가 `PrivateField` 로 써서 주소가 필요하다
        BoundAssetRef<RecipeCatalog> _pRecipes;
        BoundAssetRef<BarkCatalog>   _pBarkLines;
        // 아래 NoSave 칸은 `startGame` 이 다시 세우고 저장하지 않는다(`serializeGameState` 의 shortcut)
        PROPERTY( NoSave )
        vector<BoundAssetRef<HapticEffectDef>> _listHaptic; ///< `_listSurfaceHaptic` 와 같은 순서
        PROPERTY( NoSave )
        unique_ptr<Crafter> _pCrafter;
        PROPERTY( NoSave )
        ReturningWeapon _weapon;
        PROPERTY( NoSave )
        BarkState _barkState;
        PROPERTY( NoSave )
        ListenMode _listenMode;
        PROPERTY( NoSave )
        GadgetSlot _gadget;
        PROPERTY( NoSave )
        float32 _groundHeight{ 0.0f };
        PROPERTY( NoSave )
        MicrophoneDevice _microphone;
        PROPERTY( NoSave )
        BreathDetector _breathDetector;
        PROPERTY( NoSave )
        float3 _breathPosition{};
        PROPERTY( NoSave )
        float32 _fedBreath{ 0.0f }; ///< 마이크 대신 쓸 입김 세기(개발 명령 `cine.breath`). 0 이면 마이크를 읽는다
        PROPERTY( CustomSave )
        vector<float32> _listHealth;
        PROPERTY( NoSave )
        vector<uint8> _listAlerted; ///< 경보를 이미 외친 적
        PROPERTY( NoSave )
        vector<uint8> _listBodySeen;
        PROPERTY( NoSave )
        vector<uint8> _listStaggered; ///< 동행이 비틀거리게 한 적
        PROPERTY( NoSave )
        Countdown _finisherShot;
        PROPERTY( NoSave )
        Countdown _upgrading;
        PROPERTY( NoSave )
        hashed_string _upgradeRecipeID;
    };
} // namespace sw
