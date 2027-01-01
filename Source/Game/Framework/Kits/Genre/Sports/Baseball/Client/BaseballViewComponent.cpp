#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/array.h"
#include "Core/Container/string.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/UI/Interface/WidgetVisibility.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/PrefabViewPool.h"
#include "Game/Framework/Kits/Genre/Sports/Baseball/Component/BaseballGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/Client/SportsHUDViewModel.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/Client/SportsViewComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        constexpr float32 kGroundThickness = 0.1f;  ///< 바닥 상자의 두께(m). 윗면이 높이 0 에 온다
        constexpr float32 kMarkThickness   = 0.02f; ///< 바닥에 그린 선 · 베이스의 두께(m)
        constexpr float32 kLineWidth       = 0.15f;
        constexpr float32 kBaseSize        = 0.6f;
        constexpr float32 kZoneBarWidth    = 0.03f;
        constexpr float32 kBatterDistance  = 0.9f; ///< 타자가 존 가운데에서 왼쪽(3루 쪽)으로 떨어진 거리
        constexpr float32 kBatHeight       = 1.0f;
        constexpr float32 kBatLength       = 1.0f;
        constexpr float32 kBatWidth        = 0.08f;
        constexpr float32 kTargetScale     = 1.5f; ///< 투구가 지날 자리의 표식은 공의 이 배수다
    } // namespace

    /**
     * @class BaseballHUDViewModel
     * @brief 야구 HUD 의 뷰모델입니다. 점수판에 초 · 말, 볼카운트, 주자, 타자, 구종, 타이밍 막대를 더합니다.
     */
    REFLECT( DisplayName = "Baseball HUD View Model" )
    class BaseballHUDViewModel : public SportsHUDViewModel
    {
    public:
        REFLECT_BODY( Override );

        PROPERTY( DisplayName = "Top Visibility" )
        WidgetVisibility _topVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Bottom Visibility" )
        WidgetVisibility _bottomVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Ball Count" )
        int32 _ballCount{ 0 };
        PROPERTY( DisplayName = "Strike Count" )
        int32 _strikeCount{ 0 };
        PROPERTY( DisplayName = "Out Count" )
        int32 _outCount{ 0 };
        PROPERTY( DisplayName = "First Base Visibility" )
        WidgetVisibility _firstVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Second Base Visibility" )
        WidgetVisibility _secondVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Third Base Visibility" )
        WidgetVisibility _thirdVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Steal Visibility" )
        WidgetVisibility _stealVisibility{ WidgetVisibility::Collapsed };
        PROPERTY( DisplayName = "Batter Name" )
        string _batterName{};
        PROPERTY( DisplayName = "Pitch Name", Tooltip = "Localization key (the source text when the table has no entry)" )
        string _pitchName{};
        PROPERTY( DisplayName = "Pitch Visibility" )
        WidgetVisibility _pitchVisibility{ WidgetVisibility::Collapsed }; ///< 사람이 던질 때만 구종을 보인다
        PROPERTY( DisplayName = "Timing" )
        float32 _timing{ 0.0f }; ///< 0 .. 1. 가득 찼을 때 투수는 떼고 타자는 누르면 가장 좋다
        PROPERTY( DisplayName = "Timing Visibility" )
        WidgetVisibility _timingVisibility{ WidgetVisibility::Collapsed };
    };

    /**
     * @class BaseballViewComponent
     * @brief `Move` 축은 겨눌 자리(투구) · 띄울 높이(타격) · 던질 베이스(수비), 동작 단추는 투구와 타격, 특수 단추는 구종 바꾸기와 도루 · 추가 진루로 넘깁니다. 구장은 카탈로그의 도형 그대로 그립니다.
     */
    REFLECT( Category = "Baseball", DisplayName = "Baseball View", Tooltip = "Client side of a baseball match: turns input into pitching and batting commands, shows the field, players and ball and fills the HUD" )
    class BaseballViewComponent : public SportsViewComponent
    {
    public:
        REFLECT_BODY();

        explicit BaseballViewComponent( GameObject& owner );
        ~BaseballViewComponent() override;

    private:
        /** @brief 틱 뒤 게임 스레드: 입력을 명령으로 내고 모습과 HUD 를 맞춥니다. */
        void updateView( GameObjectManager& manager, BaseballGameModeComponent& director );
        void submitInput( const GameModeInput& input, BaseballGameModeComponent& director ) const;
        void showMatch( GameObjectManager& manager, const BaseballGameModeComponent& director );
        /** @brief 잔디 · 베이스 · 파울선 · 담장입니다. */
        void showField( GameObjectManager& manager, const BaseballFieldDef& field );
        /** @brief 존의 테두리와, 던진 공이 지날 자리입니다. */
        void showZone( GameObjectManager& manager, const BaseballCatalog& catalog, const BaseballMatch& match );
        void showBatter( GameObjectManager& manager, const BaseballMatch& match, const SRGBColor& tint );
        void showRunners( GameObjectManager& manager, const BaseballCatalog& catalog, const BaseballMatch& match, const SRGBColor& tint );
        void updateHUD( const BaseballGameModeComponent& director );

    private:
        PROPERTY( Required, Category = "Input", DisplayName = "Play Action", Tooltip = "InputMap action held to wind up and released to pitch; swings the bat when batting (required)" )
        hashed_string _playAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Special Action", Tooltip = "InputMap action that changes the pitch; steals or sends the runner one more base when batting (required)" )
        hashed_string _specialAction{};
        PROPERTY( Required, Category = "View", DisplayName = "Box Prefab", Tooltip = "Unit cube stretched into the ground, lines, bases, fence and bat" )
        AssetRef<PrefabAsset> _boxPrefab{};
        PROPERTY( Required, Category = "View", DisplayName = "Target Prefab", Tooltip = "Unit sphere shown where the pitch crosses the plate" )
        AssetRef<PrefabAsset> _targetPrefab{};
        PROPERTY( Required, Category = "View", DisplayName = "Ground Color" )
        SRGBColor _groundColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Line Color" )
        SRGBColor _lineColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Fence Color" )
        SRGBColor _fenceColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Zone Color" )
        SRGBColor _zoneColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Bat Color" )
        SRGBColor _batColor{};

        PROPERTY( NoSave )
        PrefabViewPool _boxViews;
        PROPERTY( NoSave )
        PrefabViewPool _targetViews;
    };

    BaseballViewComponent::BaseballViewComponent( GameObject& owner )
        : SportsViewComponent( owner, GameModeViewBinding::of<&BaseballViewComponent::updateView, &BaseballViewComponent::submitInput>() )
        , _boxViews{ *this }
        , _targetViews{ *this }
    {
    }

    BaseballViewComponent::~BaseballViewComponent() = default;

    void BaseballViewComponent::updateView( GameObjectManager& manager, BaseballGameModeComponent& director )
    {
        dispatchInput( manager, director );
        drawFrame( manager, &BaseballViewComponent::showMatch, manager, director );
        updateHUD( director );
    }

    void BaseballViewComponent::submitInput( const GameModeInput& input, BaseballGameModeComponent& director ) const
    {
        const float2  move = readMove( input );
        BaseballInput player;
        player._moveX           = move._x;
        player._moveZ           = move._y;
        player._bActionPressed  = input.wasActionPressed( _playAction ) ? SW_TRUE : SW_FALSE;
        player._bActionHeld     = input.isActionDown( _playAction ) ? SW_TRUE : SW_FALSE;
        player._bSpecialPressed = input.wasActionPressed( _specialAction ) ? SW_TRUE : SW_FALSE;
        (void)director.submitPlayerInput( SportsSide::kHome, player ); // 받는지는 부른 쪽이 보았다
    }

    void BaseballViewComponent::showMatch( GameObjectManager& manager, const BaseballGameModeComponent& director )
    {
        const BaseballMatch&   match       = director.getMatch();
        const BaseballCatalog& catalog     = director.getCatalog();
        const int32            battingSide = match.getBattingSide();
        const SRGBColor&       battingTint = director.getTeam( battingSide )._color;
        showField( manager, catalog.getField() );
        showZone( manager, catalog, match );
        for ( const BaseballDefender& defender : match.getDefenders() )
        {
            showPlayer( manager, defender._body, 0.0f, director.getTeam( SportsSide::getOther( battingSide ) )._color );
        }
        showBatter( manager, match, battingTint );
        showRunners( manager, catalog, match, battingTint );
        const optional<int32> carrier = match.findCarrier();
        if ( carrier.has_value() && battingSide != SportsSide::kHome )
            showMarker( manager, match.getDefenders()[*carrier]._body );
        showBall( manager, match.getBall(), catalog.getBall()._radius );
    }

    void BaseballViewComponent::showField( GameObjectManager& manager, const BaseballFieldDef& field )
    {
        const float2 center = ( field._bounds._min + field._bounds._max ) * 0.5f;
        const float2 size   = field._bounds._max - field._bounds._min;
        _boxViews.showStanding( manager, _boxPrefab, AbsolutePosition{ float3::fromHorizontal( center ) + float3::Down * kGroundThickness }, float3{ size._x, kGroundThickness, size._y }, _groundColor );

        for ( int32 base = 0; base < BaseballMatch::kHomePlate; ++base )
        {
            _boxViews.showStanding( manager, _boxPrefab, AbsolutePosition{ field.computeBasePoint( static_cast<float32>( base ) ) }, float3{ kBaseSize, kMarkThickness, kBaseSize }, _lineColor );
        }
        for ( const float32 cornerX : { field._bounds._min._x, field._bounds._max._x } )
        {
            const float3 corner{ cornerX, 0.0f, MathUtil::abs( cornerX ) }; // 파울선은 45 도다
            (void)_boxViews.show( manager, _boxPrefab, AbsolutePosition{ corner * 0.5f }, float3{ kLineWidth, kMarkThickness, corner.getLength() }, OrientationUtil::computeYaw( corner ), _lineColor );
            _boxViews.showStanding( manager, _boxPrefab, AbsolutePosition{
                                                             float3{ cornerX, 0.0f, center._y }
            },
                                    float3{ field._fenceThickness, field._fenceHeight, size._y }, _fenceColor );
        }
        // 뒤쪽 담장은 카메라를 가려 그리지 않는다. 공은 부딪힌다.
        _boxViews.showStanding( manager, _boxPrefab, AbsolutePosition{
                                                         float3{ center._x, 0.0f, field._bounds._max._y }
        },
                                float3{ size._x, field._fenceHeight, field._fenceThickness }, _fenceColor );
    }

    void BaseballViewComponent::showZone( GameObjectManager& manager, const BaseballCatalog& catalog, const BaseballMatch& match )
    {
        const BaseballZoneDef& zone = catalog.getZone();
        for ( const float32 height : { zone._minHeight, zone._maxHeight } )
        {
            _boxViews.showStanding( manager, _boxPrefab, AbsolutePosition{ float3::Up * height }, float3{ zone._halfWidth * 2.0f, kZoneBarWidth, kZoneBarWidth }, _zoneColor );
        }
        for ( const float32 side : { -zone._halfWidth, zone._halfWidth } )
        {
            _boxViews.showStanding( manager, _boxPrefab, AbsolutePosition{
                                                             float3{ side, zone._minHeight, 0.0f }
            },
                                    float3{ kZoneBarWidth, zone.getHalfHeight() * 2.0f, kZoneBarWidth }, _zoneColor );
        }
        if ( match.getPhase() == BaseballPhase::PitchFlight )
            (void)_targetViews.show( manager, _targetPrefab, AbsolutePosition{ match.getPitchTarget() }, float3::UnitScale * ( catalog.getBall()._radius * 2.0f * kTargetScale ), 0.0f, _zoneColor );
    }

    void BaseballViewComponent::showBatter( GameObjectManager& manager, const BaseballMatch& match, const SRGBColor& tint )
    {
        const BaseballPhase phase    = match.getPhase();
        const bool          bAtPlate = phase == BaseballPhase::PitchSelect || phase == BaseballPhase::Windup || phase == BaseballPhase::PitchFlight;
        if ( bAtPlate == false )
            return;
        FieldPlayer batter;
        batter._position = float3::UnitX * -kBatterDistance;
        batter._facing   = float3::UnitX;
        showPlayer( manager, batter, 0.0f, tint );
        // 방망이는 기다릴 때 뒤(-Z)로 눕고, 휘두르면 존 위로 나온다.
        const bool    bSwingStarted = phase == BaseballPhase::PitchFlight && match.isSwingStarted();
        const float3  direction     = bSwingStarted ? float3::UnitX : -float3::UnitZ;
        const float3  center        = batter._position + float3::Up * kBatHeight + direction * ( kBatLength * 0.5f );
        const float32 yaw           = OrientationUtil::computeYaw( direction );
        (void)_boxViews.show( manager, _boxPrefab, AbsolutePosition{ center }, float3{ kBatWidth, kBatWidth, kBatLength }, yaw, _batColor );
    }

    void BaseballViewComponent::showRunners( GameObjectManager& manager, const BaseballCatalog& catalog, const BaseballMatch& match, const SRGBColor& tint )
    {
        const BaseballFieldDef& field = catalog.getField();
        for ( const BaseballRunner& runner : match.getRunners() )
        {
            const float3 target = field.computeBasePoint( static_cast<float32>( runner._target ) );
            FieldPlayer  body;
            body._position = field.computeBasePoint( runner._run );
            body._facing   = ( runner.isMoving() ? target - body._position : -body._position ).normalizedOr( float3::UnitZ, MathUtil::kLooseEpsilon );
            if ( runner.isMoving() )
                body._velocity = body._facing * catalog.getRunning()._maxSpeed; // 뛰는 모습만 고른다. 자리는 규칙이 정한다
            showPlayer( manager, body, 0.0f, tint );
        }
    }

    void BaseballViewComponent::updateHUD( const BaseballGameModeComponent& director )
    {
        BaseballHUDViewModel&                      hud          = ensureHUDViewModel<BaseballHUDViewModel>();
        const BaseballMatch&                       match        = director.getMatch();
        const int32                                battingSide  = match.getBattingSide();
        const bool                                 bHomeBatting = battingSide == SportsSide::kHome;
        const float32                              timing       = bHomeBatting ? match.getSwingCue() : match.getPitchCharge();
        const array<WidgetVisibility*, 3>          arrBase      = { &hud._firstVisibility, &hud._secondVisibility, &hud._thirdVisibility };
        array<bool, BaseballMatch::kHomePlate + 1> arrOccupied{};
        for ( const BaseballRunner& runner : match.getRunners() )
        {
            arrOccupied[runner._target] = arrOccupied[runner._target] || runner.isMoving() == false;
        }

        hud.updateBoard( director );
        hud.setShown( hud._topVisibility, bHomeBatting == false );
        hud.setShown( hud._bottomVisibility, bHomeBatting );
        hud.set( hud._ballCount, match.getBallCount() );
        hud.set( hud._strikeCount, match.getStrikeCount() );
        hud.set( hud._outCount, match.getOutCount() );
        for ( int32 index = 0; index < static_cast<int32>( arrBase.size() ); ++index )
        {
            hud.setShown( *arrBase[index], arrOccupied[BaseballMatch::kFirstBase + index] );
        }
        hud.setShown( hud._stealVisibility, match.isStealing() );
        hud.set( hud._batterName, director.getTeam( battingSide )._listPlayer[match.getBatter()]._name );
        hud.set( hud._pitchName, director.getCatalog().getPitches().getAt( match.getPitch() )._name );
        hud.setShown( hud._pitchVisibility, bHomeBatting == false );
        hud.setRatio( hud._timing, timing );
        hud.setShown( hud._timingVisibility, timing > 0.0f );
    }
} // namespace sw

#include "BaseballViewComponent.cpp.gen.inl"
