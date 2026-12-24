#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Survival/Component/BodyPartAimComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    BodyPartAimComponent::BodyPartAimComponent( GameObject& owner )
        : Component{ owner }
        , _focusIndex{}
        , _partIndex{}
    {
    }

    void BodyPartAimComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _focusIndex = PawnComponent::findOwnerButton( *this, _focusButton );
        _partIndex  = PawnComponent::findOwnerButton( *this, _partButton );
    }

    void BodyPartAimComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const float32 seconds = context.getDeltaTime().count();
        _cooldownLeft         = MathUtil::max( 0.0f, _cooldownLeft - seconds );
        if ( isAiming() )
        {
            _aimLeft -= seconds;
            if ( isAiming() == false )
                endAim();
        }
        const PawnComponent* pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr )
            return;
        if ( pPawn->wasButtonTriggered( _focusIndex ) )
            (void)toggleAim(); // 대기 중이면 아무 일도 없다
        else if ( pPawn->wasButtonTriggered( _partIndex ) )
            cyclePart();
    }

    bool BodyPartAimComponent::toggleAim()
    {
        if ( isAiming() )
        {
            endAim();
            return true;
        }
        if ( _cooldownLeft > 0.0f )
            return false;
        _aimLeft = _maxAimDuration.toSecondsFloat32();
        _part    = AimPart::Torso;
        return true;
    }

    void BodyPartAimComponent::cyclePart()
    {
        if ( isAiming() == false )
            return;
        switch ( _part )
        {
            case AimPart::Torso:
                _part = AimPart::Head;
                break;
            case AimPart::Head:
                _part = AimPart::Legs;
                break;
            case AimPart::Legs:
                _part = AimPart::Torso;
                break;
        }
    }

    bool BodyPartAimComponent::consumeAim( float32 damage, float32& outBodyDamage, float32& outLegDamage )
    {
        if ( isAiming() == false )
            return false;
        outBodyDamage = _part == AimPart::Head ? damage * _partScale : ( _part == AimPart::Torso ? damage : 0.0f );
        outLegDamage  = _part == AimPart::Legs ? damage * _partScale : 0.0f;
        endAim();
        return true;
    }

    bool BodyPartAimComponent::isAnyAiming( const GameObjectManager& manager )
    {
        for ( const BodyPartAimComponent* pAim : manager.getComponentRegistry().getAll<BodyPartAimComponent>() )
        {
            if ( pAim->isAiming() )
                return true;
        }
        return false;
    }

    MovementConstraint BodyPartAimComponent::readMovementConstraint() const
    {
        MovementConstraint constraint{};
        if ( isAiming() )
            constraint._speedScale = 0.0f;
        return constraint;
    }

    void BodyPartAimComponent::endAim()
    {
        _aimLeft      = 0.0f;
        _cooldownLeft = _cooldown.toSecondsFloat32();
    }
} // namespace sw
