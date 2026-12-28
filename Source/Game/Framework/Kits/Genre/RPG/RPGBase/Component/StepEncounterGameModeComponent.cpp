#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/RPGBase/Component/StepEncounterGameModeComponent.h"

#include "Core/Math/DeterministicRandom32.h"

#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"

namespace sw
{
    StepEncounterGameModeComponent::StepEncounterGameModeComponent( GameObject& owner )
        : GroundWalkGameModeComponent{ owner }
    {
    }

    StepEncounterGameModeComponent::~StepEncounterGameModeComponent() = default;

    bool StepEncounterGameModeComponent::isNear( const float2& target ) const
    {
        return float2::getDistanceSquared( getGroundPosition(), target ) <= _useRadius * _useRadius;
    }

    void StepEncounterGameModeComponent::placeWalker( const float2& ground )
    {
        placePlayer( ground );
        _stride.reset();
    }

    int32 StepEncounterGameModeComponent::walkSteps( float32 deltaTime )
    {
        _stride.add( walk( deltaTime ) / _stepLength );
        return _stride.takeWhole();
    }

    uint32 StepEncounterGameModeComponent::takeBattleSeed()
    {
        stopWalk();
        _stride.reset();
        ++_battleCount;
        return DeterministicRandom32::deriveSeed( getSeed(), static_cast<uint32>( _battleCount ) );
    }

    void StepEncounterGameModeComponent::queueEncounterSound()
    {
        getSoundQueue().queueEvent( _encounterSound );
    }

    void StepEncounterGameModeComponent::queueRestSound()
    {
        getSoundQueue().queueEvent( _restSound );
    }
} // namespace sw
