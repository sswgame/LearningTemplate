/**
 * @file CinematicActionDemoComponent.cpp
 * @brief 시네마틱 액션 어드벤처 요소의 시연입니다. 회수 무기 · 처형 · 분노 · 듣기 · 동행 · 장치 · 수집품 · 제작 · 진동을 런타임 규칙에 잇습니다.
 * @details 시나리오: `dev/game/automation/gameplay/action_adventure.scenario.xml`(무대 maps/gameplay/action_adventure_demo). 조작은 개발 명령 `cine.*` 입니다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Platform/Input/Device/GamepadDevice.h"
#include "Engine/Platform/Input/Device/MicrophoneDevice.h"
#include "Engine/Platform/Input/Feedback/HapticEffectDef.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Rendering/Renderer/Interface/InstanceHighlight.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/AI/AIStimulusSourceComponent.h"
#include "Game/Framework/Runtime/Character/AI/ListenMode.h"
#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"
#include "Game/Framework/Runtime/Character/Combat/AwakeningGauge.h"
#include "Game/Framework/Runtime/Character/Combat/FinisherRule.h"
#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"
#include "Game/Framework/Runtime/Character/Combat/Weapon/ReturningWeapon.h"
#include "Game/Framework/Runtime/Character/Movement/GadgetSlot.h"
#include "Game/Framework/Runtime/Gameplay/Dialogue/BarkState.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/RecipeCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Collection/CollectibleLog.h"
#include "Game/Framework/Runtime/Gameplay/Stealth/StealthCorpseComponent.h"
#include "Game/Framework/Runtime/Gameplay/Stealth/StealthObserverComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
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

        explicit CinematicActionDemoComponent( GameObject& owner );
        ~CinematicActionDemoComponent() override;

        /** @brief 손의 무기를 @p targetName 쪽으로 던집니다. */
        [[nodiscard]] FUNCTION( DevCommand = "cine.throw", Tooltip = "Throw the returning weapon toward an object" )
        bool throwAt( const hashed_string& targetName );
        /** @brief 무기를 불러들입니다. 돌아오는 중 손에 닿기 직전이면 완벽한 받기입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "cine.recall", Tooltip = "Recall the returning weapon" )
        bool recallWeapon();
        /** @brief 분노 게이지가 가득이면 분노합니다. */
        [[nodiscard]] FUNCTION( DevCommand = "cine.rage", Tooltip = "Start the rage when the gauge is full" )
        bool startRage();
        /** @brief 비틀거리거나 빈사인 적 @p enemyName 을 처형합니다. */
        [[nodiscard]] FUNCTION( DevCommand = "cine.finish", Tooltip = "Finish a staggered or low-health enemy" )
        bool finish( const hashed_string& enemyName );
        /** @brief 듣기 모드 버튼입니다. 0 이 아니면 누른 것입니다. */
        FUNCTION( DevCommand = "cine.listen", Tooltip = "Hold (1) or release (0) listen mode" )
        void listen( float32 held ) { _bListenHeld = held != 0.0f ? SW_TRUE : SW_FALSE; }
        /** @brief 동행이 적 @p enemyName 을 비틀거리게 합니다. */
        [[nodiscard]] FUNCTION( DevCommand = "cine.assist", Tooltip = "Companion staggers an enemy" )
        bool assist( const hashed_string& enemyName );
        /** @brief 동행이 레버로 가서 퍼즐을 풉니다. */
        FUNCTION( DevCommand = "cine.puzzle", Tooltip = "Send the companion to the puzzle lever" )
        void solvePuzzle() { _bPuzzleOrdered = SW_TRUE; }
        /** @brief 장치를 갈아 끼웁니다(`jet` · `arm`). */
        [[nodiscard]] FUNCTION( DevCommand = "cine.equip", Tooltip = "Swap the gadget: jet or arm" )
        bool equip( const hashed_string& gadgetName );
        /** @brief 분사 버튼입니다. 0 이 아니면 누른 것입니다. */
        FUNCTION( DevCommand = "cine.jet", Tooltip = "Hold (1) or release (0) the jet" )
        void holdJet( float32 held ) { _bJetHeld = held != 0.0f ? SW_TRUE : SW_FALSE; }
        /** @brief 늘어나는 팔로 적을 칩니다. */
        [[nodiscard]] FUNCTION( DevCommand = "cine.punch", Tooltip = "Punch an enemy with the extending arm" )
        bool punch( const hashed_string& enemyName );
        /** @brief 그 자리에서 만듭니다(현장 제작). */
        [[nodiscard]] FUNCTION( DevCommand = "cine.craft", Tooltip = "Craft a field recipe from the player's bag" )
        bool craftField( const hashed_string& recipeID );
        /** @brief 작업대 곁에서 무기 개조를 시작합니다. 손질하는 시간이 지나면 끝납니다. */
        [[nodiscard]] FUNCTION( DevCommand = "cine.mod", Tooltip = "Start a weapon modification at the workbench" )
        bool modifyWeapon( const hashed_string& recipeID );

        /** @brief 플레이어 동의와 연령 제한이 모두 마이크를 허용하는지입니다. */
        FUNCTION( Watch = "Cine.MicrophoneAllowed", Tooltip = "Consent setting and age rating both allow the microphone" )
        bool canUseMicrophone() const;
        /** @brief 마이크를 켜고(1) 끕니다(0). 허용되지 않거나 장치가 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "cine.mic", Tooltip = "Open (1) or close (0) the microphone for breath input" )
        bool useMicrophone( float32 on );
        /** @brief 마이크 대신 쓸 입김 세기입니다. 0 이면 마이크를 읽습니다(장치 없는 시나리오가 씁니다). */
        FUNCTION( DevCommand = "cine.breath", Tooltip = "Feed a breath level instead of the microphone; 0 reads the microphone" )
        void feedBreath( float32 level ) { _fedBreath = level; }

    protected:
        void               serializeGameState( StateIO& io ) override;
        [[nodiscard]] bool startGame() override;
        void               updateGame( GameSeconds frameTime ) override;

    private:
        GameObject* findByName( const hashed_string& name );
        /** @brief 플레이어의 열린 가방입니다. 플레이어 · 가방이 없거나 열기 전이면 nullptr 입니다. */
        InventoryComponent* findPlayerBag();
        /** @brief 살아 있는 적 @p enemyName 의 번호입니다. 없으면 `_listHealth` 크기입니다. */
        size_t findLivingEnemy( const hashed_string& enemyName ) const;
        /** @brief 적 @p index 에 피해를 줍니다. 0 이하가 되면 쓰러집니다. */
        void damageEnemy( size_t index, float32 damage );
        void speak( const utf8* pEventName );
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
        void showFinisherCamera( bool bFinisher );

    private:
        PROPERTY( Category = "Data", DisplayName = "Recipes" )
        AssetRef<RecipeCatalog> _recipePath{};
        PROPERTY( Category = "Data", DisplayName = "Surface Haptics" )
        vector<CinematicSurfaceHaptic> _listSurfaceHaptic{};
        PROPERTY( Category = "Data", DisplayName = "Bark Lines" )
        vector<BarkLineDef> _listBarkLine{};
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
        uint8 _bListenHeld : 1;
        PROPERTY( NoSave )
        uint8 _bJetHeld : 1;
        PROPERTY( NoSave )
        uint8                        _bPuzzleOrdered : 1;
        BoundAssetRef<RecipeCatalog> _pRecipes;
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
        float32 _fedBreath{ 0.0f };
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

    namespace
    {
        struct CinematicActionDemoComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "FDCA" };
            static constexpr float32         kHandHeight       = 1.0f;
            static constexpr float32         kEnemyRadius      = 0.6f;
            static constexpr float32         kBarrelDamage     = 100.0f;
            static constexpr float32         kWalkSpeed        = 4.0f;
            static constexpr float32         kFollowDistance   = 2.0f;
            static constexpr float32         kArriveDistance   = 0.3f;
            static constexpr float32         kPickupDistance   = 1.0f;
            static constexpr float32         kBenchDistance    = 2.5f;
            static constexpr float32         kFallSpeed        = 6.0f;
            static constexpr float32         kBreathRadius     = 3.0f;
            static constexpr float32         kUpgradeSpinSpeed = 6.0f;
            static constexpr Duration        kFinisherShotTime = Duration::fromMilliseconds( 1200 );
            static constexpr float3          kHeardColor{ 0.4f, 0.9f, 1.0f };
            // `BarkState` 는 다른 모듈(DLL)이 내보내는 클래스라 그 멤버의 주소는 상수식이 아니다.
            static inline const utf8* const kArrBarkEvent[] = { BarkState::kEnemyAlertEvent, BarkState::kEnemyBodyEvent, BarkState::kEnragedEvent, BarkState::kFinisherEvent, BarkState::kAssistEvent,
                                                                BarkState::kPerfectCatchEvent, BarkState::kPuzzleSolvedEvent, BarkState::kCollectibleEvent };

            static float3 readPosition( const GameObject* pObject )
            {
                const SceneComponent* pScene = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
                return pScene != nullptr ? pScene->getWorldPosition() : float3{};
            }

            static void walk( GameObject& object, const float3& goal, float32 step )
            {
                SceneComponent* pScene = object.getPrimarySceneComponent();
                if ( pScene == nullptr )
                    return;
                const float3  from     = pScene->getWorldPosition();
                const float3  offset   = goal - from;
                const float32 distance = offset.getLength();
                if ( distance <= MathUtil::kLooseEpsilon )
                    return;
                pScene->setWorldPosition( distance <= step ? goal : from + offset * ( step / distance ) );
            }

            static void highlight( GameObject& object, InstanceHighlightStyle style )
            {
                object.forEachComponentOfType<MeshComponent>( [style]( MeshComponent* pMesh )
                { pMesh->setHighlight( style, kHeardColor, 1.0f ); } );
            }
        };
    } // namespace

    CinematicActionDemoComponent::CinematicActionDemoComponent( GameObject& owner )
        : GameModeComponent{ owner }
        , _bGroundRead{ SW_FALSE }
        , _bBagFilled{ SW_FALSE }
        , _bListenHeld{ SW_FALSE }
        , _bJetHeld{ SW_FALSE }
        , _bPuzzleOrdered{ SW_FALSE }
        , _pRecipes{}
        , _listHaptic{}
        , _pCrafter{}
        , _weapon{}
        , _barkState{}
        , _listenMode{}
        , _gadget{}
        , _microphone{}
        , _breathDetector{}
        , _listHealth{}
        , _listAlerted{}
        , _listBodySeen{}
        , _listStaggered{}
        , _finisherShot{}
        , _upgrading{}
        , _upgradeRecipeID{}
    {
    }

    CinematicActionDemoComponent::~CinematicActionDemoComponent() = default;

    bool CinematicActionDemoComponent::startGame()
    {
        if ( BarkState::validateEvents( _listBarkLine, CinematicActionDemoComponentInternal::kArrBarkEvent, getOwner().getName().c_str() ) == false )
            return false;
        if ( loadRequired( _recipePath, _pRecipes ) == false )
            return false;
        _listHaptic.clear();
        for ( const CinematicSurfaceHaptic& entry : _listSurfaceHaptic )
        {
            BoundAssetRef<HapticEffectDef> pEffect;
            if ( loadRequired( entry._effect, pEffect ) == false )
                return false;
            _listHaptic.push_back( pEffect );
        }
        _pCrafter   = make_unique<Crafter>( *_pRecipes );
        _weapon     = ReturningWeapon{};
        _barkState  = BarkState{};
        _listenMode = ListenMode{};
        _gadget     = GadgetSlot{};
        _listHealth.assign( _listEnemyName.size(), _enemyHealth );
        _listAlerted.assign( _listEnemyName.size(), SW_FALSE );
        _listBodySeen.assign( _listEnemyName.size(), SW_FALSE );
        _listStaggered.assign( _listEnemyName.size(), SW_FALSE );
        // RuntimeState 가 아닌 진행 값은 여기서 되돌린다(`resetRuntimeState` 가 안 본다)
        _finisherShot    = Countdown{};
        _upgrading       = Countdown{};
        _upgradeRecipeID = hashed_string{};
        _breathDetector  = BreathDetector{};
        _fedBreath       = 0.0f;
        _microphone.close();
        _bGroundRead    = SW_FALSE;
        _bBagFilled     = SW_FALSE;
        _bListenHeld    = SW_FALSE;
        _bJetHeld       = SW_FALSE;
        _bPuzzleOrdered = SW_FALSE;
        return true;
    }

    void CinematicActionDemoComponent::updateGame( GameSeconds frameTime )
    {
        GameObject* pPlayer = findByName( _playerName );
        if ( pPlayer == nullptr || _pCrafter == nullptr )
            return;
        stockBag();
        updateJet( frameTime, *pPlayer );
        const float3 position = CinematicActionDemoComponentInternal::readPosition( pPlayer );
        _rage.update( frameTime );
        _bEnraged = _rage.isActive();
        _barkState.advance( frameTime );
        updateWeapon( frameTime, position + float3{ 0.0f, CinematicActionDemoComponentInternal::kHandHeight, 0.0f } );
        updateEnemies();
        updateListen( frameTime, position );
        updateCompanion( frameTime, position );
        updatePickups( position );
        updateBench( frameTime );
        updateBreath( frameTime, position );
        if ( _finisherShot.update( frameTime ) )
            showFinisherCamera( false );
    }

    void CinematicActionDemoComponent::stockBag()
    {
        if ( _bBagFilled == SW_TRUE )
            return;
        InventoryComponent* pBag = findPlayerBag();
        if ( pBag == nullptr )
            return;
        for ( const hashed_string& itemID : _listStartItem )
        {
            (void)pBag->requireInventory().addItem( itemID, 1 );
        }
        _bBagFilled = SW_TRUE;
    }

    bool CinematicActionDemoComponent::throwAt( const hashed_string& targetName )
    {
        const GameObject* pPlayer = findByName( _playerName );
        const GameObject* pTarget = findByName( targetName );
        if ( pPlayer == nullptr || pTarget == nullptr )
            return false;
        const float3 hand  = CinematicActionDemoComponentInternal::readPosition( pPlayer );
        const float3 goal  = CinematicActionDemoComponentInternal::readPosition( pTarget );
        const float3 aim   = goal - hand;
        const bool   bDone = _weapon.throwFrom( hand + float3{ 0.0f, CinematicActionDemoComponentInternal::kHandHeight, 0.0f }, aim );
        if ( bDone )
            touch( "wood" );
        return bDone;
    }

    bool CinematicActionDemoComponent::recallWeapon()
    {
        const GameObject* pPlayer = findByName( _playerName );
        const float3      hand    = CinematicActionDemoComponentInternal::readPosition( pPlayer ) + float3{ 0.0f, CinematicActionDemoComponentInternal::kHandHeight, 0.0f };
        return pPlayer != nullptr && _weapon.recall( _weaponRules, hand );
    }

    void CinematicActionDemoComponent::updateWeapon( GameSeconds frameTime, const float3& hand )
    {
        vector<ReturningWeapon::Target> listTarget;
        for ( size_t index = 0; index < _listEnemyName.size(); ++index )
        {
            if ( _listHealth[index] <= 0.0f )
                continue;
            ReturningWeapon::Target target;
            target._position = CinematicActionDemoComponentInternal::readPosition( findByName( _listEnemyName[index] ) ) + float3{ 0.0f, CinematicActionDemoComponentInternal::kHandHeight, 0.0f };
            target._radius   = CinematicActionDemoComponentInternal::kEnemyRadius;
            target._id       = static_cast<uint32>( index );
            listTarget.push_back( target );
        }
        const GameObject* pBarrel = findByName( _barrelName );
        if ( pBarrel != nullptr )
        {
            ReturningWeapon::Target target;
            target._position = CinematicActionDemoComponentInternal::readPosition( pBarrel ) + float3{ 0.0f, CinematicActionDemoComponentInternal::kHandHeight, 0.0f };
            target._radius   = CinematicActionDemoComponentInternal::kEnemyRadius;
            target._id       = static_cast<uint32>( _listEnemyName.size() );
            listTarget.push_back( target );
        }

        const bool                   bWasCharged = _weapon.isCharged();
        vector<ReturningWeapon::Hit> listHit;
        _weapon.step( _weaponRules, frameTime, hand, listTarget, listHit );
        for ( const ReturningWeapon::Hit& hit : listHit )
        {
            const float32 modScale = _modCount > 0 ? _modDamageScale : 1.0f;
            if ( hit._targetID >= _listEnemyName.size() )
            {
                if ( pBarrel != nullptr )
                {
                    static const hashed_string kDamageSource{ ReturningWeapon::kDamageType };
                    GimmickUtil::applyDamage( *pBarrel, &getOwner(), kDamageSource, CinematicActionDemoComponentInternal::kBarrelDamage );
                }
                touch( "metal" );
                continue;
            }
            damageEnemy( hit._targetID, hit._damage * modScale * _rage.getDamageScale( _rageRules ) );
            _rage.addHits( _rageRules, 1 );
            touch( "flesh" );
        }
        const bool bCaughtNow = bWasCharged == false && _weapon.isCharged();
        if ( bCaughtNow )
        {
            _bPerfectCatch = true;
            speak( BarkState::kPerfectCatchEvent );
        }

        static const utf8* const kArrPhaseName[] = { "Held", "Flying", "Stuck", "Returning" };
        _weaponPhase                             = hashed_string{ kArrPhaseName[static_cast<size_t>( _weapon.getPhase() )] };

        GameObject*     pWeapon = findByName( _weaponName );
        SceneComponent* pScene  = pWeapon != nullptr ? pWeapon->getPrimarySceneComponent() : nullptr;
        if ( pScene != nullptr && _upgrading.isActive() == false )
            pScene->setWorldPosition( _weapon.getPhase() == ReturningWeaponPhase::Held ? hand : _weapon.getPosition() );
    }

    size_t CinematicActionDemoComponent::findLivingEnemy( const hashed_string& enemyName ) const
    {
        for ( size_t index = 0; index < _listEnemyName.size(); ++index )
        {
            const bool bFound = _listEnemyName[index] == enemyName && index < _listHealth.size();
            if ( bFound && _listHealth[index] > 0.0f )
                return index;
        }
        return _listHealth.size();
    }

    void CinematicActionDemoComponent::damageEnemy( size_t index, float32 damage )
    {
        const float32 before = _listHealth[index];
        _listHealth[index]   = MathUtil::max( 0.0f, before - damage );
        if ( before <= 0.0f || _listHealth[index] > 0.0f )
            return;
        ++_downCount;
        GameObject* pEnemy = findByName( _listEnemyName[index] );
        if ( pEnemy != nullptr )
            pEnemy->addTag( TargetFilter::getDeadTag() );
    }

    bool CinematicActionDemoComponent::startRage()
    {
        if ( _rage.tryActivate( _rageRules ) == false )
            return false;
        _bEnraged = true;
        speak( BarkState::kEnragedEvent );
        touch( "metal" );
        return true;
    }

    bool CinematicActionDemoComponent::finish( const hashed_string& enemyName )
    {
        const size_t      index   = findLivingEnemy( enemyName );
        const GameObject* pPlayer = findByName( _playerName );
        if ( index >= _listHealth.size() || pPlayer == nullptr )
            return false;
        const float3  enemy    = CinematicActionDemoComponentInternal::readPosition( findByName( enemyName ) );
        const float32 distance = float3::getDistance( CinematicActionDemoComponentInternal::readPosition( pPlayer ), enemy );
        const float32 ratio    = _listHealth[index] / _enemyHealth;
        if ( _finisherRule.canFinish( ratio, _listStaggered[index] == SW_TRUE, distance ) == false )
            return false;
        damageEnemy( index, _enemyHealth );
        ++_finisherCount;
        if ( _rage.isActive() )
            _playerHealth += _finisherRule._enragedHeal;
        speak( BarkState::kFinisherEvent );
        touch( "flesh" );
        showFinisherCamera( true );
        _finisherShot.start( CinematicActionDemoComponentInternal::kFinisherShotTime );
        return true;
    }

    void CinematicActionDemoComponent::showFinisherCamera( bool bFinisher )
    {
        GameObject*              pCamera   = findByName( _cameraName );
        CameraDirectorComponent* pDirector = pCamera != nullptr ? pCamera->getComponent<CameraDirectorComponent>() : nullptr;
        if ( pDirector != nullptr )
            (void)pDirector->activatePreset( bFinisher ? _finisherPreset : _followPreset );
    }

    bool CinematicActionDemoComponent::assist( const hashed_string& enemyName )
    {
        const size_t index = findLivingEnemy( enemyName );
        if ( index >= _listHealth.size() )
            return false;
        _listStaggered[index] = SW_TRUE;
        speak( BarkState::kAssistEvent );
        return true;
    }

    void CinematicActionDemoComponent::updateEnemies()
    {
        for ( size_t index = 0; index < _listEnemyName.size(); ++index )
        {
            const GameObject* pEnemy = findByName( _listEnemyName[index] );
            if ( pEnemy == nullptr )
                continue;
            const StealthObserverComponent* pObserver = pEnemy->getComponent<StealthObserverComponent>();
            const bool                      bAlerted  = pObserver != nullptr && pObserver->getAwareness()._stage == AwarenessLevel::Alerted;
            if ( bAlerted && _listAlerted[index] == SW_FALSE )
                speak( BarkState::kEnemyAlertEvent );
            _listAlerted[index]                 = bAlerted ? SW_TRUE : SW_FALSE;
            const StealthCorpseComponent* pBody = pEnemy->getComponent<StealthCorpseComponent>();
            const bool                    bSeen = pBody != nullptr && pBody->isFound();
            if ( bSeen && _listBodySeen[index] == SW_FALSE )
                speak( BarkState::kEnemyBodyEvent );
            _listBodySeen[index] = bSeen ? SW_TRUE : SW_FALSE;
        }
    }

    void CinematicActionDemoComponent::updateListen( GameSeconds frameTime, const float3& listener )
    {
        vector<ListenMode::Source> listSource;
        for ( size_t index = 0; index < _listEnemyName.size(); ++index )
        {
            const GameObject*                pEnemy  = findByName( _listEnemyName[index] );
            const AIStimulusSourceComponent* pSource = pEnemy != nullptr ? pEnemy->getComponent<AIStimulusSourceComponent>() : nullptr;
            if ( pSource == nullptr || _listHealth[index] <= 0.0f )
                continue;
            ListenMode::Source source;
            source._position    = CinematicActionDemoComponentInternal::readPosition( pEnemy );
            source._noiseRadius = pSource->getNoiseRadius();
            source._id          = static_cast<uint32>( index );
            listSource.push_back( source );
        }
        const bool     bWasFocused = _listenMode.isFocused();
        vector<uint32> listHeard;
        _listenMode.update( _listenModeRules, frameTime, _bListenHeld == SW_TRUE, listener, listSource, listHeard );
        _heardCount = static_cast<int32>( listHeard.size() );
        // 관찰자의 단계 외곽선과 겹치지 않게 듣는 동안과 끝나는 걸음에만 쓴다
        if ( _listenMode.isFocused() == false && bWasFocused == false )
            return;
        for ( size_t index = 0; index < _listEnemyName.size(); ++index )
        {
            GameObject* pEnemy = findByName( _listEnemyName[index] );
            if ( pEnemy == nullptr )
                continue;
            const bool bHeard = VectorUtil::contains( listHeard, static_cast<uint32>( index ) );
            CinematicActionDemoComponentInternal::highlight( *pEnemy, bHeard ? InstanceHighlightStyle::Outline : InstanceHighlightStyle::None );
        }
    }

    void CinematicActionDemoComponent::updateCompanion( GameSeconds frameTime, const float3& playerPosition )
    {
        GameObject* pCompanion = findByName( _companionName );
        if ( pCompanion == nullptr )
            return;
        const float32     step           = CinematicActionDemoComponentInternal::kWalkSpeed * frameTime.count();
        const GameObject* pLever         = findByName( _leverName );
        const float3      from           = CinematicActionDemoComponentInternal::readPosition( pCompanion );
        const bool        bPuzzlePending = _bPuzzleOrdered == SW_TRUE && _bPuzzleSolved == false;
        if ( bPuzzlePending && pLever != nullptr )
        {
            const float3 lever = CinematicActionDemoComponentInternal::readPosition( pLever );
            CinematicActionDemoComponentInternal::walk( *pCompanion, lever, step );
            if ( float3::getDistance( from, lever ) > CinematicActionDemoComponentInternal::kArriveDistance )
                return;
            _bPuzzleSolved = true;
            speak( BarkState::kPuzzleSolvedEvent );
            return;
        }
        if ( float3::getDistance( from, playerPosition ) > CinematicActionDemoComponentInternal::kFollowDistance )
            CinematicActionDemoComponentInternal::walk( *pCompanion, playerPosition, step );
    }

    bool CinematicActionDemoComponent::equip( const hashed_string& gadgetName )
    {
        if ( gadgetName == hashed_string{ "jet" } )
            _gadget.equip( GadgetType::Jet, _gadgetRules );
        else if ( gadgetName == hashed_string{ "arm" } )
            _gadget.equip( GadgetType::ExtendArm, _gadgetRules );
        else
            return false;
        touch( "metal" );
        return true;
    }

    void CinematicActionDemoComponent::updateJet( GameSeconds frameTime, GameObject& player )
    {
        SceneComponent* pScene = player.getPrimarySceneComponent();
        if ( pScene == nullptr )
            return;
        float3 position = pScene->getWorldPosition();
        if ( _bGroundRead == SW_FALSE )
        {
            _bGroundRead  = SW_TRUE;
            _groundHeight = position._y;
        }
        const bool    bGrounded = position._y <= _groundHeight + MathUtil::kLooseEpsilon;
        const float32 lift      = _gadget.updateJet( _gadgetRules, frameTime, _bJetHeld == SW_TRUE, bGrounded );
        if ( lift <= 0.0f && bGrounded )
            return;
        const float32 rise = lift > 0.0f ? lift : -CinematicActionDemoComponentInternal::kFallSpeed;
        position._y        = MathUtil::max( _groundHeight, position._y + rise * frameTime.count() );
        pScene->setWorldPosition( position );
    }

    bool CinematicActionDemoComponent::punch( const hashed_string& enemyName )
    {
        const size_t      index   = findLivingEnemy( enemyName );
        const GameObject* pPlayer = findByName( _playerName );
        if ( index >= _listHealth.size() || pPlayer == nullptr )
            return false;
        const float32 distance = float3::getDistance( CinematicActionDemoComponentInternal::readPosition( pPlayer ), CinematicActionDemoComponentInternal::readPosition( findByName( enemyName ) ) );
        if ( _gadget.punch( _gadgetRules, distance ) == false )
            return false;
        damageEnemy( index, _gadgetRules._armDamage );
        _rage.addHits( _rageRules, 1 );
        ++_punchCount;
        touch( "flesh" );
        return true;
    }

    void CinematicActionDemoComponent::updatePickups( const float3& playerPosition )
    {
        for ( const hashed_string& name : _listCollectibleName )
        {
            GameObject* pItem = findByName( name );
            const bool  bNear = pItem != nullptr && float3::getDistance( CinematicActionDemoComponentInternal::readPosition( pItem ), playerPosition ) <= CinematicActionDemoComponentInternal::kPickupDistance;
            if ( bNear == false || _collected.add( name ) == false )
                continue;
            pItem->setActive( false );
            speak( BarkState::kCollectibleEvent );
            touch( "metal" );
        }
        _collectedCount = static_cast<int32>( _collected.getCount() );
    }

    bool CinematicActionDemoComponent::craftField( const hashed_string& recipeID )
    {
        InventoryComponent* pBag   = findPlayerBag();
        const bool          bReady = pBag != nullptr && _pCrafter != nullptr;
        if ( bReady == false || _pCrafter->craft( recipeID, pBag->requireInventory(), hashed_string{}, 1 ) != CraftResult::Ok )
            return false;
        ++_craftCount;
        touch( "wood" );
        return true;
    }

    bool CinematicActionDemoComponent::modifyWeapon( const hashed_string& recipeID )
    {
        const GameObject*   pPlayer = findByName( _playerName );
        InventoryComponent* pBag    = findPlayerBag();
        const GameObject*   pBench  = findByName( _workbenchName );
        const bool          bReady  = pBag != nullptr && pBench != nullptr && _pCrafter != nullptr;
        const bool          bBusy   = _upgrading.isActive() || _weapon.getPhase() != ReturningWeaponPhase::Held;
        if ( bReady == false || bBusy )
            return false;
        const float32 distance = float3::getDistance( CinematicActionDemoComponentInternal::readPosition( pPlayer ), CinematicActionDemoComponentInternal::readPosition( pBench ) );
        const bool    bAtBench = distance <= CinematicActionDemoComponentInternal::kBenchDistance;
        if ( bAtBench == false || _pCrafter->evaluate( recipeID, pBag->requireInventory(), _workbenchStation, 1 ) != CraftResult::Ok )
            return false;
        _upgradeRecipeID = recipeID;
        _upgrading.start( _upgradeTime );
        return true;
    }

    void CinematicActionDemoComponent::updateBench( GameSeconds frameTime )
    {
        if ( _upgrading.isActive() == false )
            return;
        // 손질: 무기를 작업대 위에 올려 돌려 가며 만진다
        GameObject*       pWeapon = findByName( _weaponName );
        SceneComponent*   pScene  = pWeapon != nullptr ? pWeapon->getPrimarySceneComponent() : nullptr;
        const GameObject* pBench  = findByName( _workbenchName );
        if ( pScene != nullptr && pBench != nullptr )
        {
            pScene->setWorldPosition( CinematicActionDemoComponentInternal::readPosition( pBench ) + float3{ 0.0f, CinematicActionDemoComponentInternal::kHandHeight, 0.0f } );
            float3 rotation = pScene->getLocalRotation();
            rotation._y += CinematicActionDemoComponentInternal::kUpgradeSpinSpeed * frameTime.count();
            pScene->setLocalRotation( rotation );
        }
        if ( _upgrading.update( frameTime ) == false )
            return;
        InventoryComponent* pBag = findPlayerBag();
        if ( pBag == nullptr || _pCrafter->craft( _upgradeRecipeID, pBag->requireInventory(), _workbenchStation, 1 ) != CraftResult::Ok )
            return;
        ++_modCount;
        touch( "metal" );
    }

    bool CinematicActionDemoComponent::useMicrophone( float32 on )
    {
        if ( on != 0.0f )
            return canUseMicrophone() && _microphone.open();
        _microphone.close();
        return true;
    }

    bool CinematicActionDemoComponent::canUseMicrophone() const
    {
        return ContentRulesComponent::canUseMicrophone( getOwner().getManager() );
    }

    void CinematicActionDemoComponent::updateBreath( GameSeconds frameTime, const float3& playerPosition )
    {
        // 연 뒤에 동의를 거두거나 연령 제한이 걸리면 닫는다.
        if ( _microphone.isOpen() && canUseMicrophone() == false )
            _microphone.close();
        const float32 level = _fedBreath > 0.0f ? _fedBreath : _microphone.pollLevel();
        if ( _breathDetector.update( _breathRules, frameTime, level ) == false )
            return;
        ++_breathCount;
        _breathPosition                   = playerPosition;
        const GameObjectManager* pManager = getOwner().getManager();
        if ( pManager != nullptr )
        {
            pManager->executeOrDeferPostTickOnComponent( *this, []( CinematicActionDemoComponent& self, GameObjectManager& manager )
            { self.applyBreathWind( manager ); } );
        }
    }

    void CinematicActionDemoComponent::applyBreathWind( GameObjectManager& manager ) const
    {
        GimmickUtil::publishBlast( manager, _breathPosition, CinematicActionDemoComponentInternal::kBreathRadius, _breathWindSpeed );
    }

    void CinematicActionDemoComponent::speak( const utf8* pEventName )
    {
        const BarkLineDef* pLine = _barkState.request( _listBarkLine, hashed_string{ pEventName } );
        if ( pLine == nullptr )
            return;
        _lineID = pLine->_lineID;
        ++_barkCount;
        SW_LOG_INFO_ID( "CinematicDemo.Bark", "%#: %#", pLine->_speaker.c_str(), pLine->_lineID.c_str() );
    }

    void CinematicActionDemoComponent::touch( const utf8* pSurface )
    {
        const hashed_string surface{ pSurface };
        for ( size_t index = 0; index < _listSurfaceHaptic.size() && index < _listHaptic.size(); ++index )
        {
            if ( _listSurfaceHaptic[index]._surface != surface )
                continue;
            _surfaceName           = surface;
            InputSubsystem* pInput = GameInstanceSubsystem::findSubsystem<InputSubsystem>();
            GamepadDevice*  pPad   = pInput != nullptr ? pInput->getGamepad( 0 ) : nullptr;
            if ( pPad != nullptr )
                (void)pPad->playHaptic( _listHaptic[index].snapshot() );
            return;
        }
    }

    GameObject* CinematicActionDemoComponent::findByName( const hashed_string& name )
    {
        GameObjectManager* pManager = findMutableManager();
        return pManager != nullptr && name.empty() == false ? pManager->findGameObjectByName( name ) : nullptr;
    }

    InventoryComponent* CinematicActionDemoComponent::findPlayerBag()
    {
        GameObject*         pPlayer = findByName( _playerName );
        InventoryComponent* pBag    = pPlayer != nullptr ? pPlayer->getComponent<InventoryComponent>() : nullptr;
        return pBag != nullptr && pBag->isOpen() ? pBag : nullptr;
    }

    void CinematicActionDemoComponent::serializeGameState( StateIO& io )
    {
        io.header( CinematicActionDemoComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // shortcut: 적 체력만 싣고 날던 무기 · 대사 대기 · 손질 중은 다시 연 판의 처음 값이다, 이 시연을 저장 대상으로 올릴 때 규칙 객체마다 상태 코덱을 단다
        for ( float32& health : _listHealth )
        {
            io.value( health );
        }
        io.end();
    }
} // namespace sw

#include "CinematicActionDemoComponent.cpp.gen.inl"
