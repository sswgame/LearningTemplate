/**
 * @file SportsViewComponent.h
 * @brief 스포츠 뷰의 바탕입니다. 이동 입력, 선수와 공의 모습을 종목마다 다시 적지 않게 합니다.
 * @details 경기장(코트 · 다이아몬드 · 골대)과 종목의 조작 단추는 종목 뷰가 든다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Color.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Platform/Input/Map/GameInputView.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewPool.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct BallState;
    struct FieldPlayer;
    class PrefabAsset;

    /**
     * @class SportsViewComponent
     * @brief 선수(키 1 m 사람 프리팹을 늘린다) · 공(지름 1 m 공을 줄인다) · 조작 표식을 그립니다.
     */
    REFLECT( Abstract, Category = "Sports", DisplayName = "Sports View", Tooltip = "Base of the sports views: reads the move axis and shows the players, the ball and the marker under the controlled player" )
    class SW_KIT_BASE_CLIENT_API SportsViewComponent : public GameModeViewComponent
    {
    public:
        REFLECT_BODY();

        ~SportsViewComponent() override;

    protected:
        explicit SportsViewComponent( GameObject& owner, const GameModeViewBinding& binding );

        /** @brief 이동 축(x 는 옆, y 는 앞뒤)입니다. */
        float2 readMove( const GameModeInput& input ) const { return input.getVector2D( _moveAction ); }
        /** @brief 선수 하나를 팀 색 @p tint 로 세웁니다. @p lift 는 뛰어오른 높이(m)다. */
        void showPlayer( GameObjectManager& manager, const FieldPlayer& player, float32 lift, const SRGBColor& tint );
        void showBall( GameObjectManager& manager, const BallState& ball, float32 radius );
        /** @brief 사람이 지금 모는 선수의 발밑 표식입니다. */
        void showMarker( GameObjectManager& manager, const FieldPlayer& player );

    private:
        PROPERTY( Category = "Input", DisplayName = "Move Action", Tooltip = "InputMap 2D action that moves the controlled player (required)" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "View", DisplayName = "Player Prefab", Tooltip = "Person 1 m tall standing on its origin" )
        AssetRef<PrefabAsset> _playerPrefab{};
        PROPERTY( Required, Category = "View", DisplayName = "Ball Prefab", Tooltip = "Sphere of 1 m diameter" )
        AssetRef<PrefabAsset> _ballPrefab{};
        PROPERTY( Required, Category = "View", DisplayName = "Marker Prefab", Tooltip = "Flat shape of 1 m under the controlled player" )
        AssetRef<PrefabAsset> _markerPrefab{};
        PROPERTY( Required, Category = "View", DisplayName = "Player Height", Min = 0.5 )
        float32 _playerHeight{ 0.0f };
        PROPERTY( Required, Category = "View", DisplayName = "Ball Color" )
        SRGBColor _ballColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Marker Color" )
        SRGBColor _markerColor{};

        PROPERTY( NoSave )
        PrefabViewPool _playerViews;
        PROPERTY( NoSave )
        PrefabViewPool _ballViews;
        PROPERTY( NoSave )
        PrefabViewPool _markerViews;
    };
} // namespace sw
