#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/SizePowerUpComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Character/Hit/CharacterHitResult.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Object/GameObject/Tick/TickSchedule.h"

#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"
#include "Game/Framework/Runtime/Character/Movement/CharacterMovementComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"

namespace sw
{
    /**
     * @class SizePowerUpItemComponent
     * @brief 들어온 것이 `SizePowerUpComponent` 를 가졌으면 키우거나 활강 능력을 주고 자기 몸을 치웁니다.
     */
    REFLECT( Category = "Gimmick", DisplayName = "Size Power Item", Tooltip = "Power item that grows the body that touches it" )
    class SizePowerUpItemComponent : public TriggerComponent
    {
    public:
        REFLECT_BODY();

        explicit SizePowerUpItemComponent( GameObject& owner );
        ~SizePowerUpItemComponent() override = default;

    protected:
        [[nodiscard]] bool onVolumeActivated( const GameObject& activator ) override;

    private:
        PROPERTY( Category = "Power", DisplayName = "Grants Glide", Tooltip = "Gives the glide ability instead of growing" )
        uint8 _bGrantsGlide : 1;
    };

    SizePowerUpComponent::SizePowerUpComponent( GameObject& owner )
        : Component{ owner }
        , _bGlide{ SW_FALSE }
        , _bTuningChanged{ SW_FALSE }
        , _hitSubscription{}
    {
    }

    void SizePowerUpComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _hitSubscription = GameObjectEvents::listen<&SizePowerUpComponent::handleHit>( *this, &GameObjectEvents::_hitReceived );
    }

    void SizePowerUpComponent::onEndPlay()
    {
        _hitSubscription = Subscription{};
        Component::onEndPlay();
    }

    void SizePowerUpComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.forEachStep( *this, &SizePowerUpComponent::stepOnce );
    }

    void SizePowerUpComponent::stepOnce()
    {
        if ( _invulnerableStepsLeft > 0 )
            --_invulnerableStepsLeft;
    }

    bool SizePowerUpComponent::grow()
    {
        SceneComponent* const pRoot = findOwnerScene();
        if ( pRoot == nullptr || isGrown() )
            return false;
        if ( const GameObjectManager* const pManager = findManager() )
        {
            const float3       top = pRoot->getWorldPosition() + float3{ 0.0f, _bodyHeight, 0.0f };
            CharacterHitResult hit;
            if ( CharacterHitResult::raycast3D( *pManager, top, float3{ 0.0f, 1.0f, 0.0f }, _bodyHeight * ( _grownScale - 1.0f ), PhysicsLayerMask::makeAll(), getOwner().getObjectID(), hit ) )
                return false;
        }
        pRoot->setLocalScale( pRoot->getLocalScale() * _grownScale );
        ++_growCount;
        return true;
    }

    bool SizePowerUpComponent::grantGlide()
    {
        if ( _bGlide == SW_TRUE || applyGlide( true ) == false )
            return false;
        _bGlide = SW_TRUE;
        ++_glideCount;
        return true;
    }

    void SizePowerUpComponent::onStateApplied( bool bRestored )
    {
        Component::onStateApplied( bRestored );
        if ( _bGlide == SW_TRUE || _bTuningChanged == SW_TRUE )
            (void)applyGlide( _bGlide == SW_TRUE ); // 이동이 없는 몸은 능력을 받은 적이 없다
    }

    bool SizePowerUpComponent::applyGlide( bool bGlide )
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

    void SizePowerUpComponent::handleHit( const HitInfo& /*hit*/ )
    {
        if ( _invulnerableStepsLeft > 0 )
            return;
        if ( _bGlide == SW_TRUE )
        {
            _bGlide = SW_FALSE;
            (void)applyGlide( false ); // 능력을 줄 때 이동이 있었다
            _invulnerableStepsLeft = TickSchedule::computeIntervalCount( kTickInterval, _invulnerableTime, 1 );
            return;
        }
        SceneComponent* const pRoot = findOwnerScene();
        if ( pRoot == nullptr || isGrown() == false )
            return;
        pRoot->setLocalScale( pRoot->getLocalScale() * ( 1.0f / _grownScale ) );
        ++_shrinkCount;
        _invulnerableStepsLeft = TickSchedule::computeIntervalCount( kTickInterval, _invulnerableTime, 1 );
    }

    SizePowerUpItemComponent::SizePowerUpItemComponent( GameObject& owner )
        : TriggerComponent( owner, GameplayAuthority::Server )
        , _bGrantsGlide{ SW_FALSE }
    {
    }

    bool SizePowerUpItemComponent::onVolumeActivated( const GameObject& activator )
    {
        GameObject* const           pTarget = resolveMutableActivator( activator );
        SizePowerUpComponent* const pPower  = pTarget != nullptr ? pTarget->getComponent<SizePowerUpComponent>() : nullptr;
        if ( pPower == nullptr )
            return false;
        const bool bGiven = _bGrantsGlide == SW_TRUE ? pPower->grantGlide() : pPower->grow();
        if ( bGiven == false )
            return false;
        GimmickUtil::setBodyActive( getOwner(), false, this );
        return true;
    }
} // namespace sw

#include "SizePowerUpComponent.cpp.gen.inl"
