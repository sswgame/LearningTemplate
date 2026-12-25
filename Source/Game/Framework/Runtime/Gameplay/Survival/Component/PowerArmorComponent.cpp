#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Survival/Component/PowerArmorComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"

namespace sw
{
    PowerArmorComponent::PowerArmorComponent( GameObject& owner )
        : Component{ owner }
        , _wearIndex{}
    {
    }

    void PowerArmorComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _wearIndex = PawnComponent::findOwnerButton( *this, _wearButton );
    }

    void PowerArmorComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( isWorn() )
            _charge = MathUtil::max( 0.0f, _charge - context.getDeltaTime().count() );
        const PawnComponent* pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr || pPawn->wasButtonTriggered( _wearIndex ) == false )
            return;
        context.deferPostTickOnComponent( *this, []( PowerArmorComponent& self, GameObjectManager& )
        { (void)self.toggleWorn(); } ); // 입을 수 없으면 아무 일도 없다
    }

    bool PowerArmorComponent::toggleWorn()
    {
        if ( isWorn() )
        {
            _bWorn = SW_FALSE;
            return true;
        }
        const InventoryComponent* pBag = InventoryComponent::findForUser( getOwner() );
        if ( pBag == nullptr || pBag->countItem( _suitItem.key() ) <= 0 )
            return false;
        if ( _charge <= 0.0f )
        {
            if ( InventoryComponent::payFromUser( getOwner(), _coreItem.key(), 1 ) == false )
                return false;
            _charge = _coreDuration.toSecondsFloat32();
        }
        _bWorn = SW_TRUE;
        return true;
    }

    bool PowerArmorComponent::absorbBite()
    {
        if ( isWorn() == false || _charge <= 0.0f )
            return false;
        _charge = MathUtil::max( 0.0f, _charge - _biteCost.toSecondsFloat32() );
        return true;
    }

    MovementConstraint PowerArmorComponent::readMovementConstraint() const
    {
        MovementConstraint constraint{};
        if ( isWorn() )
            constraint._speedScale = _charge > 0.0f ? _speedScale : _emptySpeedScale;
        return constraint;
    }
} // namespace sw
