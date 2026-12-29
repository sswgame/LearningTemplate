#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Party/CoopActionComponent.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/GimmickTriggerComponent.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    namespace
    {
        const StatefulComponentAutoRegister<CoopActionComponent> s_coopActionStateRegistration{ "CoopActionComponent" };
    } // namespace

    CoopActionComponent::CoopActionComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void CoopActionComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _bCompleted )
            return;
        // 다른 폰의 의도 · 위치를 읽고 신호를 쓰므로 틱 뒤에 본다
        _pendingSeconds += context.getDeltaTime().count();
        context.deferPostTickOnComponent( *this, []( CoopActionComponent& self )
        { self.updateRoles( std::exchange( self._pendingSeconds, 0.0f ) ); } );
    }

    void CoopActionComponent::updateRoles( float32 deltaTime )
    {
        GameObjectManager* const pManager = findMutableManager();
        const bool               bIdle    = _bCompleted || _listRole.empty();
        if ( pManager == nullptr || bIdle )
            return;
        _listOccupant.assign( _listRole.size(), GameObjectHandle{} );
        _listClaim.resize( _listRole.size() );
        for ( const PawnComponent* pPawn : pManager->getComponentRegistry().getAll<PawnComponent>() )
        {
            const SceneComponent* pRoot = pPawn->findOwnerScene();
            if ( pRoot == nullptr || pPawn->isButtonDown( pPawn->findButton( _button ) ) == false )
                continue;
            for ( size_t roleIndex = 0; roleIndex < _listRole.size(); ++roleIndex )
            {
                const optional<float3> spot   = findRolePosition( roleIndex );
                const bool             bTaken = _listOccupant[roleIndex].isValid() || spot.has_value() == false;
                if ( bTaken || float3::getHorizontalDistance( *spot, pRoot->getWorldPosition() ) > _radius )
                    continue;
                _listOccupant[roleIndex] = pPawn->getOwner().getHandle();
                break; // 폰 하나는 자리 하나
            }
        }

        // 시작한 쪽(맡지 않은 폰)이 없으면 맡은 자리를 모두 푼다. 사라진 돕는 폰(도중 이탈)의 자리도 풀어 다음 동료가 맡는다
        const bool bStarted = isStartedByOther( GameObjectHandle{} );
        for ( GameObjectHandle& claim : _listClaim )
        {
            // 풀에 돌려준 몸은 지워지지 않고 꺼진다
            const GameObject* pHelper = claim.isValid() ? pManager->resolveGameObject( claim ) : nullptr;
            const bool        bGone   = claim.isValid() && ( pHelper == nullptr || pHelper->isActiveInHierarchy() == false );
            if ( bStarted == false || bGone )
                claim = GameObjectHandle{};
        }

        const bool bAllFilled = getFilledRoleCount() == static_cast<int32>( _listRole.size() );
        _heldSeconds          = bAllFilled ? _heldSeconds + deltaTime : 0.0f;
        if ( bAllFilled && _heldSeconds >= _holdTime.toSecondsFloat32() )
            complete();
    }

    optional<float3> CoopActionComponent::claimRole( const GameObjectHandle& helper )
    {
        // 자리 수가 다르면 아직 한 번도 자리를 보지 않았다
        const bool bNotUpdated = _listOccupant.size() != _listRole.size() || _listClaim.size() != _listRole.size();
        if ( _bCompleted || bNotUpdated )
            return nullopt;
        for ( size_t roleIndex = 0; roleIndex < _listClaim.size(); ++roleIndex )
        {
            if ( _listClaim[roleIndex] == helper )
                return findRolePosition( roleIndex );
        }
        if ( isStartedByOther( helper ) == false )
            return nullopt;
        for ( size_t roleIndex = 0; roleIndex < _listClaim.size(); ++roleIndex )
        {
            if ( _listClaim[roleIndex].isValid() == false && _listOccupant[roleIndex].isValid() == false )
            {
                _listClaim[roleIndex] = helper;
                return findRolePosition( roleIndex );
            }
        }
        return nullopt;
    }

    void CoopActionComponent::releaseRole( const GameObjectHandle& helper )
    {
        for ( GameObjectHandle& claim : _listClaim )
        {
            if ( claim == helper )
                claim = GameObjectHandle{};
        }
    }

    int32 CoopActionComponent::getFilledRoleCount() const
    {
        int32 count = 0;
        for ( const GameObjectHandle& occupant : _listOccupant )
        {
            count += occupant.isValid() ? 1 : 0;
        }
        return count;
    }

    optional<float3> CoopActionComponent::findRolePosition( size_t roleIndex ) const
    {
        const SceneComponent* pRoot = getOwner().getPrimarySceneComponent();
        if ( pRoot == nullptr || roleIndex >= _listRole.size() )
            return nullopt;
        return pRoot->getWorldPosition() + _listRole[roleIndex];
    }

    bool CoopActionComponent::isStartedByOther( const GameObjectHandle& excluded ) const
    {
        for ( const GameObjectHandle& occupant : _listOccupant )
        {
            const bool bOther = occupant.isValid() && occupant != excluded;
            if ( bOther && VectorUtil::contains( _listClaim, occupant ) == false )
                return true;
        }
        return false;
    }

    void CoopActionComponent::complete()
    {
        _bCompleted = true;
        if ( GimmickTriggerComponent* pTrigger = getOwner().getComponent<GimmickTriggerComponent>() )
            pTrigger->setSignal( 1.0f );
        GameObjectManager* const pManager = findMutableManager();
        if ( _rewardEffect.empty() || pManager == nullptr )
            return;
        for ( const GameObjectHandle& occupant : _listOccupant )
        {
            GameObject*             pObject  = pManager->resolveGameObject( occupant );
            AbilitySystemComponent* pAbility = pObject != nullptr ? pObject->getComponent<AbilitySystemComponent>() : nullptr;
            if ( pAbility != nullptr )
                (void)pAbility->applyEffectToSelf( _rewardEffect.key() );
        }
    }

    void CoopActionComponent::serializeState( StateIO& io )
    {
        io.reflected( *this );
        io.end();
    }
} // namespace sw
