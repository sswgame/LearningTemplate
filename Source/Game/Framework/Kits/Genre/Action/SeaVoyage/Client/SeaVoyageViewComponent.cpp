#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/SeaVoyage/Client/SeaVoyageViewComponent.h"

#include "Core/Base/Constants.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Client/View/RunHUDViewModel.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

namespace sw
{
    SeaVoyageViewComponent::SeaVoyageViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&SeaVoyageViewComponent::updateView, &SeaVoyageViewComponent::submitInput>() )
        , _boxViews{ *this }
        , _playerViews{ *this }
        , _crewViews{ *this }
        , _enemyViews{ *this }
    {
    }

    SeaVoyageViewComponent::~SeaVoyageViewComponent() = default;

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
