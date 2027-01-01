#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Color.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/Math/Radians.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/UI/Interface/WidgetVisibility.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/PrefabViewPool.h"
#include "Game/Framework/Kits/Genre/Sports/Golf/Component/GolfGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/Client/SportsHUDViewModel.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/Client/SportsViewComponent.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/FieldPlayer.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        constexpr float32 kGroundDepth    = 1.0f;  ///< 땅 상자가 높이 0 아래로 내려가는 두께(m)
        constexpr float32 kFlatTolerance  = 0.01f; ///< 높이가 이만큼 안에서 같은 이웃 칸은 상자 하나로 잇는다(m)
        constexpr float32 kPoleHeight     = 2.4f;
        constexpr float32 kPoleWidth      = 0.05f;
        constexpr float32 kFlagWidth      = 0.6f;
        constexpr float32 kFlagHeight     = 0.4f;
        constexpr float32 kMarkThickness  = 0.02f; ///< 구멍 · 겨눔 점의 두께(m)
        constexpr float32 kAimMarkWidth   = 0.25f;
        constexpr int32   kAimMarkCount   = 8;    ///< 겨눈 쪽으로 클럽 거리까지 찍는 점의 수
        constexpr float32 kStanceGap      = 0.8f; ///< 선수가 공에서 옆으로 떨어져 서는 거리(m)
        constexpr float32 kEyeClearance   = 1.0f; ///< 카메라가 땅 위로 떨어지는 가장 작은 높이(m)
        constexpr float32 kCameraCutRange = 5.0f; ///< 눈이 한 프레임에 이보다 멀리 가면 차례가 바뀐 것이라 화면을 끊는다(m)
    } // namespace

    /**
     * @class GolfHUDViewModel
     * @brief 골프 HUD 의 뷰모델입니다. 점수판(타수 합)에 이 홀의 타수 · 클럽 · 거리 · 바람 · 세기 막대를 더합니다.
     */
    REFLECT( DisplayName = "Golf HUD View Model" )
    class GolfHUDViewModel : public SportsHUDViewModel
    {
    public:
        REFLECT_BODY( Override );

        PROPERTY( DisplayName = "Par" )
        int32 _par{ 0 };
        PROPERTY( DisplayName = "Strokes" )
        int32 _strokes{ 0 }; ///< 지금 치는 쪽의 이 홀 타수
        PROPERTY( DisplayName = "Player Name" )
        string _playerName{}; ///< 지금 치는 선수
        PROPERTY( DisplayName = "Club Name" )
        string _clubName{};
        PROPERTY( DisplayName = "Pin Distance" )
        int32 _pinDistance{ 0 }; ///< m(올림)
        PROPERTY( DisplayName = "Tail Wind" )
        int32 _tailWind{ 0 }; ///< 겨눈 쪽으로 부는 바람(m/s, 맞바람이면 음수)
        PROPERTY( DisplayName = "Side Wind" )
        int32 _sideWind{ 0 }; ///< 겨눈 쪽의 오른쪽으로 부는 바람(m/s)
        PROPERTY( DisplayName = "Power" )
        float32 _power{ 0.0f };
        PROPERTY( DisplayName = "Suggested Power" )
        float32 _suggestedPower{ 0.0f }; ///< 찾은 샷의 세기. 아직 찾는 중이면 0 이다
        PROPERTY( DisplayName = "Impact Ratio" )
        float32 _impactRatio{ 0.0f }; ///< 뗀 뒤 클럽이 내려온 정도. 가득 찼을 때 누르면 곧게 간다
        PROPERTY( DisplayName = "Swing Visibility" )
        WidgetVisibility _swingVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Impact Visibility" )
        WidgetVisibility _impactVisibility{ WidgetVisibility::Collapsed };
    };

    /**
     * @class GolfViewComponent
     * @brief 이동 축의 옆은 방향, 회전 축은 공의 회전, 스윙 단추는 누르고 있다 떼면 세기 · 다시 누르면 때, 클럽 단추는 다음 클럽으로 넘깁니다. 홀의 땅은 카탈로그의 높이와 지면 색을 칸마다 상자로 세우고, 카메라는 공 뒤를 따라간다.
     */
    REFLECT( Category = "Golf", DisplayName = "Golf View", Tooltip = "Client side of a golf match: turns input into swing commands, shows the hole, players and balls, keeps the camera behind the ball and fills the HUD" )
    class GolfViewComponent : public SportsViewComponent
    {
    public:
        REFLECT_BODY();

        explicit GolfViewComponent( GameObject& owner );
        ~GolfViewComponent() override;

    protected:
        void destroyViews( GameObjectManager& manager ) override;

    private:
        /** @brief 땅 상자 하나입니다. */
        struct Tile
        {
            float3    _foot{};
            float3    _size{};
            SRGBColor _color{};
        };

        /** @brief 틱 뒤 게임 스레드: 입력을 명령으로 내고 모습 · 카메라 · HUD 를 맞춥니다. */
        void updateView( GameObjectManager& manager, GolfGameModeComponent& director );
        void submitInput( const GameModeInput& input, GolfGameModeComponent& director ) const;
        void showMatch( GameObjectManager& manager, const GolfGameModeComponent& director );
        void showPlayers( GameObjectManager& manager, const GolfGameModeComponent& director );
        /** @brief 땅 · 깃대 · 구멍 · 겨눔 점입니다. */
        void showHole( GameObjectManager& manager, const GolfGameModeComponent& director );
        /** @brief 홀의 땅을 칸으로 나눠 `_listTile` 을 다시 짓습니다. 높이와 지면이 같은 이웃은 앞뒤로 잇는다. */
        void rebuildTiles( const GolfCourse& course, const GolfHoleDef& hole );
        void updateCamera( GameObjectManager& manager, const GolfMatch& match );
        void updateHUD( const GolfGameModeComponent& director );

    private:
        PROPERTY( Required, Category = "Input", DisplayName = "Swing Action", Tooltip = "InputMap action held to charge the power, released to swing and pressed again when the club meets the ball (required)" )
        hashed_string _swingAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Club Action", Tooltip = "InputMap action that picks the next club (required)" )
        hashed_string _clubAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Spin Action", Tooltip = "InputMap 2D action: x curves the ball, y adds or removes backspin (required)" )
        hashed_string _spinAction{};
        PROPERTY( Required, Category = "Scene", DisplayName = "Camera", Tooltip = "Camera object kept behind the ball" )
        GameObjectHandle _camera{};
        PROPERTY( Required, Category = "View", DisplayName = "Camera Back", Min = 1.0, Units = m )
        float32 _cameraBack{ 0.0f };
        PROPERTY( Required, Category = "View", DisplayName = "Camera Height", Min = 0.5, Units = m )
        float32 _cameraHeight{ 0.0f };
        PROPERTY( Required, Category = "View", DisplayName = "Camera Pitch", Tooltip = "Angle the camera looks down", Min = 0.0, Max = 89.0, Meta = "Shape=None" )
        Radians _cameraPitch{};
        PROPERTY( Required, Category = "View", DisplayName = "Tile Size", Tooltip = "Side of one ground tile", Min = 1.0, Units = m )
        float32 _tileSize{ 0.0f };
        PROPERTY( Required, Category = "View", DisplayName = "Ball View Radius", Tooltip = "Radius the ball is drawn with; larger than the real ball so it can be seen", Min = 0.02, Units = m, Meta = "Shape=None" )
        float32 _ballViewRadius{ 0.0f };
        PROPERTY( Required, Category = "View", DisplayName = "Box Prefab", Tooltip = "Unit cube stretched into the ground tiles, flag, hole and aim marks" )
        AssetRef<PrefabAsset> _boxPrefab{};
        PROPERTY( Required, Category = "View", DisplayName = "Pole Color" )
        SRGBColor _poleColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Flag Color" )
        SRGBColor _flagColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Hole Color" )
        SRGBColor _holeColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Aim Color" )
        SRGBColor _aimColor{};

        PROPERTY( NoSave )
        PrefabViewPool _tileViews;
        PROPERTY( NoSave )
        PrefabViewPool _boxViews;
        PROPERTY( NoSave )
        vector<Tile> _listTile; ///< `_shownHole` 의 땅. 홀이 바뀔 때만 다시 짓는다
        PROPERTY( NoSave )
        int32 _shownHole;
        PROPERTY( NoSave )
        float3 _shownEye; ///< 지난 프레임의 눈(절대 자리)
    };

    GolfViewComponent::GolfViewComponent( GameObject& owner )
        : SportsViewComponent( owner, GameModeViewBinding::of<&GolfViewComponent::updateView, &GolfViewComponent::submitInput>() )
        , _tileViews{ *this }
        , _boxViews{ *this }
        , _listTile{}
        , _shownHole{ constant::InvalidIndex::kInt32 }
        , _shownEye{}
    {
    }

    GolfViewComponent::~GolfViewComponent() = default;

    void GolfViewComponent::destroyViews( GameObjectManager& /*manager*/ )
    {
        _listTile.clear();
        _shownHole = constant::InvalidIndex::kInt32;
    }

    void GolfViewComponent::updateView( GameObjectManager& manager, GolfGameModeComponent& director )
    {
        dispatchInput( manager, director );
        drawFrame( manager, &GolfViewComponent::showMatch, manager, director );
        updateCamera( manager, director.getMatch() );
        updateHUD( director );
    }

    void GolfViewComponent::submitInput( const GameModeInput& input, GolfGameModeComponent& director ) const
    {
        const float2 spin = input.getVector2D( _spinAction );
        GolfInput    player;
        player._turn          = readMove( input )._x;
        player._curve         = spin._x;
        player._lift          = spin._y;
        player._bSwingPressed = input.wasActionPressed( _swingAction ) ? SW_TRUE : SW_FALSE;
        player._bSwingHeld    = input.isActionDown( _swingAction ) ? SW_TRUE : SW_FALSE;
        player._bClubPressed  = input.wasActionPressed( _clubAction ) ? SW_TRUE : SW_FALSE;
        (void)director.submitPlayerInput( SportsSide::kHome, player ); // 받는지는 부른 쪽이 보았다
    }

    void GolfViewComponent::showMatch( GameObjectManager& manager, const GolfGameModeComponent& director )
    {
        showHole( manager, director );
        showPlayers( manager, director );
    }

    void GolfViewComponent::showPlayers( GameObjectManager& manager, const GolfGameModeComponent& director )
    {
        const GolfMatch& match = director.getMatch();
        for ( int32 side = 0; side < SportsSide::kCount; ++side )
        {
            const GolfPlayer& player   = match.getPlayers()[side];
            const bool        bCurrent = side == match.getCurrentSide();
            if ( player._bDone == SW_TRUE && bCurrent == false )
                continue;
            const float32 yaw      = bCurrent ? match.getShot()._yaw : OrientationUtil::computeYaw( match.getCourse().getPin() - player._ball );
            const float3  right    = OrientationUtil::computeRight( yaw );
            const float32 sideSign = side == SportsSide::kHome ? -1.0f : 1.0f; // 같은 티에 놓인 두 공의 선수가 겹치지 않게 마주 선다
            FieldPlayer   body;
            body._position    = ( player._ball + right * ( kStanceGap * sideSign ) ).getHorizontal();
            body._position._y = match.getCourse().computeHeight( body._position );
            body._facing      = right * -sideSign;
            showPlayer( manager, body, 0.0f, director.getTeam( side )._color );
            BallState ball;
            ball._position = bCurrent ? match.getBall()._position : player._ball;
            showBall( manager, ball, _ballViewRadius );
            if ( bCurrent )
                showMarker( manager, body );
        }
    }

    void GolfViewComponent::showHole( GameObjectManager& manager, const GolfGameModeComponent& director )
    {
        const GolfMatch&   match   = director.getMatch();
        const GolfCourse&  course  = match.getCourse();
        const GolfCatalog& catalog = director.getCatalog();
        if ( _shownHole != match.getHole() )
        {
            rebuildTiles( course, catalog.getHoles()[match.getHole()] );
            _shownHole = match.getHole();
        }
        for ( const Tile& tile : _listTile )
        {
            _tileViews.showStanding( manager, _boxPrefab, AbsolutePosition{ tile._foot }, tile._size, tile._color );
        }

        const float3& pin      = course.getPin();
        const float32 holeSize = catalog.getRules()._holeRadius * 2.0f;
        _boxViews.showStanding( manager, _boxPrefab, AbsolutePosition{ pin }, float3{ holeSize, kMarkThickness, holeSize }, _holeColor );
        _boxViews.showStanding( manager, _boxPrefab, AbsolutePosition{ pin }, float3{ kPoleWidth, kPoleHeight, kPoleWidth }, _poleColor );
        const float3 flagFoot = pin + float3{ kFlagWidth * 0.5f, kPoleHeight - kFlagHeight, 0.0f };
        _boxViews.showStanding( manager, _boxPrefab, AbsolutePosition{ flagFoot }, float3{ kFlagWidth, kFlagHeight, kPoleWidth }, _flagColor );

        if ( match.getPhase() != GolfPhase::Aiming || match.isHuman( match.getCurrentSide() ) == false )
            return;
        const float3  forward = OrientationUtil::computeForward( match.getShot()._yaw );
        const float32 range   = catalog.getClubs()[match.getShot()._club]._range;
        for ( int32 mark = 1; mark <= kAimMarkCount; ++mark )
        {
            float3 position = match.getBall()._position + forward * ( range * static_cast<float32>( mark ) / kAimMarkCount );
            position._y     = course.computeHeight( position );
            _boxViews.showStanding( manager, _boxPrefab, AbsolutePosition{ position }, float3{ kAimMarkWidth, kMarkThickness, kAimMarkWidth }, _aimColor );
        }
    }

    void GolfViewComponent::rebuildTiles( const GolfCourse& course, const GolfHoleDef& hole )
    {
        _listTile.clear();
        const float2 size        = hole._bounds._max - hole._bounds._min;
        const int32  columnCount = static_cast<int32>( MathUtil::ceil( size._x / _tileSize ) );
        const int32  rowCount    = static_cast<int32>( MathUtil::ceil( size._y / _tileSize ) );
        const float2 half{ _tileSize * 0.5f, _tileSize * 0.5f };
        for ( int32 column = 0; column < columnCount; ++column )
        {
            const GolfGroundDef* pLastGround = nullptr;
            float32              lastHeight  = 0.0f;
            for ( int32 row = 0; row < rowCount; ++row )
            {
                const float2 center = hole._bounds._min + float2{ static_cast<float32>( column ), static_cast<float32>( row ) } * _tileSize + half;
                const float3 middle = float3::fromHorizontal( center );
                // 칸의 네 귀 가운데 가장 낮은 높이에 맞춘다. 상자가 비탈 위의 공을 가리지 않는다.
                float32 height = course.computeHeight( middle );
                for ( const float2& corner : {
                          float2{-half._x, -half._y},
                          float2{-half._x,  half._y},
                          float2{ half._x, -half._y},
                          half
                } )
                {
                    height = MathUtil::min( height, course.computeHeight( float3::fromHorizontal( center + corner ) ) );
                }
                const GolfGroundDef& ground = course.getGround( middle );
                const bool           bJoins = pLastGround == &ground && MathUtil::abs( height - lastHeight ) <= kFlatTolerance;
                if ( bJoins )
                {
                    _listTile.back()._foot._z += half._y;
                    _listTile.back()._size._z += _tileSize;
                    continue;
                }
                Tile tile;
                tile._foot  = middle + float3::Down * kGroundDepth;
                tile._size  = float3{ _tileSize, height + kGroundDepth, _tileSize };
                tile._color = ground._color;
                _listTile.push_back( tile );
                pLastGround = &ground;
                lastHeight  = height;
            }
        }
    }

    void GolfViewComponent::updateCamera( GameObjectManager& manager, const GolfMatch& match )
    {
        GameObject* const      pObject = manager.resolveGameObject( _camera );
        CameraComponent* const pCamera = pObject != nullptr ? pObject->getComponent<CameraComponent>() : nullptr;
        if ( pCamera == nullptr )
            return;
        const float32 yaw = match.getShot()._yaw;
        float3        eye = match.getBall()._position - OrientationUtil::computeForward( yaw ) * _cameraBack + float3::Up * _cameraHeight;
        eye._y            = MathUtil::max( eye._y, match.getCourse().computeHeight( eye ) + kEyeClearance );
        pCamera->setWorldPosition( manager.getWorldOrigin().toLocal( AbsolutePosition{ eye } ) );
        pCamera->setLocalRotation( float3{ _cameraPitch.radians(), yaw, 0.0f } ); // 피치는 아래가 +다
        if ( float3::isWithinDistance( eye, _shownEye, kCameraCutRange ) == false )
            pCamera->markCut();
        _shownEye = eye;
    }

    void GolfViewComponent::updateHUD( const GolfGameModeComponent& director )
    {
        GolfHUDViewModel&  hud        = ensureHUDViewModel<GolfHUDViewModel>();
        const GolfMatch&   match      = director.getMatch();
        const GolfCatalog& catalog    = director.getCatalog();
        const int32        side       = match.getCurrentSide();
        const float3       wind       = match.getCourse().getWind();
        const float32      yaw        = match.getShot()._yaw;
        const bool         bHomeSwing = side == SportsSide::kHome && match.isOver() == false && ( match.getPhase() == GolfPhase::Aiming || match.getPhase() == GolfPhase::Charging || match.getPhase() == GolfPhase::Impact );
        const bool         bImpact    = bHomeSwing && match.getPhase() == GolfPhase::Impact;
        hud.updateBoard( director );
        hud.set( hud._par, catalog.getHoles()[match.getHole()]._par );
        hud.set( hud._strokes, match.getPlayers()[side]._strokes );
        hud.set( hud._playerName, director.getTeam( side )._listPlayer.front()._name );
        hud.set( hud._clubName, catalog.getClubs()[match.getShot()._club]._name );
        hud.setCeil( hud._pinDistance, match.computePinDistance() );
        hud.set( hud._tailWind, static_cast<int32>( MathUtil::round( wind.dot( OrientationUtil::computeForward( yaw ) ) ) ) );
        hud.set( hud._sideWind, static_cast<int32>( MathUtil::round( wind.dot( OrientationUtil::computeRight( yaw ) ) ) ) );
        hud.setRatio( hud._power, match.computePower() );
        hud.setRatio( hud._suggestedPower, match.getPlan()._bDone == SW_TRUE ? match.getPlan()._best._power : 0.0f );
        hud.setRatio( hud._impactRatio, bImpact ? 1.0f - match.computeImpactTimeLeft() / catalog.getSwing()._impactTime.toSecondsFloat32() : 0.0f );
        hud.setShown( hud._swingVisibility, bHomeSwing );
        hud.setShown( hud._impactVisibility, bImpact );
    }
} // namespace sw

#include "GolfViewComponent.cpp.gen.inl"
