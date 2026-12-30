#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Character/PoseModifier/PoseModifierComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewPool.h"
#include "Game/Framework/Client/View/RunHUDViewModel.h"
#include "Game/Framework/Kits/Genre/Action/SeaVoyage/Component/SeaVoyageGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class SeaVoyageViewComponent
     * @brief 항해 한 판의 클라이언트 쪽입니다. 갑판 위의 것은 배의 기준 틀에 얹어 보이고, 카메라는 배를 따라가며 잠수하면 물 아래로 내려갑니다.
     * @details 다른 파일이 이름을 부르지 않아 헤더 없이 이 .cpp 에 둔다. 사람은 배 틀에 얹은 스켈레탈 몸이라 발 디딤 IK(`PoseModifier` 의 `Feet`)가 흔들리는 갑판을 딛는다.
     *          걷는 속도는 갑판 로컬 속도를 애니메이터에 넣는다 — 월드 속도(`MoveAnimationComponent`)면 배가 달릴 때 서 있는 사람이 뛴다.
     */
    REFLECT( Category = "SeaVoyage", DisplayName = "Sea Voyage View", Tooltip = "Client side of a sea voyage: sends input to the director, shows deck crew, cannon balls, chart sites and the HUD, and carries the camera on the ship" )
    class SeaVoyageViewComponent : public GameModeViewComponent
    {
    private:
        static constexpr float32 kDeckHeight       = 0.35f; ///< 선체 원점에서 갑판까지(m)
        static constexpr float32 kBallSize         = 0.3f;
        static constexpr float32 kBallArc          = 4.0f; ///< 포물선 꼭대기 높이(m)
        static constexpr float32 kMarkerHeight     = 3.0f;
        static constexpr float32 kMarkerWidth      = 0.6f;
        static constexpr float32 kCameraBack       = 16.0f;
        static constexpr float32 kCameraUp         = 9.0f;
        static constexpr float32 kCameraPitch      = 0.45f; ///< 내려다보는 각(rad)
        static constexpr float32 kTrimStep         = 0.05f;
        static constexpr float32 kInputDeadZone    = 0.5f;
        static constexpr float32 kDegreesPerRadian = 180.0f / MathUtil::kPi;
        static constexpr float32 kFullTurnDegrees  = 360.0f;
        static constexpr float32 kBallBaseHeight   = 1.0f; ///< 포탄이 나가고 떨어지는 높이(m)
        static constexpr float32 kDiveHeadroom     = 1.0f; ///< 잠수 카메라가 수면 아래로 먼저 들어가는 깊이(m)
        static constexpr float32 kIslandHeight     = 2.0f;
        static constexpr float32 kIslandSink       = 1.2f; ///< 섬 상자가 수면 아래로 잠기는 깊이(m)
        static constexpr float32 kIslandWidthRatio = 1.6f; ///< 물가 반지름에 대한 상자 한 변(원과 넓이가 비슷하다)

    public:
        REFLECT_BODY();

        /// 갑판 위의 몸은 배(물리 강체)가 이번 프레임 자리로 간 뒤에 얹는다 — 애니메이션 앞에서 얹으면 몸이 배보다 한 프레임 늦어 배 속도 × 프레임 시간만큼 갑판에서 밀린다.
        /// 발 디딤 리그는 애니메이션 단계에서 지난 프레임의 몸 · 선체 짝으로 풀리지만, 둘이 같은 물리 걸음에 함께 옮겨지므로 푼 발 높이가 그대로 맞는다(남는 차는 한 프레임에 갑판이 기운 만큼이다).
        /// 리그의 대상이 애니메이션 앞에 먼저 움직이는 몸(`ShooterViewComponent` 의 시점 총)은 반대로 몸도 애니메이션 앞에 옮긴다.
        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit SeaVoyageViewComponent( GameObject& owner );
        ~SeaVoyageViewComponent() override;

        FUNCTION( Watch = "SeaVoyage.GroundedFeet", Tooltip = "Feet of the player's deck body whose foot IK ray hits the deck" )
        optional<int32> findGroundedFeet() const;
        /** @brief 플레이어의 갑판 몸이 지금 배의 갑판 자리에서 벗어난 거리(m)입니다 — 0 이어야 몸이 이번 프레임의 배에 얹혀 있다(`kTickGroup`). 몸이 없으면(잠수) 없다. */
        FUNCTION( Watch = "SeaVoyage.DeckBodyDrift", Tooltip = "Distance (m) between the player's deck body and its place on the ship's deck now (0 = the body rides this frame's ship); absent while no deck body is shown" )
        optional<float32> findDeckBodyDrift() const;

    private:
        void        updateView( GameObjectManager& manager, SeaVoyageGameModeComponent& director );
        void        submitInput( const GameModeInput& input, SeaVoyageGameModeComponent& director );
        void        showVoyage( GameObjectManager& manager, const SeaVoyageGameModeComponent& director );
        GameObject* showPerson( GameObjectManager& manager, PrefabViewPool& views, const AssetRef<PrefabAsset>& prefab, const SeaVoyageGameModeComponent::ShipFrame& frame, const SeaFighter& fighter );
        void        updateCamera( GameObjectManager& manager, const SeaVoyageGameModeComponent& director );
        void        updateHUD( const SeaVoyageGameModeComponent& director );

    private:
        PROPERTY( Category = "Input", DisplayName = "Walk Action", Tooltip = "InputMap 2D action that walks on the deck" )
        hashed_string _walkAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Helm Action", Tooltip = "InputMap 2D action: x rudder, y throttle" )
        hashed_string _helmAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Fire Action" )
        hashed_string _fireAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Attack Action" )
        hashed_string _attackAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Anchor Action" )
        hashed_string _anchorAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Dock Action" )
        hashed_string _dockAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Dive Action" )
        hashed_string _diveAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Fish Action" )
        hashed_string _fishAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Trim Action", Tooltip = "InputMap 2D action: y lets the sail boom out or hauls it in" )
        hashed_string _trimAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Upgrade Action", Tooltip = "InputMap action that buys the next ship upgrade in a harbour" )
        hashed_string _upgradeAction{};
        PROPERTY( Required, Category = "Scene", DisplayName = "Camera", Tooltip = "Camera object carried by the ship" )
        GameObjectHandle _camera{};
        PROPERTY( Required, Category = "View", DisplayName = "Box Prefab", Tooltip = "Unit cube used for balls, islands and markers" )
        AssetRef<PrefabAsset> _boxPrefab;
        PROPERTY( Required, Category = "View", DisplayName = "Player Body", Tooltip = "Skeletal character with foot IK shown for the player" )
        AssetRef<PrefabAsset> _playerBody;
        PROPERTY( Required, Category = "View", DisplayName = "Crew Body" )
        AssetRef<PrefabAsset> _crewBody;
        PROPERTY( Required, Category = "View", DisplayName = "Enemy Body" )
        AssetRef<PrefabAsset> _enemyBody;
        PROPERTY( Required, Category = "View", DisplayName = "Ball Color" )
        SRGBColor _ballColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Port Color" )
        SRGBColor _portColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Wreck Color" )
        SRGBColor _wreckColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Island Color" )
        SRGBColor _islandColor{};
        PROPERTY( DefaultName, Category = "Bodies", DisplayName = "Feet Node", Tooltip = "Foot IK node of the player body's rig" )
        hashed_string _feetNode{ "Feet" };
        PROPERTY( DefaultName, Category = "Bodies", DisplayName = "Ground Hits Output", Tooltip = "Output of the foot IK node that counts the feet standing on the deck" )
        hashed_string _groundHitsOutput{ "ground_hits" };
        PROPERTY( DefaultName, Category = "Bodies", DisplayName = "Speed Parameter", Tooltip = "Animator parameter that takes the walking speed of a body" )
        hashed_string _speedParameter{ "Speed" };

        PROPERTY( NoSave )
        PrefabViewPool _boxViews;
        PROPERTY( NoSave )
        PrefabViewPool _playerViews;
        PROPERTY( NoSave )
        PrefabViewPool _crewViews;
        PROPERTY( NoSave )
        PrefabViewPool _enemyViews;
        PROPERTY( NoSave )
        GameObjectHandle _playerObject{}; ///< 지금 보이는 플레이어 몸(발 IK 감시 값)
    };

    SeaVoyageViewComponent::SeaVoyageViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&SeaVoyageViewComponent::updateView, &SeaVoyageViewComponent::submitInput>() )
        , _boxViews{ *this }
        , _playerViews{ *this }
        , _crewViews{ *this }
        , _enemyViews{ *this }
    {
    }

    SeaVoyageViewComponent::~SeaVoyageViewComponent() = default;

    optional<int32> SeaVoyageViewComponent::findGroundedFeet() const
    {
        const GameObjectManager* const     pManager  = getOwner().getManager();
        const GameObject* const            pObject   = pManager != nullptr ? pManager->resolveGameObject( _playerObject ) : nullptr;
        const PoseModifierComponent* const pModifier = pObject != nullptr ? pObject->getComponent<PoseModifierComponent>() : nullptr;
        float32                            hits      = 0.0f;
        const bool                         bRead     = pModifier != nullptr && pModifier->tryGetNodeOutputValue( _feetNode, _groundHitsOutput, hits );
        return bRead ? optional<int32>{ static_cast<int32>( hits ) } : nullopt;
    }

    optional<float32> SeaVoyageViewComponent::findDeckBodyDrift() const
    {
        const GameObjectManager* const          pManager  = getOwner().getManager();
        const SeaVoyageGameModeComponent* const pDirector = getOwner().getComponent<SeaVoyageGameModeComponent>();
        const GameObject* const                 pObject   = pManager != nullptr ? pManager->resolveGameObject( _playerObject ) : nullptr;
        const SceneComponent* const             pRoot     = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
        if ( pDirector == nullptr || pRoot == nullptr )
            return nullopt;
        const optional<SeaVoyageGameModeComponent::ShipFrame> frame = pDirector->findShipFrame( *pManager, pDirector->getSimulation().getPlayerDeck() );
        if ( frame.has_value() == false )
            return nullopt;
        const float3 deckPlace = frame->toWorld( pDirector->makeShownPlayer()._deck, kDeckHeight );
        const float3 bodyPlace = pManager->getWorldOrigin().toAbsolute( pRoot->getWorldPosition() );
        return optional<float32>{ float3::getDistance( bodyPlace, deckPlace ) };
    }

    void SeaVoyageViewComponent::updateView( GameObjectManager& manager, SeaVoyageGameModeComponent& director )
    {
        if ( director.isStarted() == false )
            return;
        dispatchInput( manager, director );
        drawFrame( manager, &SeaVoyageViewComponent::showVoyage, manager, director );
        updateCamera( manager, director );
        updateHUD( director );
    }

    void SeaVoyageViewComponent::submitInput( const GameModeInput& input, SeaVoyageGameModeComponent& director )
    {
        director.setMoveInput( input.getVector2D( _walkAction ), input.getVector2D( _helmAction ) );
        const float32 trim = input.getVector2D( _trimAction )._y;
        if ( MathUtil::abs( trim ) > kInputDeadZone )
            director.adjustSailTrim( trim > 0.0f ? kTrimStep : -kTrimStep );
        if ( input.wasActionTriggered( _fireAction ) )
            director.requestFire();
        if ( input.wasActionTriggered( _attackAction ) )
            director.requestAttack();
        if ( input.wasActionTriggered( _anchorAction ) )
            director.toggleAnchor();
        if ( input.wasActionTriggered( _dockAction ) )
            director.requestDock();
        if ( input.wasActionTriggered( _diveAction ) )
            director.requestDive();
        if ( input.wasActionTriggered( _fishAction ) )
            director.requestFish();
        if ( input.wasActionTriggered( _upgradeAction ) )
            director.requestUpgrade();
    }

    GameObject* SeaVoyageViewComponent::showPerson( GameObjectManager& manager, PrefabViewPool& views, const AssetRef<PrefabAsset>& prefab, const SeaVoyageGameModeComponent::ShipFrame& frame, const SeaFighter& fighter )
    {
        // 몸은 요만 돌려 세운다 — 기울어진 갑판은 발 디딤 IK 가 맞춘다.
        const float3      facing  = frame._right * fighter._facing._x + frame._forward * fighter._facing._y;
        GameObject* const pObject = views.showBody( manager, prefab, AbsolutePosition{ frame.toWorld( fighter._deck, kDeckHeight ) }, OrientationUtil::computeYaw( facing ) );
        if ( pObject == nullptr )
            return nullptr;
        if ( SkeletalAnimatorComponent* const pAnimator = pObject->getComponent<SkeletalAnimatorComponent>() )
            (void)pAnimator->getParameters().setNumberByName( _speedParameter, fighter._velocity.getLength() );
        return pObject;
    }

    void SeaVoyageViewComponent::showVoyage( GameObjectManager& manager, const SeaVoyageGameModeComponent& director )
    {
        const SeaVoyageSimulation& simulation = director.getSimulation();
        for ( const int32 ship : { SeaVoyageSimulation::kPlayerShip, SeaVoyageSimulation::kEnemyShip } )
        {
            const SeaShip&                                        state  = simulation.getShip( ship );
            const bool                                            bOwn   = ship == SeaVoyageSimulation::kPlayerShip;
            const optional<SeaVoyageGameModeComponent::ShipFrame> frame  = director.findShipFrame( manager, ship );
            const bool                                            bAway  = bOwn && simulation.isBoarding() && simulation.isRaided() == false; // 건너간 선원은 적선에 그린다
            const bool                                            bShown = frame.has_value() && bAway == false;
            if ( bShown )
            {
                for ( size_t index = 0; index < state._listCrew.size(); ++index )
                {
                    (void)showPerson( manager, bOwn ? _crewViews : _enemyViews, bOwn ? _crewBody : _enemyBody, *frame, director.makeShownCrew( ship, index ) );
                }
            }
        }
        const optional<SeaVoyageGameModeComponent::ShipFrame> deckFrame = director.findShipFrame( manager, simulation.getPlayerDeck() );
        _playerObject                                                   = GameObjectHandle{};
        if ( deckFrame.has_value() && simulation.isDiving() == false )
        {
            if ( GameObject* const pPlayer = showPerson( manager, _playerViews, _playerBody, *deckFrame, director.makeShownPlayer() ) )
                _playerObject = pPlayer->getHandle();
            for ( size_t index = 0; index < simulation.getBoarders().size(); ++index )
            {
                if ( simulation.isBoarding() )
                    (void)showPerson( manager, simulation.isRaided() ? _enemyViews : _crewViews, simulation.isRaided() ? _enemyBody : _crewBody, *deckFrame, director.makeShownBoarder( index ) );
            }
        }
        for ( const SeaBall& ball : simulation.getBalls() )
        {
            const float32 ratio = MathUtil::saturate( director.computeShownBallTime( ball ) / ball._flightTime );
            const float3  position{ ball._from._x + ( ball._to._x - ball._from._x ) * ratio, kBallBaseHeight + kBallArc * 4 * ratio * ( 1.0f - ratio ), ball._from._y + ( ball._to._y - ball._from._y ) * ratio };
            (void)_boxViews.show( manager, _boxPrefab, AbsolutePosition{ position }, float3{ kBallSize, kBallSize, kBallSize }, 0.0f, _ballColor );
        }
        for ( const SeaIslandDef& island : simulation.getIslands() )
        {
            _boxViews.showStanding( manager, _boxPrefab, AbsolutePosition{
                                                             float3{ island._x, -kIslandSink, island._z }
            },
                                    float3{ island._radius * kIslandWidthRatio, kIslandHeight, island._radius * kIslandWidthRatio }, _islandColor );
        }
        for ( size_t index = 0; index < simulation.getSites().size(); ++index )
        {
            if ( simulation.isCharted( index ) == false )
                continue;
            const SeaSiteDef& site = simulation.getSites()[index];
            _boxViews.showStanding( manager, _boxPrefab, AbsolutePosition{
                                                             float3{ site._x, 0.0f, site._z }
            },
                                    float3{ kMarkerWidth, kMarkerHeight, kMarkerWidth }, site._treasure > 0 ? _wreckColor : _portColor );
        }
    }

    void SeaVoyageViewComponent::updateCamera( GameObjectManager& manager, const SeaVoyageGameModeComponent& director )
    {
        const optional<SeaVoyageGameModeComponent::ShipFrame> frame   = director.findShipFrame( manager, director.getSimulation().getPlayerDeck() );
        GameObject* const                                     pCamera = manager.resolveGameObject( _camera );
        SceneComponent* const                                 pRoot   = pCamera != nullptr ? pCamera->getPrimarySceneComponent() : nullptr;
        const bool                                            bReady  = frame.has_value() && pRoot != nullptr;
        if ( bReady == false )
            return;
        // 배의 요만 따른다 — 흔들림(롤 · 피치)까지 따르면 수평선이 흔들려 멀미가 난다.
        const float32 yaw = OrientationUtil::computeYaw( frame->_forward );
        float3        position;
        float32       pitch = kCameraPitch;
        if ( director.getSimulation().isDiving() )
        {
            // 물 아래로 내려가면 바다의 물속 안개(`WaterBodyComponent`)가 시야를 만든다.
            position = frame->_origin + float3{ 0.0f, -kDiveHeadroom - director.computeShownDiveDepth(), 0.0f };
            pitch    = 0.0f;
        }
        else
        {
            position = frame->_origin - ( OrientationUtil::computeForward( yaw ) * kCameraBack - float3{ 0.0f, kCameraUp, 0.0f } );
        }
        pRoot->setWorldPosition( manager.getWorldOrigin().toLocal( AbsolutePosition{ position } ) );
        pRoot->setLocalRotation( float3{ pitch, yaw, 0.0f } );
    }

    void SeaVoyageViewComponent::updateHUD( const SeaVoyageGameModeComponent& director )
    {
        RunHUDViewModel&           hud        = ensureHUDViewModel<RunHUDViewModel>();
        const SeaVoyageSimulation& simulation = director.getSimulation();
        const SeaShip&             player     = simulation.getShip( SeaVoyageSimulation::kPlayerShip );
        const SeaShip&             enemy      = simulation.getShip( SeaVoyageSimulation::kEnemyShip );
        // 글은 현지화 메시지로 넣고 글 위젯이 그릴 때 푼다.
        const string status = SW_LOCALIZED_MESSAGE( "SeaVoyage", "Status" )
                                  .addInteger( "health", static_cast<int32>( simulation.getPlayer()._health ) )
                                  .addInteger( "hull", static_cast<int32>( player.computeHull() * constant::ratio::kPercent<float32> ) )
                                  .addInteger( "water", static_cast<int32>( player.computeFlood() * constant::ratio::kPercent<float32> ) )
                                  .addInteger( "enemy", static_cast<int32>( enemy.computeHull() * constant::ratio::kPercent<float32> ) )
                                  .addInteger( "gold", simulation.getGold() )
                                  .str();

        // 해도: 가장 가까운 지점의 방위(북 = +z, 시계 방향)와 거리.
        string       chart;
        float32      nearest = 0.0f;
        const float2 here    = player._pose._position;
        for ( size_t index = 0; index < simulation.getSites().size(); ++index )
        {
            const SeaSiteDef& site     = simulation.getSites()[index];
            const float32     dx       = site._x - here._x;
            const float32     dz       = site._z - here._y;
            const float32     distance = float2{ dx, dz }.getLength();
            const bool        bCloser  = chart.empty() || distance < nearest;
            if ( simulation.isCharted( index ) == false || bCloser == false )
                continue;
            nearest             = distance;
            const int32 bearing = static_cast<int32>( OrientationUtil::computeYaw( float3{ dx, 0.0f, dz } ) * kDegreesPerRadian + kFullTurnDegrees ) % static_cast<int32>( kFullTurnDegrees );
            chart               = SW_LOCALIZED_MESSAGE( "SeaVoyage", "Chart" ).addKey( "site", site._name ).addInteger( "bearing", bearing ).addInteger( "distance", static_cast<int32>( distance ) ).str();
        }

        vector<string> listLine;
        if ( simulation.isDiving() )
        {
            listLine.push_back( SW_LOCALIZED_MESSAGE( "SeaVoyage", "Dive" )
                                    .addInteger( "breath", static_cast<int32>( simulation.getBreath() * constant::ratio::kPercent<float32> ) )
                                    .addInteger( "depth", static_cast<int32>( simulation.getDiveDepth() ) )
                                    .str() );
        }
        else if ( simulation.isBoarding() )
        {
            const size_t foeCount = simulation.isRaided() ? simulation.getBoarders().size() : enemy._listCrew.size();
            listLine.push_back( SW_LOCALIZED_MESSAGE( "SeaVoyage", "Boarding" ).addInteger( "foes", static_cast<int32>( foeCount ) ).str() );
        }
        else
        {
            listLine.push_back( SW_LOCALIZED_MESSAGE( "SeaVoyage", "Crew" ).addInteger( "crew", static_cast<int32>( player._listCrew.size() ) ).addInteger( "fish", simulation.getFishCount() ).str() );
            if ( simulation.isBiting() )
                listLine.push_back( SW_LOCKEYREF( "SeaVoyage", "Bite" ) );
            if ( simulation.isAground( SeaVoyageSimulation::kPlayerShip ) )
                listLine.push_back( SW_LOCKEYREF( "SeaVoyage", "Aground" ) );
            const SeaUpgradeDef* const pUpgrade = simulation.findNextUpgrade();
            if ( simulation.isInPort() && pUpgrade != nullptr )
                listLine.push_back( SW_LOCALIZED_MESSAGE( "SeaVoyage", "Upgrade" ).addKey( "name", pUpgrade->_name ).addInteger( "cost", pUpgrade->_cost ).str() );
        }
        hud.setLines( status, chart, LocalizedMessage::join( "  ", listLine ) );
    }
} // namespace sw

#include "SeaVoyageViewComponent.cpp.gen.inl"
