#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/UI/Interface/WidgetVisibility.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/PrefabViewPool.h"
#include "Game/Framework/Kits/Genre/Sports/Basketball/Component/BasketballGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/Client/SportsHUDViewModel.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/Client/SportsViewComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        constexpr float32 kFloorThickness = 0.1f;  ///< 바닥 상자의 두께(m). 윗면이 높이 0 에 온다
        constexpr float32 kMarkThickness  = 0.01f; ///< 바닥에 그린 선의 두께(m)
        constexpr float32 kMarkWidth      = 0.15f;
        constexpr int32   kArcMarkCount   = 40; ///< 3 점 선을 잇는 조각의 수
        constexpr int32   kRimPointCount  = 16; ///< 림을 잇는 공의 수
    } // namespace

    /**
     * @class BasketballHUDViewModel
     * @brief 농구 HUD 의 뷰모델입니다. 점수판에 공격 시간 · 조작 선수 · 슛 타이밍을 더합니다.
     */
    REFLECT( DisplayName = "Basketball HUD View Model" )
    class BasketballHUDViewModel : public SportsHUDViewModel
    {
    public:
        REFLECT_BODY( Override );

        PROPERTY( DisplayName = "Shot Clock" )
        int32 _shotClock{ 0 }; ///< 공격 시간의 남은 초(올림)
        PROPERTY( DisplayName = "Player Name" )
        string _playerName{}; ///< 지금 모는 선수
        PROPERTY( DisplayName = "Shot Charge" )
        float32 _shotCharge{ 0.0f }; ///< 0 .. 1. 가득 찼을 때 떼면 가장 좋다
        PROPERTY( DisplayName = "Shot Visibility" )
        WidgetVisibility _shotVisibility{ WidgetVisibility::Collapsed };
    };

    /**
     * @class BasketballViewComponent
     * @brief `Move` 축은 이동, 슛은 누른 동안 겨누고 떼면 던지기(공이 없으면 점프), 패스는 패스(공이 없으면 스틸)로 넘깁니다. 코트는 카탈로그의 도형 그대로 그립니다.
     */
    REFLECT( Category = "Basketball", DisplayName = "Basketball View", Tooltip = "Client side of a basketball match: turns input into player commands, shows the court, players and ball and fills the HUD" )
    class BasketballViewComponent : public SportsViewComponent
    {
    public:
        REFLECT_BODY();

        explicit BasketballViewComponent( GameObject& owner );
        ~BasketballViewComponent() override;

    private:
        /** @brief 틱 뒤 게임 스레드: 입력을 명령으로 내고 모습과 HUD 를 맞춥니다. */
        void updateView( GameObjectManager& manager, BasketballGameModeComponent& director );
        void submitInput( const GameModeInput& input, BasketballGameModeComponent& director ) const;
        void showMatch( GameObjectManager& manager, const BasketballGameModeComponent& director );
        /** @brief 바닥 · 3 점 선 · 기둥 · 백보드 · 림입니다. */
        void showField( GameObjectManager& manager, const BasketballCatalog& catalog );
        void updateHUD( const BasketballGameModeComponent& director );

    private:
        PROPERTY( Required, Category = "Input", DisplayName = "Shoot Action", Tooltip = "InputMap action held to aim and released to shoot; jumps without the ball (required)" )
        hashed_string _shootAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Pass Action", Tooltip = "InputMap action that passes the ball; steals without the ball (required)" )
        hashed_string _passAction{};
        PROPERTY( Required, Category = "View", DisplayName = "Box Prefab", Tooltip = "Unit cube stretched into the floor, lines, pole and board" )
        AssetRef<PrefabAsset> _boxPrefab{};
        PROPERTY( Required, Category = "View", DisplayName = "Rim Prefab", Tooltip = "Unit sphere repeated around the rim" )
        AssetRef<PrefabAsset> _rimPrefab{};
        PROPERTY( Required, Category = "View", DisplayName = "Floor Color" )
        SRGBColor _floorColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Line Color" )
        SRGBColor _lineColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Board Color" )
        SRGBColor _boardColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Rim Color" )
        SRGBColor _rimColor{};

        PROPERTY( NoSave )
        PrefabViewPool _boxViews;
        PROPERTY( NoSave )
        PrefabViewPool _rimViews;
    };

    BasketballViewComponent::BasketballViewComponent( GameObject& owner )
        : SportsViewComponent( owner, GameModeViewBinding::of<&BasketballViewComponent::updateView, &BasketballViewComponent::submitInput>() )
        , _boxViews{ *this }
        , _rimViews{ *this }
    {
    }

    BasketballViewComponent::~BasketballViewComponent() = default;

    void BasketballViewComponent::updateView( GameObjectManager& manager, BasketballGameModeComponent& director )
    {
        dispatchInput( manager, director );
        drawFrame( manager, &BasketballViewComponent::showMatch, manager, director );
        updateHUD( director );
    }

    void BasketballViewComponent::submitInput( const GameModeInput& input, BasketballGameModeComponent& director ) const
    {
        const float2    move = readMove( input );
        BasketballInput player;
        player._moveX         = move._x;
        player._moveZ         = move._y;
        player._bShootPressed = input.wasActionPressed( _shootAction ) ? SW_TRUE : SW_FALSE;
        player._bShootHeld    = input.isActionDown( _shootAction ) ? SW_TRUE : SW_FALSE;
        player._bPassPressed  = input.wasActionPressed( _passAction ) ? SW_TRUE : SW_FALSE;
        (void)director.submitPlayerInput( SportsSide::kHome, player ); // 받는지는 부른 쪽이 보았다
    }

    void BasketballViewComponent::showMatch( GameObjectManager& manager, const BasketballGameModeComponent& director )
    {
        const BasketballMatch& match = director.getMatch();
        showField( manager, director.getCatalog() );
        for ( int32 player = 0; player < BasketballMatch::kPlayerCount; ++player )
        {
            const SRGBColor& tint = director.getTeam( BasketballMatch::getSide( player ) )._color;
            showPlayer( manager, match.getPlayers()[player]._body, match.computeJumpLift( player ), tint );
        }
        showMarker( manager, match.getPlayers()[match.getActivePlayer( SportsSide::kHome )]._body );
        showBall( manager, match.getBall(), director.getCatalog().getBall()._radius );
    }

    void BasketballViewComponent::showField( GameObjectManager& manager, const BasketballCatalog& catalog )
    {
        const BasketballFieldDef& field  = catalog.getField();
        const float2              center = ( field._bounds._min + field._bounds._max ) * 0.5f;
        const float2              size   = field._bounds._max - field._bounds._min;
        _boxViews.showStanding( manager, _boxPrefab, AbsolutePosition{ float3::fromHorizontal( center ) + float3::Down * kFloorThickness }, float3{ size._x, kFloorThickness, size._y }, _floorColor );

        const float3 pole = float3::fromHorizontal( field._polePosition );
        _boxViews.showStanding( manager, _boxPrefab, AbsolutePosition{ pole }, float3{ field._poleRadius * 2.0f, field._boardMax._y, field._poleRadius * 2.0f }, _boardColor );
        const float3 boardSize = field._boardMax - field._boardMin;
        const float3 boardFoot = float3{ ( field._boardMin._x + field._boardMax._x ) * 0.5f, field._boardMin._y, ( field._boardMin._z + field._boardMax._z ) * 0.5f };
        _boxViews.showStanding( manager, _boxPrefab, AbsolutePosition{ boardFoot }, boardSize, _boardColor );

        const float32 arcRadius = catalog.getRules()._arcRadius;
        const float3  rimGround = field._rimCenter.getHorizontal();
        for ( int32 mark = 0; mark < kArcMarkCount; ++mark )
        {
            const float32 angle  = MathUtil::kTwoPi * static_cast<float32>( mark ) / kArcMarkCount;
            const float3  offset = float3{ MathUtil::cos( angle ), 0.0f, MathUtil::sin( angle ) } * arcRadius;
            if ( field._bounds.contains( rimGround + offset ) )
                _boxViews.showStanding( manager, _boxPrefab, AbsolutePosition{ rimGround + offset }, float3{ kMarkWidth, kMarkThickness, kMarkWidth }, _lineColor );
        }

        const float32 pointSize = field._rimHalfThickness * 2.0f + kMarkWidth * 0.5f; // 관 굵기 그대로면 멀리서 보이지 않는다
        for ( int32 point = 0; point < kRimPointCount; ++point )
        {
            const float32 angle    = MathUtil::kTwoPi * static_cast<float32>( point ) / kRimPointCount;
            const float3  position = field._rimCenter + float3{ MathUtil::cos( angle ), 0.0f, MathUtil::sin( angle ) } * field._rimRadius;
            (void)_rimViews.show( manager, _rimPrefab, AbsolutePosition{ position }, float3::UnitScale * pointSize, 0.0f, _rimColor );
        }
    }

    void BasketballViewComponent::updateHUD( const BasketballGameModeComponent& director )
    {
        BasketballHUDViewModel& hud     = ensureHUDViewModel<BasketballHUDViewModel>();
        const BasketballMatch&  match   = director.getMatch();
        const int32             active  = match.getActivePlayer( SportsSide::kHome ); // 안방 팀의 번호는 팀 표의 줄 번호와 같다
        const optional<int32>   carrier = match.findCarrier();
        const bool              bAiming = carrier == active && match.getShotCharge() > 0.0f;
        hud.updateBoard( director );
        hud.setCeil( hud._shotClock, match.getShotClock() );
        hud.set( hud._playerName, director.getTeam( SportsSide::kHome )._listPlayer[active]._name );
        hud.setRatio( hud._shotCharge, match.getShotCharge() );
        hud.setShown( hud._shotVisibility, bAiming );
    }
} // namespace sw

#include "BasketballViewComponent.cpp.gen.inl"
