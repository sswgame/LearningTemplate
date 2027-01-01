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
#include "Game/Framework/Kits/Genre/Sports/Soccer/Component/SoccerGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/Client/SportsHUDViewModel.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/Client/SportsViewComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        constexpr float32 kFloorThickness  = 0.1f;  ///< 바닥 상자의 두께(m). 윗면이 높이 0 에 온다
        constexpr float32 kMarkThickness   = 0.01f; ///< 바닥에 그린 선의 두께(m)
        constexpr float32 kMarkWidth       = 0.12f;
        constexpr int32   kCircleMarkCount = 32; ///< 가운데 원을 잇는 조각의 수
        constexpr float32 kCircleRadius    = 3.0f;
        constexpr float32 kPostWidth       = 0.12f; ///< 골대 기둥 · 가로대의 굵기(m)
        constexpr float32 kWallHeight      = 1.0f;  ///< 보이는 벽의 높이. 공은 지붕까지 막히지만 선수를 가리지 않게 낮게 그린다
        constexpr float32 kWallThickness   = 0.15f;
    } // namespace

    /**
     * @class SoccerHUDViewModel
     * @brief 축구 HUD 의 뷰모델입니다. 점수판에 조작 선수와 슛의 세기를 더합니다.
     */
    REFLECT( DisplayName = "Soccer HUD View Model" )
    class SoccerHUDViewModel : public SportsHUDViewModel
    {
    public:
        REFLECT_BODY( Override );

        PROPERTY( DisplayName = "Player Name" )
        string _playerName{}; ///< 지금 모는 선수
        PROPERTY( DisplayName = "Shot Charge" )
        float32 _shotCharge{ 0.0f }; ///< 0 .. 1. 셀수록 빠르고 높다
        PROPERTY( DisplayName = "Shot Visibility" )
        WidgetVisibility _shotVisibility{ WidgetVisibility::Collapsed };
    };

    /**
     * @class SoccerViewComponent
     * @brief `Move` 축은 이동(슛을 떼는 순간에는 겨눔), 슛은 누른 동안 세기를 모아 떼면 차기, 패스는 패스(공이 없으면 태클), 감아차기는 슛을 뗄 때 함께 누르기로 넘깁니다. 경기장은 카탈로그의 치수로 그립니다.
     */
    REFLECT( Category = "Soccer", DisplayName = "Soccer View", Tooltip = "Client side of a soccer match: turns input into player commands, shows the walled field, players and ball and fills the HUD" )
    class SoccerViewComponent : public SportsViewComponent
    {
    public:
        REFLECT_BODY();

        explicit SoccerViewComponent( GameObject& owner );
        ~SoccerViewComponent() override;

    private:
        /** @brief 틱 뒤 게임 스레드: 입력을 명령으로 내고 모습과 HUD 를 맞춥니다. */
        void updateView( GameObjectManager& manager, SoccerGameModeComponent& director );
        void submitInput( const GameModeInput& input, SoccerGameModeComponent& director ) const;
        void showMatch( GameObjectManager& manager, const SoccerGameModeComponent& director );
        /** @brief 바닥 · 선 · 벽 · 골대입니다. */
        void showField( GameObjectManager& manager, const SoccerFieldDef& field );
        /** @brief 바닥 가운데가 @p foot 인 크기 @p size 의 상자입니다. */
        void showBox( GameObjectManager& manager, const float3& foot, const float3& size, const SRGBColor& tint );
        void updateHUD( const SoccerGameModeComponent& director );

    private:
        PROPERTY( Required, Category = "Input", DisplayName = "Shoot Action", Tooltip = "InputMap action held to charge the shot and released to kick (required)" )
        hashed_string _shootAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Pass Action", Tooltip = "InputMap action that passes the ball; tackles without the ball (required)" )
        hashed_string _passAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Curl Action", Tooltip = "InputMap action held while the shot is released to curl it (required)" )
        hashed_string _curlAction{};
        PROPERTY( Required, Category = "View", DisplayName = "Box Prefab", Tooltip = "Unit cube stretched into the floor, lines, walls and goals" )
        AssetRef<PrefabAsset> _boxPrefab{};
        PROPERTY( Required, Category = "View", DisplayName = "Floor Color" )
        SRGBColor _floorColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Line Color" )
        SRGBColor _lineColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Wall Color" )
        SRGBColor _wallColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Goal Color" )
        SRGBColor _goalColor{};

        PROPERTY( NoSave )
        PrefabViewPool _boxViews;
    };

    SoccerViewComponent::SoccerViewComponent( GameObject& owner )
        : SportsViewComponent( owner, GameModeViewBinding::of<&SoccerViewComponent::updateView, &SoccerViewComponent::submitInput>() )
        , _boxViews{ *this }
    {
    }

    SoccerViewComponent::~SoccerViewComponent() = default;

    void SoccerViewComponent::updateView( GameObjectManager& manager, SoccerGameModeComponent& director )
    {
        dispatchInput( manager, director );
        drawFrame( manager, &SoccerViewComponent::showMatch, manager, director );
        updateHUD( director );
    }

    void SoccerViewComponent::submitInput( const GameModeInput& input, SoccerGameModeComponent& director ) const
    {
        const float2 move = readMove( input );
        SoccerInput  player;
        player._moveX         = move._x;
        player._moveZ         = move._y;
        player._bShootPressed = input.wasActionPressed( _shootAction ) ? SW_TRUE : SW_FALSE;
        player._bShootHeld    = input.isActionDown( _shootAction ) ? SW_TRUE : SW_FALSE;
        player._bCurlHeld     = input.isActionDown( _curlAction ) ? SW_TRUE : SW_FALSE;
        player._bPassPressed  = input.wasActionPressed( _passAction ) ? SW_TRUE : SW_FALSE;
        (void)director.submitPlayerInput( SportsSide::kHome, player ); // 받는지는 부른 쪽이 보았다
    }

    void SoccerViewComponent::showMatch( GameObjectManager& manager, const SoccerGameModeComponent& director )
    {
        const SoccerMatch& match = director.getMatch();
        showField( manager, director.getCatalog().getField() );
        for ( int32 player = 0; player < SoccerMatch::kPlayerCount; ++player )
        {
            showPlayer( manager, match.getPlayers()[player]._body, 0.0f, director.getTeam( SoccerMatch::getSide( player ) )._color );
        }
        showMarker( manager, match.getPlayers()[match.getActivePlayer( SportsSide::kHome )]._body );
        showBall( manager, match.getBall(), director.getCatalog().getBall()._radius );
    }

    void SoccerViewComponent::showBox( GameObjectManager& manager, const float3& foot, const float3& size, const SRGBColor& tint )
    {
        _boxViews.showStanding( manager, _boxPrefab, AbsolutePosition{ foot }, size, tint );
    }

    void SoccerViewComponent::showField( GameObjectManager& manager, const SoccerFieldDef& field )
    {
        const float32 width     = field._halfWidth * 2.0f;
        const float32 netLine   = field._halfLength + field._goalDepth;
        const float32 sideWidth = field._halfWidth - field._goalHalfWidth; // 골대 양옆 끝벽의 폭
        showBox( manager, float3::Down * kFloorThickness, float3{ width, kFloorThickness, netLine * 2.0f }, _floorColor );
        showBox( manager, float3{}, float3{ width, kMarkThickness, kMarkWidth }, _lineColor );
        for ( int32 mark = 0; mark < kCircleMarkCount; ++mark )
        {
            const float32 angle = MathUtil::kTwoPi * static_cast<float32>( mark ) / kCircleMarkCount;
            showBox( manager, float3{ MathUtil::cos( angle ), 0.0f, MathUtil::sin( angle ) } * kCircleRadius, float3{ kMarkWidth, kMarkThickness, kMarkWidth }, _lineColor );
        }
        for ( const float32 sign : { 1.0f, -1.0f } )
        {
            const float32 goalZ = sign * field._halfLength;
            const float32 wallZ = goalZ + sign * kWallThickness * 0.5f;
            const float32 postX = sign * ( field._goalHalfWidth + kPostWidth * 0.5f );
            const float32 sideX = sign * ( field._goalHalfWidth + sideWidth * 0.5f );
            showBox( manager, float3::UnitX * ( sign * ( field._halfWidth + kWallThickness * 0.5f ) ), float3{ kWallThickness, kWallHeight, netLine * 2.0f }, _wallColor );
            showBox( manager, float3::UnitZ * goalZ, float3{ width, kMarkThickness, kMarkWidth }, _lineColor );
            showBox( manager, float3{ sideX, 0.0f, wallZ }, float3{ sideWidth, kWallHeight, kWallThickness }, _wallColor );
            showBox( manager, float3{ -sideX, 0.0f, wallZ }, float3{ sideWidth, kWallHeight, kWallThickness }, _wallColor );
            showBox( manager, float3{ postX, 0.0f, goalZ }, float3{ kPostWidth, field._goalHeight, kPostWidth }, _goalColor );
            showBox( manager, float3{ -postX, 0.0f, goalZ }, float3{ kPostWidth, field._goalHeight, kPostWidth }, _goalColor );
            showBox( manager, float3{ 0.0f, field._goalHeight, goalZ }, float3{ ( field._goalHalfWidth + kPostWidth ) * 2.0f, kPostWidth, kPostWidth }, _goalColor );
            showBox( manager, float3::UnitZ * ( sign * netLine ), float3{ field._goalHalfWidth * 2.0f, kWallHeight, kWallThickness }, _goalColor );
        }
    }

    void SoccerViewComponent::updateHUD( const SoccerGameModeComponent& director )
    {
        SoccerHUDViewModel&   hud     = ensureHUDViewModel<SoccerHUDViewModel>();
        const SoccerMatch&    match   = director.getMatch();
        const int32           active  = match.getActivePlayer( SportsSide::kHome ); // 안방 팀의 번호는 팀 표의 줄 번호와 같다
        const optional<int32> carrier = match.findCarrier();
        const bool            bAiming = carrier == active && match.getShotCharge() > 0.0f;
        hud.updateBoard( director );
        hud.set( hud._playerName, director.getTeam( SportsSide::kHome )._listPlayer[active]._name );
        hud.setRatio( hud._shotCharge, match.getShotCharge() );
        hud.setShown( hud._shotVisibility, bAiming );
    }
} // namespace sw

#include "SoccerViewComponent.cpp.gen.inl"
