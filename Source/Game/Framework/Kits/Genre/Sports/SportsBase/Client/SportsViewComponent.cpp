#include "pch.h"

#include "Game/Framework/Kits/Genre/Sports/SportsBase/Client/SportsViewComponent.h"

#include "Core/Math/OrientationUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Kits/Genre/Sports/SportsBase/BallDef.h"
#include "Game/Framework/Kits/Genre/Sports/SportsBase/FieldPlayer.h"

namespace sw
{
    namespace
    {
        constexpr float32 kMarkerThickness = 0.02f; ///< 발밑 표식의 두께(m)
    } // namespace

    SportsViewComponent::SportsViewComponent( GameObject& owner, const GameModeViewBinding& binding )
        : GameModeViewComponent( owner, binding )
        , _playerViews{ *this }
        , _ballViews{ *this }
        , _markerViews{ *this }
    {
    }

    SportsViewComponent::~SportsViewComponent() = default;

    void SportsViewComponent::showPlayer( GameObjectManager& manager, const FieldPlayer& player, float32 lift, const SRGBColor& tint )
    {
        const AbsolutePosition foot{ player._position + float3::Up * lift };
        // 스폰 예산이 닳아 아직 못 세운 것은 다음 프레임에 이어 세운다(`PrefabViewPool::show`).
        (void)_playerViews.show( manager, _playerPrefab, foot, float3::UnitScale * _playerHeight, OrientationUtil::computeYaw( player._facing ), tint );
    }

    void SportsViewComponent::showBall( GameObjectManager& manager, const BallState& ball, float32 radius )
    {
        (void)_ballViews.show( manager, _ballPrefab, AbsolutePosition{ ball._position }, float3::UnitScale * ( radius * 2.0f ), 0.0f, _ballColor );
    }

    void SportsViewComponent::showMarker( GameObjectManager& manager, const FieldPlayer& player )
    {
        _markerViews.showStanding( manager, _markerPrefab, AbsolutePosition{ player._position }, float3{ 1.0f, kMarkerThickness, 1.0f }, _markerColor );
    }
} // namespace sw
