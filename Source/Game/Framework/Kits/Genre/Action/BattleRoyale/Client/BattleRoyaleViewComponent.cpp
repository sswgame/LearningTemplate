#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/Radians.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/Rendering/Graphics/View/CameraFieldOfView.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/UI/Interface/UIViewModel.h"
#include "Engine/UI/Interface/WidgetVisibility.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/Mark/MarkComponent.h"
#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Kits/Genre/Action/BattleRoyale/Component/BattleRoyaleGameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchHUDViewModel.h"
#include "Game/Framework/Runtime/Base/GameMode/PrefabPool.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Replay/ReplaySubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class BattleRoyaleHUDViewModel
     * @brief 배틀로얄 HUD 의 뷰모델입니다. `BattleRoyaleViewComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다.
     * @details 글은 문서가 들고(번역 키) 여기는 수와 보임만 정합니다. `set` 은 값이 같으면 알리지 않으므로 매 프레임 넣어도 됩니다. 게임 스레드만.
     */
    REFLECT( DisplayName = "Battle Royale HUD View Model" )
    class BattleRoyaleHUDViewModel : public MatchHUDViewModel
    {
    public:
        REFLECT_BODY( Override );

        PROPERTY( DisplayName = "Health Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _healthRatio{ 1.0f }; ///< 체력 비율(0..1)입니다
        PROPERTY( DisplayName = "Magazine" )
        int32 _magazine{ 0 };
        PROPERTY( DisplayName = "Weapon Name" )
        string _weaponName{}; ///< 든 총의 이름(아이템 표의 원문 — 글 위젯이 문화권에 맞게 풀어 보인다)과 탄창 · 더 넣을 탄입니다
        PROPERTY( DisplayName = "Spare Ammo" )
        int32 _spareAmmo{ 0 };
        PROPERTY( DisplayName = "Remaining People" )
        int32 _remaining{ 0 }; ///< 죽지 않은 사람 수입니다
        PROPERTY( DisplayName = "Zone Seconds" )
        int32 _zoneSeconds{ 0 }; ///< 구역의 지금 단계가 끝날 때까지 남은 시간(초)입니다. 보이는 값은 올린 정수다
        PROPERTY( DisplayName = "Drop Hint Visibility" )
        WidgetVisibility _dropHintVisibility{ WidgetVisibility::Collapsed }; ///< 뛰어내리기 안내 · 기절 글을 보이거나 숨깁니다
        PROPERTY( DisplayName = "Downed Visibility" )
        WidgetVisibility _downedVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Heard Direction" )
        string _heard{}; ///< 총성 · 발소리 방향 줄과 처지 줄(시점 · 자세 · 투척물 · 소모품 · 연료)입니다
        PROPERTY( DisplayName = "Status Line" )
        string _status{};
        PROPERTY( DisplayName = "Killer" )
        int32 _killer{ constant::InvalidIndex::kInt32 };
        PROPERTY( DisplayName = "Deathcam Visibility" )
        WidgetVisibility _deathcamVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Blind Visibility" )
        WidgetVisibility _blindVisibility{ WidgetVisibility::Collapsed };
    };

    /**
     * @class BattleRoyaleViewComponent
     * @brief `Move` 축 · 사격 · 쓰기 액션을 디렉터에 넘기고 사람 · 구역 원판 · 무더기 · HUD 를 맞춥니다.
     */
    REFLECT( Category = "BattleRoyale", DisplayName = "Battle Royale View",
             Tooltip = "Client side of a battle royale match: sends input commands to the Battle Royale Game Mode on the same object and shows people, zone, loot and the HUD" )
    class BattleRoyaleViewComponent : public GameModeViewComponent
    {
    private:
        static constexpr float32 kDownedHeightRatio  = 0.35f; ///< 기절한 사람의 높이 비율
        static constexpr float32 kDiscHeight         = 0.02f; ///< 구역 원판 두께(m)
        static constexpr float32 kNextDiscLift       = 0.02f; ///< 다음 구역 원판을 지금 원판 위로 띄우는 높이(m)
        static constexpr float32 kItemLift           = 0.4f;  ///< 무더기를 띄우는 높이(m)
        static constexpr float32 kProneHeightRatio   = 0.25f; ///< 엎드린 사람의 높이 비율
        static constexpr float32 kVehicleHeight      = 1.2f;
        static constexpr float32 kVehicleWidth       = 2.0f;
        static constexpr float32 kVehicleLength      = 3.5f;
        static constexpr float32 kSmokeHeight        = 3.0f; ///< 연막 덩어리 높이(m)
        static constexpr float32 kFlatHazardHeight   = 0.1f; ///< 화염 · 폭격 표시 두께(m)
        static constexpr float32 kBlindThreshold     = 0.1f;
        static constexpr int32   kEyeCameraPriority  = 10; ///< 1인칭 눈 카메라가 따라가기 카메라를 이기는 우선순위
        static constexpr int32   kIdleCameraPriority = -1; ///< 3인칭일 때는 씬 카메라보다 뒤다

        static void placeDisc( GameObjectManager& manager, const GameObjectHandle& disc, const AbsolutePosition& center, float32 radius )
        {
            placeRoot( manager, disc, center, float3( radius * 2.0f, kDiscHeight, radius * 2.0f ) );
        }

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit BattleRoyaleViewComponent( GameObject& owner );
        ~BattleRoyaleViewComponent() override;

        void onBeginPlay() override;

    protected:
        /** @brief 플레이가 끝날 때 세운 무더기를 모두 걷습니다. 모습은 파생이라 상태를 실을 때 걷지 않는다(`SpawnLifetime::Derived`). */
        void destroyViews( GameObjectManager& manager ) override;

    private:
        /** @brief 틱 뒤 게임 스레드: 입력을 명령으로 넘기고 모습 · HUD 를 맞춥니다. */
        void updateView( GameObjectManager& manager, BattleRoyaleGameModeComponent& director );
        void submitInput( const GameModeInput& input, BattleRoyaleGameModeComponent& director );
        void updatePeople( GameObjectManager& manager, const BattleRoyaleGameModeComponent& director ) const;
        void updateZone( GameObjectManager& manager, const BattleRoyaleGameModeComponent& director ) const;
        void updateField( GameObjectManager& manager, const BattleRoyaleGameModeComponent& director ) const;
        /** @brief 1인칭이면 눈 카메라를 플레이어 눈에 놓고 켭니다. 정조준한 만큼 시야각을 좁히고 조준선의 흔들림을 얹습니다. 죽은 뒤와 3인칭은 따라가기 카메라입니다. */
        void updateEyeCamera( GameObjectManager& manager, const BattleRoyaleGameModeComponent& director ) const;
        /** @brief 데스캠이 시작하면 기록 중인 리플레이로 죽는 장면을 다시 보입니다(킬캠). */
        void updateDeathcam( const BattleRoyaleGameModeComponent& director );
        /** @brief 무더기 목록이 바뀌었으면 모습을 다시 세웁니다. */
        void syncGroundItems( GameObjectManager& manager, const BattleRoyaleGameModeComponent& director );
        void updateHUD( const BattleRoyaleGameModeComponent& director );

    private:
        PROPERTY( Category = "Input", DisplayName = "Move Action", Tooltip = "InputMap 2D action that walks and steers the fall (required)" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Fire Action", Tooltip = "InputMap action held to fire (required)" )
        hashed_string _fireAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Use Action", Tooltip = "InputMap action that jumps off the plane, opens the parachute and, held, revives a squad mate (required)" )
        hashed_string _useAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Prone Action" )
        hashed_string _proneAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Lean Left Action" )
        hashed_string _leanLeftAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Lean Right Action" )
        hashed_string _leanRightAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Aim Action", Tooltip = "InputMap action held to aim down the sights" )
        hashed_string _aimAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Hold Breath Action", Tooltip = "InputMap action held to steady the aim while aiming" )
        hashed_string _holdBreathAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "View Action", Tooltip = "Switches first and third person when the server allows it" )
        hashed_string _viewAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Throw Action" )
        hashed_string _throwAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Item Action" )
        hashed_string _itemAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Seat Action" )
        hashed_string _seatAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Ping Action", Tooltip = "Marks what the player looks at (Mark Component on the same object)" )
        hashed_string _pingAction{};
        PROPERTY( Category = "Scene", DisplayName = "Vehicles", Tooltip = "Objects shown as the vehicles, in vehicle order" )
        vector<GameObjectHandle> _listVehicleBody{};
        PROPERTY( Category = "Scene", DisplayName = "Hazards", Tooltip = "Unit objects shown as smoke, fire and bombing areas" )
        vector<GameObjectHandle> _listHazardBody{};
        PROPERTY( Category = "Scene", DisplayName = "Eye Camera", Tooltip = "Camera of the first person view" )
        GameObjectHandle _eyeCamera{};
        PROPERTY( Category = "Look", DisplayName = "Eye Field Of View", Tooltip = "Vertical field of view of the first person camera (written over the eye camera every frame)", Min = CameraFieldOfView::kMinDegrees, Max = CameraFieldOfView::kMaxDegrees, Meta = "Shape=None" )
        Radians _eyeFieldOfView{ Radians::fromDegrees( 70.0f ) };
        PROPERTY( Category = "Look", DisplayName = "Aim Field Of View", Tooltip = "Vertical field of view of the first person camera when fully aimed down the sights", Min = CameraFieldOfView::kMinDegrees, Max = CameraFieldOfView::kMaxDegrees, Meta = "Shape=None" )
        Radians _aimFieldOfView{ Radians::fromDegrees( 45.0f ) };
        PROPERTY( Category = "Scene", DisplayName = "People", Tooltip = "Objects shown as the people, in person order" )
        vector<GameObjectHandle> _listPersonBody{};
        PROPERTY( Category = "Scene", DisplayName = "Zone Disc", Tooltip = "Unit-diameter object scaled to the safe zone" )
        GameObjectHandle _zoneDisc{};
        PROPERTY( Category = "Scene", DisplayName = "Next Zone Disc", Tooltip = "Unit-diameter object scaled to the next safe zone" )
        GameObjectHandle _nextZoneDisc{};
        PROPERTY( Category = "Look", DisplayName = "Person Height", Min = 0.1, Units = m )
        float32 _personHeight{ 1.8f };
        PROPERTY( Category = "Look", DisplayName = "Person Width", Min = 0.1, Units = m )
        float32 _personWidth{ 0.8f };
        PROPERTY( Required, Category = "Prefabs", DisplayName = "Item Prefab", Tooltip = "View of one item pile on the ground" )
        AssetRef<PrefabAsset> _itemPrefab{};
        PROPERTY( Required, Category = "Prefabs", DisplayName = "Item Pool Size", Tooltip = "Item views kept switched off for reuse instead of being destroyed", Min = 1 )
        uint32 _itemPoolSize{ 0 };

        PROPERTY( NoSave )
        PrefabPool _itemPool;
        PROPERTY( NoSave )
        vector<GameObjectHandle> _listItemView; ///< 꺼낸 무더기 모습(디렉터의 무더기 목록 순서)
        PROPERTY( NoSave )
        uint32 _shownItemRevision; ///< 세운 무더기 목록의 번호(0 이면 세운 것이 없다 — 디렉터의 번호는 1 부터다)
        PROPERTY( NoSave )
        uint8                  _bKillcamTried : 1;
        [[maybe_unused]] uint8 _reserved      : 7;
    };

    BattleRoyaleViewComponent::BattleRoyaleViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&BattleRoyaleViewComponent::updateView, &BattleRoyaleViewComponent::submitInput>() )
        , _itemPool{ string{}, 0, SpawnLifetime::Derived }
        , _listItemView{}
        , _shownItemRevision{ 0 }
        , _bKillcamTried{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    BattleRoyaleViewComponent::~BattleRoyaleViewComponent() = default;

    void BattleRoyaleViewComponent::onBeginPlay()
    {
        GameModeViewComponent::onBeginPlay();
        _itemPool = PrefabPool( _itemPrefab.path(), _itemPoolSize, SpawnLifetime::Derived );
    }

    void BattleRoyaleViewComponent::destroyViews( GameObjectManager& manager )
    {
        _itemPool.destroyAll( manager );
        _listItemView.clear();
        _shownItemRevision = 0;
    }

    void BattleRoyaleViewComponent::updateView( GameObjectManager& manager, BattleRoyaleGameModeComponent& director )
    {
        dispatchInput( manager, director );
        updatePeople( manager, director );
        updateZone( manager, director );
        updateField( manager, director );
        updateEyeCamera( manager, director );
        updateDeathcam( director );
        syncGroundItems( manager, director );
        updateHUD( director );
    }

    void BattleRoyaleViewComponent::submitInput( const GameModeInput& input, BattleRoyaleGameModeComponent& director )
    {
        BattleRoyaleGameModeComponent::Command command;
        command._move            = input.getVector2D( _moveAction );
        command._bFireHeld       = input.isActionDown( _fireAction );
        command._bUseHeld        = input.isActionDown( _useAction );
        command._bLeanLeftHeld   = input.isActionDown( _leanLeftAction );
        command._bLeanRightHeld  = input.isActionDown( _leanRightAction );
        command._bAimHeld        = input.isActionDown( _aimAction );
        command._bHoldBreathHeld = input.isActionDown( _holdBreathAction );
        command._bUsePressed     = input.wasActionTriggered( _useAction );
        command._bPronePressed   = input.wasActionTriggered( _proneAction );
        command._bViewPressed    = input.wasActionTriggered( _viewAction );
        command._bThrowPressed   = input.wasActionTriggered( _throwAction );
        command._bItemPressed    = input.wasActionTriggered( _itemAction );
        command._bSeatPressed    = input.wasActionTriggered( _seatAction );
        // 판이 끝났으면 디렉터가 거절한다 — 거절은 할 일이 없다는 뜻이라 버린다.
        if ( director.submitPlayerInput( command ) == false || input.wasActionTriggered( _pingAction ) == false )
            return;
        MarkComponent* const pMark = getOwner().getComponent<MarkComponent>();
        if ( pMark == nullptr )
            return;
        PingType type = PingType::Move;
        float3   position{};
        director.describePing( type, position );
        (void)pMark->markAt( type, position ); // 너무 잦은 핑은 표시판이 거절한다
    }

    void BattleRoyaleViewComponent::updateField( GameObjectManager& manager, const BattleRoyaleGameModeComponent& director ) const
    {
        const vector<BattleRoyaleVehicle>& listVehicle = director.getVehicles();
        for ( size_t index = 0; index < _listVehicleBody.size(); ++index )
        {
            if ( index >= listVehicle.size() )
            {
                hideBody( manager, _listVehicleBody[index] );
                continue;
            }
            const float3 lift( 0.0f, kVehicleHeight * 0.5f, 0.0f );
            (void)placeBody( manager, _listVehicleBody[index], director.toAbsolute( listVehicle[index]._position ) + lift, float3( kVehicleWidth, kVehicleHeight, kVehicleLength ) );
        }
        const vector<BattleRoyaleHazard>& listHazard = director.getHazards();
        for ( size_t index = 0; index < _listHazardBody.size(); ++index )
        {
            if ( index >= listHazard.size() )
            {
                hideBody( manager, _listHazardBody[index] );
                continue;
            }
            const BattleRoyaleHazard& hazard = listHazard[index];
            const float32             height = hazard._type == BattleRoyaleHazardType::Smoke && hazard.isWaiting() == false ? kSmokeHeight : kFlatHazardHeight;
            (void)placeBody( manager, _listHazardBody[index], director.toAbsolute( hazard._position ) + float3( 0.0f, height * 0.5f, 0.0f ),
                             float3( hazard._radius * 2.0f, height, hazard._radius * 2.0f ) );
        }
    }

    void BattleRoyaleViewComponent::updateEyeCamera( GameObjectManager& manager, const BattleRoyaleGameModeComponent& director ) const
    {
        GameObject* const      pObject = _eyeCamera.isValid() ? manager.resolveGameObject( _eyeCamera ) : nullptr;
        CameraComponent* const pCamera = pObject != nullptr ? pObject->getComponent<CameraComponent>() : nullptr;
        if ( pCamera == nullptr )
            return;
        const BattleRoyalePlayer* const pPlayer = director.getMatch().findPlayer( BattleRoyaleGameModeComponent::kPlayer );
        const bool                      bFirst  = director.isFirstPerson() && pPlayer != nullptr && pPlayer->isDead() == false;
        pCamera->setPriority( bFirst ? kEyeCameraPriority : kIdleCameraPriority );
        if ( bFirst == false )
            return;
        float32                yaw = 0.0f;
        const AbsolutePosition eye = director.getEyePosition( BattleRoyaleGameModeComponent::kPlayer, yaw );
        pCamera->setWorldPosition( manager.getWorldOrigin().toLocal( eye ) );
        const float2 sway = director.computeAimSway( BattleRoyaleGameModeComponent::kPlayer );
        pCamera->setLocalRotation( float3{ -sway._y, yaw + sway._x, 0.0f } ); // 피치는 아래가 +다
        pCamera->setFieldOfViewY( MathUtil::lerp( _eyeFieldOfView.radians(), _aimFieldOfView.radians(), director.getAimBlend() ) );
    }

    void BattleRoyaleViewComponent::updateDeathcam( const BattleRoyaleGameModeComponent& director )
    {
        const bool bDeathcam = director.findDeathcamTarget().has_value();
        if ( bDeathcam && _bKillcamTried == SW_FALSE )
        {
            ReplaySubsystem* const pReplay = GameInstanceSubsystem::findSubsystem<ReplaySubsystem>();
            if ( pReplay != nullptr && pReplay->isRecording() )
            {
                const expected<void> started = pReplay->startKillcam( Duration::fromSeconds( 3 ) );
                if ( started.has_value() == false )
                    SW_LOG_WARNING_ID( "BattleRoyale.KillcamRefused", "[BattleRoyale] 킬캠을 시작하지 못했다: %#", started.error() );
            }
        }
        _bKillcamTried = bDeathcam ? SW_TRUE : SW_FALSE;
    }

    void BattleRoyaleViewComponent::updatePeople( GameObjectManager& manager, const BattleRoyaleGameModeComponent& director ) const
    {
        for ( size_t index = 0; index < _listPersonBody.size(); ++index )
        {
            const int32                     person  = static_cast<int32>( index );
            const BattleRoyalePlayer* const pPlayer = director.getMatch().findPlayer( person );
            if ( pPlayer == nullptr || pPlayer->isDead() )
            {
                hideBody( manager, _listPersonBody[index] );
                continue;
            }
            float32 height = pPlayer->isDowned() ? _personHeight * kDownedHeightRatio : _personHeight;
            if ( director.isPersonProne( person ) )
                height = _personHeight * kProneHeightRatio;
            (void)placeBody( manager, _listPersonBody[index], director.getPersonPosition( person ) + float3( 0.0f, height * 0.5f, 0.0f ), float3( _personWidth, height, _personWidth ) );
        }
    }

    void BattleRoyaleViewComponent::updateZone( GameObjectManager& manager, const BattleRoyaleGameModeComponent& director ) const
    {
        const BattleRoyaleZone& zone = director.getMatch().getZone();
        placeDisc( manager, _zoneDisc, director.toAbsolute( zone.getCenter() ), zone.getRadius() );
        placeDisc( manager, _nextZoneDisc, director.toAbsolute( zone.getNextCenter() ) + float3( 0.0f, kNextDiscLift, 0.0f ), zone.getNextRadius() );
    }

    void BattleRoyaleViewComponent::syncGroundItems( GameObjectManager& manager, const BattleRoyaleGameModeComponent& director )
    {
        if ( _shownItemRevision == director.getGroundItemRevision() )
            return;
        // 무더기 모습은 서로 같아 자리만 다시 놓는다. 하나를 주울 때마다 모두 돌려주고 다시 꺼내면 풀 크기를 넘는 몫이 매번 지워졌다 새로 선다.
        const vector<BattleRoyaleGroundItem>& listItem = director.getGroundItems();
        const bool                            bResized = resizePooledViews( manager, _itemPool, listItem.size(), "BattleRoyaleItem", _listItemView );
        for ( size_t index = 0; index < _listItemView.size(); ++index )
        {
            GameObject* const     pObject = manager.resolveGameObject( _listItemView[index] );
            SceneComponent* const pRoot   = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
            if ( pRoot != nullptr )
                pRoot->setWorldPosition( manager.getWorldOrigin().toLocal( director.toAbsolute( listItem[index]._position ) + float3( 0.0f, kItemLift, 0.0f ) ) );
        }
        if ( bResized )
            _shownItemRevision = director.getGroundItemRevision(); // 덜 섰으면 다음 프레임이 이어 세운다
    }

    void BattleRoyaleViewComponent::updateHUD( const BattleRoyaleGameModeComponent& director )
    {
        BattleRoyaleHUDViewModel& hud    = ensureHUDViewModel<BattleRoyaleHUDViewModel>();
        const bool                bEnded = director.getPhase() == BattleRoyalePhase::Ended;
        hud.setRatio( hud._healthRatio, director.computePlayerHealthRatio() );
        hud.set( hud._remaining, director.getMatch().countRemainingPlayers() );
        const ItemDef* const pWeaponItem = director.findPlayerWeaponItem();
        hud.set( hud._weaponName, pWeaponItem != nullptr ? string_view( pWeaponItem->_name ) : string_view{} );
        hud.set( hud._magazine, director.getPlayerMagazine() );
        hud.set( hud._spareAmmo, director.getPlayerSpareAmmo() );
        hud.setCeil( hud._zoneSeconds, director.getMatch().getZone().getPhaseRemaining() );
        hud.setShown( hud._dropHintVisibility, director.getPhase() == BattleRoyalePhase::Drop && director.getPlayerDropPhase() == BattleRoyaleDropPhase::OnPlane );
        hud.setShown( hud._downedVisibility, director.isPlayerDowned() && bEnded == false );
        fixed_string<constant::buffer::kMax64> heard;
        director.formatHeard( heard );
        fixed_string<constant::buffer::kMax128> status;
        director.formatStatus( status );
        hud.set( hud._heard, heard.view() );
        hud.set( hud._status, status.view() );
        const bool  bBlind = director.computeBlindRatio( BattleRoyaleGameModeComponent::kPlayer ) > kBlindThreshold;
        const int32 killer = director.findDeathcamTarget().value_or( constant::InvalidIndex::kInt32 );
        hud.set( hud._killer, killer );
        hud.setShown( hud._deathcamVisibility, killer >= 0 );
        hud.setShown( hud._blindVisibility, bBlind );
    }
} // namespace sw

#include "BattleRoyaleViewComponent.cpp.gen.inl"
