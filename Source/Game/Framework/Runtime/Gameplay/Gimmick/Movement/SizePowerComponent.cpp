#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/SizePowerComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Character/Hit/CharacterRayHit.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Object/GameObject/Tick/TickTurn.h"

#include "Game/Framework/Runtime/Character/Movement/CharacterMovementComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"

namespace sw
{
    SizePowerComponent::SizePowerComponent( GameObject& owner )
        : Component{ owner }
        , _bGlide{ SW_FALSE }
        , _bTuningChanged{ SW_FALSE }
        , _hitSubscription{}
    {
    }

    void SizePowerComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _hitSubscription = GameObjectEvents::listen<&SizePowerComponent::handleHit>( *this, &GameObjectEvents::_hitReceived );
    }

    void SizePowerComponent::onEndPlay()
    {
        _hitSubscription = Subscription{};
        Component::onEndPlay();
    }

    void SizePowerComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.forEachStep( *this, &SizePowerComponent::stepOnce );
    }

    void SizePowerComponent::stepOnce()
    {
        if ( _invulnerableStepsLeft > 0 )
            --_invulnerableStepsLeft;
    }

    bool SizePowerComponent::grow()
    {
        SceneComponent* const pRoot = findOwnerScene();
        if ( pRoot == nullptr || isGrown() )
            return false;
        if ( const GameObjectManager* const pManager = findManager() )
        {
            const float3    top = pRoot->getWorldPosition() + float3{ 0.0f, _bodyHeight, 0.0f };
            CharacterRayHit hit;
            if ( CharacterRayHit::raycast3D( *pManager, top, float3{ 0.0f, 1.0f, 0.0f }, _bodyHeight * ( _grownScale - 1.0f ), CharacterRayHit::kAllLayers, getOwner().getObjectID(), hit ) )
                return false;
        }
        pRoot->setLocalScale( pRoot->getLocalScale() * _grownScale );
        ++_growCount;
        return true;
    }

    bool SizePowerComponent::grantGlide()
    {
        if ( _bGlide == SW_TRUE || applyGlide( true ) == false )
            return false;
        _bGlide = SW_TRUE;
        ++_glideCount;
        return true;
    }

    void SizePowerComponent::onStateApplied( bool bRestored )
    {
        Component::onStateApplied( bRestored );
        if ( _bGlide == SW_TRUE || _bTuningChanged == SW_TRUE )
            (void)applyGlide( _bGlide == SW_TRUE ); // 이동이 없는 몸은 능력을 받은 적이 없다
    }

    bool SizePowerComponent::applyGlide( bool bGlide )
    {
        CharacterMovementComponent* const pMovement = getOwner().getComponent<CharacterMovementComponent>();
        if ( pMovement == nullptr )
            return false;
        CharacterTraversalDef tuning = pMovement->getTraversalTuning();
        tuning._bGlide               = bGlide;
        pMovement->setTraversalTuning( tuning );
        _bTuningChanged = SW_TRUE;
        return true;
    }

    void SizePowerComponent::handleHit( const HitInfo& /*hit*/ )
    {
        if ( _invulnerableStepsLeft > 0 )
            return;
        if ( _bGlide == SW_TRUE )
        {
            _bGlide = SW_FALSE;
            (void)applyGlide( false ); // 능력을 줄 때 이동이 있었다
            _invulnerableStepsLeft = TickTurn::countIntervals( kTickInterval, _invulnerableTime, 1 );
            return;
        }
        SceneComponent* const pRoot = findOwnerScene();
        if ( pRoot == nullptr || isGrown() == false )
            return;
        pRoot->setLocalScale( pRoot->getLocalScale() * ( 1.0f / _grownScale ) );
        ++_shrinkCount;
        _invulnerableStepsLeft = TickTurn::countIntervals( kTickInterval, _invulnerableTime, 1 );
    }
} // namespace sw

namespace sw
{
    SizePowerItemComponent::SizePowerItemComponent( GameObject& owner )
        : TriggerComponent( owner, GameplayAuthority::Server )
        , _bGrantsGlide{ SW_FALSE }
    {
    }

    bool SizePowerItemComponent::onVolumeActivated( const GameObject& activator )
    {
        GameObject* const         pTarget = resolveMutableActivator( activator );
        SizePowerComponent* const pPower  = pTarget != nullptr ? pTarget->getComponent<SizePowerComponent>() : nullptr;
        if ( pPower == nullptr )
            return false;
        const bool bGiven = _bGrantsGlide == SW_TRUE ? pPower->grantGlide() : pPower->grow();
        if ( bGiven == false )
            return false;
        GimmickUtil::setBodyActive( getOwner(), false, this );
        return true;
    }
} // namespace sw
