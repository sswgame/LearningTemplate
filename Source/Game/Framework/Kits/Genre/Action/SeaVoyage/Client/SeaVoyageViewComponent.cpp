#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/World/Environment/Water/WaterBodyComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewBatch.h"
#include "Game/Framework/Client/View/RunHUDViewModel.h"
#include "Game/Framework/Kits/Genre/Action/SeaVoyage/Component/SeaVoyageGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class SeaVoyageViewComponent
     * @brief 항해 한 판의 클라이언트 쪽입니다. 갑판 위의 것은 배의 기준 틀에 얹어 보이고, 카메라는 배를 따라가며 잠수하면 물 아래로 내려갑니다.
     * @details 다른 파일이 이름을 부르지 않아 헤더 없이 이 .cpp 에 둔다. 사람은 상자 모습이라 발 IK 가 없다.
     */
    REFLECT( Category = "SeaVoyage", DisplayName = "Sea Voyage View", Tooltip = "Client side of a sea voyage: sends input to the director, shows deck crew, cannon balls, wake, chart sites and the HUD, and carries the camera on the ship" )
    class SeaVoyageViewComponent : public GameModeViewComponent
    {
    private:
        static constexpr float32 kDeckHeight       = 0.35f; ///< 선체 원점에서 갑판까지(m)
        static constexpr float32 kBodyWidth        = 0.35f;
        static constexpr float32 kBodyHeight       = 0.9f;
        static constexpr float32 kPlayerHeight     = 1.1f;
        static constexpr float32 kBallSize         = 0.3f;
        static constexpr float32 kBallArc          = 4.0f; ///< 포물선 꼭대기 높이(m)
        static constexpr float32 kFoamWidth        = 0.8f;
        static constexpr float32 kFoamSpread       = 1.6f; ///< 수명 끝까지 넓어지는 폭(m)
        static constexpr float32 kFoamHeight       = 0.08f;
        static constexpr float32 kMarkerHeight     = 3.0f;
        static constexpr float32 kMarkerWidth      = 0.6f;
        static constexpr float32 kCameraBack       = 16.0f;
        static constexpr float32 kCameraUp         = 9.0f;
        static constexpr float32 kCameraPitch      = 0.45f; ///< 내려다보는 각(rad)
        static constexpr float32 kTrimStep         = 0.05f;
        static constexpr float32 kInputDeadZone    = 0.5f;
        static constexpr float32 kDegreesPerRadian = 180.0f / MathUtil::kPi;
        static constexpr float32 kPercent          = 100.0f;
        static constexpr float32 kFullTurnDegrees  = 360.0f;
        static constexpr float32 kBallBaseHeight   = 1.0f; ///< 포탄이 나가고 떨어지는 높이(m)
        static constexpr float32 kDiveHeadroom     = 1.0f; ///< 잠수 카메라가 수면 아래로 먼저 들어가는 깊이(m)
        static constexpr float32 kIslandHeight     = 2.0f;
        static constexpr float32 kIslandSink       = 1.2f; ///< 섬 상자가 수면 아래로 잠기는 깊이(m)
        static constexpr float32 kIslandWidthRatio = 1.6f; ///< 물가 반지름에 대한 상자 한 변(원과 넓이가 비슷하다)

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit SeaVoyageViewComponent( GameObject& owner );
        ~SeaVoyageViewComponent() override;

    protected:
        void destroyViews( GameObjectManager& manager ) override;

    private:
        void updateView( GameObjectManager& manager, SeaVoyageGameModeComponent& director );
        void submitInput( const GameModeInput& input, SeaVoyageGameModeComponent& director );
        void showVoyage( GameObjectManager& manager, const SeaVoyageGameModeComponent& director );
        void showPerson( GameObjectManager& manager, const SeaShipFrame& frame, const float2& deck, float32 height, const SRGBColor& color );
        void updateCamera( GameObjectManager& manager, const SeaVoyageGameModeComponent& director );
        void updateHUD( const SeaVoyageGameModeComponent& director );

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
        PROPERTY( Required, Category = "Scene", DisplayName = "Camera", Tooltip = "Camera object carried by the ship" )
        GameObjectHandle _camera{};
        PROPERTY( Required, Category = "View", DisplayName = "Box Prefab", Tooltip = "Unit cube used for people, balls, foam and markers" )
        AssetRef<PrefabAsset> _boxPrefab;
        PROPERTY( Required, Category = "View", DisplayName = "Player Color" )
        SRGBColor _playerColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Crew Color" )
        SRGBColor _crewColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Enemy Color" )
        SRGBColor _enemyColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Ball Color" )
        SRGBColor _ballColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Foam Color" )
        SRGBColor _foamColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Port Color" )
        SRGBColor _portColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Wreck Color" )
        SRGBColor _wreckColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Island Color" )
        SRGBColor _islandColor{};

        PROPERTY( Transient )
        PrefabViewBatch _boxViews;
        PROPERTY( Transient )
        unique_ptr<RunHUDViewModel> _hudViewModel; ///< HUD 가 보는 값(이 컴포넌트가 소유하고 HUD 는 빌려 쓴다)
    };

    SeaVoyageViewComponent::SeaVoyageViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&SeaVoyageViewComponent::updateView, &SeaVoyageViewComponent::submitInput>() )
        , _boxViews{}
        , _hudViewModel{}
    {
    }

    SeaVoyageViewComponent::~SeaVoyageViewComponent() = default;

    void SeaVoyageViewComponent::destroyViews( GameObjectManager& manager )
    {
        _boxViews.destroyAll( manager );
        _hudViewModel.reset(); // 지워지는 뷰모델은 HUD 가 스스로 뗀다
    }

    void SeaVoyageViewComponent::updateView( GameObjectManager& manager, SeaVoyageGameModeComponent& director )
    {
        if ( director.hasVoyage() == false )
            return;
        dispatchInput( manager, director );
        drawFrame( std::tie( _boxViews ), manager, &SeaVoyageViewComponent::showVoyage, manager, director );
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
    }

    void SeaVoyageViewComponent::showPerson( GameObjectManager& manager, const SeaShipFrame& frame, const float2& deck, float32 height, const SRGBColor& color )
    {
        const float32 yaw = OrientationUtil::computeYaw( frame._forward );
        (void)_boxViews.show( manager, _boxPrefab, AbsolutePosition{ frame.toWorld( deck, kDeckHeight + height * 0.5f ) }, float3{ kBodyWidth, height, kBodyWidth }, yaw, color );
    }

    void SeaVoyageViewComponent::showVoyage( GameObjectManager& manager, const SeaVoyageGameModeComponent& director )
    {
        const SeaVoyageSim& sim = director.getSim();
        for ( const int32 ship : { SeaVoyageSim::kPlayerShip, SeaVoyageSim::kEnemyShip } )
        {
            const SeaShip&               state  = sim.getShip( ship );
            const bool                   bOwn   = ship == SeaVoyageSim::kPlayerShip;
            const optional<SeaShipFrame> frame  = director.findShipFrame( manager, ship );
            const bool                   bAway  = bOwn && sim.isBoarding() && sim.isRaided() == false; // 건너간 선원은 적선에 그린다
            const bool                   bShown = frame.has_value() && bAway == false;
            if ( bShown )
            {
                for ( const SeaFighter& crew : state._listCrew )
                {
                    showPerson( manager, *frame, crew._deck, kBodyHeight, bOwn ? _crewColor : _enemyColor );
                }
            }
            for ( const SeaWakePoint& point : state._listWake )
            {
                const float32 width = kFoamWidth + kFoamSpread * point._age / SeaVoyageSim::kWakeLife.toSecondsFloat32();
                // 거품은 지금 파도의 수면에 얹는다(폭풍에 잠기지 않게).
                float3  local = manager.getWorldOrigin().toLocal( AbsolutePosition{
                    float3{ point._position._x, 0.0f, point._position._y }
                } );
                float32 surface{};
                float3  flow;
                if ( WaterBodyComponent::findSurfaceAt( manager, local._x, local._z, surface, flow ) != nullptr )
                    local._y = surface;
                (void)_boxViews.show( manager, _boxPrefab, manager.getWorldOrigin().toAbsolute( local ), float3{ width, kFoamHeight, width }, 0.0f, _foamColor );
            }
        }
        const optional<SeaShipFrame> deckFrame = director.findShipFrame( manager, sim.getPlayerDeck() );
        if ( deckFrame.has_value() && sim.isDiving() == false )
        {
            showPerson( manager, *deckFrame, sim.getPlayer()._deck, kPlayerHeight, _playerColor );
            for ( const SeaFighter& boarder : sim.getBoarders() )
            {
                if ( sim.isBoarding() )
                    showPerson( manager, *deckFrame, boarder._deck, kBodyHeight, sim.isRaided() ? _enemyColor : _crewColor );
            }
        }
        for ( const SeaBall& ball : sim.getBalls() )
        {
            const float32 ratio = MathUtil::saturate( ball._time / ball._flightTime );
            const float3  position{ ball._from._x + ( ball._to._x - ball._from._x ) * ratio, kBallBaseHeight + kBallArc * 4 * ratio * ( 1.0f - ratio ), ball._from._y + ( ball._to._y - ball._from._y ) * ratio };
            (void)_boxViews.show( manager, _boxPrefab, AbsolutePosition{ position }, float3{ kBallSize, kBallSize, kBallSize }, 0.0f, _ballColor );
        }
        for ( const SeaIslandDef& island : sim.getIslands() )
        {
            _boxViews.showStanding( manager, _boxPrefab, AbsolutePosition{
                                                             float3{ island._x, -kIslandSink, island._z }
            },
                                    float3{ island._radius * kIslandWidthRatio, kIslandHeight, island._radius * kIslandWidthRatio }, _islandColor );
        }
        for ( size_t index = 0; index < sim.getSites().size(); ++index )
        {
            if ( sim.isCharted( index ) == false )
                continue;
            const SeaSiteDef& site = sim.getSites()[index];
            _boxViews.showStanding( manager, _boxPrefab, AbsolutePosition{
                                                             float3{ site._x, 0.0f, site._z }
            },
                                    float3{ kMarkerWidth, kMarkerHeight, kMarkerWidth }, site._treasure > 0 ? _wreckColor : _portColor );
        }
    }

    void SeaVoyageViewComponent::updateCamera( GameObjectManager& manager, const SeaVoyageGameModeComponent& director )
    {
        const optional<SeaShipFrame> frame   = director.findShipFrame( manager, director.getSim().getPlayerDeck() );
        GameObject* const            pCamera = manager.resolveGameObject( _camera );
        SceneComponent* const        pRoot   = pCamera != nullptr ? pCamera->getPrimarySceneComponent() : nullptr;
        const bool                   bReady  = frame.has_value() && pRoot != nullptr;
        if ( bReady == false )
            return;
        // 배의 요만 따른다 — 흔들림(롤 · 피치)까지 따르면 수평선이 흔들려 멀미가 난다.
        const float32 yaw = OrientationUtil::computeYaw( frame->_forward );
        float3        position;
        float32       pitch = kCameraPitch;
        if ( director.getSim().isDiving() )
        {
            // 물 아래로 내려가면 바다의 물속 안개(`WaterBodyComponent`)가 시야를 만든다.
            position = frame->_origin + float3{ 0.0f, -kDiveHeadroom - director.getSim().getDiveDepth(), 0.0f };
            pitch    = 0.0f;
        }
        else
        {
            position = frame->_origin - float3{ MathUtil::sin( yaw ) * kCameraBack, -kCameraUp, MathUtil::cos( yaw ) * kCameraBack };
        }
        pRoot->setWorldPosition( manager.getWorldOrigin().toLocal( AbsolutePosition{ position } ) );
        pRoot->setLocalRotation( float3{ pitch, yaw, 0.0f } );
    }

    void SeaVoyageViewComponent::updateHUD( const SeaVoyageGameModeComponent& director )
    {
        RunHUDViewModel&    hud    = ensureHUDViewModel( _hudViewModel );
        const SeaVoyageSim& sim    = director.getSim();
        const SeaShip&      player = sim.getShip( SeaVoyageSim::kPlayerShip );
        const SeaShip&      enemy  = sim.getShip( SeaVoyageSim::kEnemyShip );
        StringBuilder       status;
        status.append( "HP " ).append( static_cast<int32>( sim.getPlayer()._health ) );
        status.append( "  HULL " ).append( static_cast<int32>( player.computeHull() * kPercent ) ).append( "%  WATER " ).append( static_cast<int32>( player.computeFlood() * kPercent ) ).append( '%' );
        status.append( "  ENEMY " ).append( static_cast<int32>( enemy.computeHull() * kPercent ) ).append( "%  G " ).append( sim.getGold() );

        // 해도: 가장 가까운 지점의 방위(북 = +z, 시계 방향)와 거리.
        StringBuilder chart;
        float32       nearest = 0.0f;
        const float2  here    = player._pose._position;
        for ( size_t index = 0; index < sim.getSites().size(); ++index )
        {
            const SeaSiteDef& site     = sim.getSites()[index];
            const float32     dx       = site._x - here._x;
            const float32     dz       = site._z - here._y;
            const float32     distance = MathUtil::sqrt( dx * dx + dz * dz );
            const bool        bCloser  = chart.size() == 0 || distance < nearest;
            if ( sim.isCharted( index ) == false || bCloser == false )
                continue;
            nearest             = distance;
            const int32 bearing = static_cast<int32>( MathUtil::atan2( dx, dz ) * kDegreesPerRadian + kFullTurnDegrees ) % static_cast<int32>( kFullTurnDegrees );
            chart.clear();
            chart.append( site._name.c_str() ).append( "  " ).append( bearing ).append( " deg  " ).append( static_cast<int32>( distance ) ).append( " m" );
        }

        StringBuilder line;
        if ( sim.isDiving() )
        {
            line.append( "BREATH " ).append( static_cast<int32>( sim.getBreath() * kPercent ) ).append( "%  DEPTH " ).append( static_cast<int32>( sim.getDiveDepth() ) );
        }
        else if ( sim.isBoarding() )
        {
            const size_t foeCount = sim.isRaided() ? sim.getBoarders().size() : enemy._listCrew.size();
            line.append( "BOARDING  FOES " ).append( static_cast<int32>( foeCount ) );
        }
        else
        {
            line.append( "CREW " ).append( static_cast<int32>( player._listCrew.size() ) ).append( "  FISH " ).append( sim.getFishCount() );
            if ( sim.isBiting() )
                line.append( "  BITE!" );
            if ( sim.isAground( SeaVoyageSim::kPlayerShip ) )
                line.append( "  AGROUND" );
        }
        hud.setLines( status.toString(), chart.toString(), line.toString() );
    }
} // namespace sw

#include "SeaVoyageViewComponent.cpp.gen.inl"
