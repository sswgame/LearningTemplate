#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/RPGBase/Component/GroundWalkGameModeComponent.h"

#include "Core/Math/AABB2D.h"

namespace sw
{
    GroundWalkGameModeComponent::GroundWalkGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
    {
        constexpr uint32 kKitDefaultSeed = 7; // 씬이 `_seed` 를 적으면 그 값이다
        setSeed( kKitDefaultSeed );
    }

    GroundWalkGameModeComponent::~GroundWalkGameModeComponent() = default;

    bool GroundWalkGameModeComponent::submitMove( float2 move )
    {
        if ( isMatchInProgress() == false || isWalkPhase() == false )
            return false;
        _commandMove = move;
        return true;
    }

    bool GroundWalkGameModeComponent::tryGetCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const
    {
        return tryMakeCameraFocus( findCameraFocus()._value, outFocusObject, outFocusPosition );
    }

    void GroundWalkGameModeComponent::placePlayer( const float2& ground )
    {
        _playerPosition = ground;
        stopWalk();
    }

    float32 GroundWalkGameModeComponent::walk( float32 deltaTime )
    {
        const float2 before = _playerPosition;
        _playerPosition     = makeWalkSettings().walk( findManager(), before, _commandMove, deltaTime );
        return float2::getDistance( before, _playerPosition );
    }

    bool GroundWalkGameModeComponent::isInWalkBox() const
    {
        const GroundWalkSettings settings = makeWalkSettings();
        return AABB2D{ settings._min, settings._max }.contains( _playerPosition );
    }
} // namespace sw
