#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/WinchComponent.h"

#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Component/JointComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        /** @brief 윈치가 푼 길이를 모든 게임의 상태 스냅샷에 싣는다. */
        const StatefulComponentAutoRegister<WinchComponent> s_winchComponentStateRegistration{ "WinchComponent" };
    } // namespace

    WinchComponent::WinchComponent( GameObject& owner )
        : Component{ owner }
        , _pendingSeconds{ 0.0f }
    {
    }

    void WinchComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        // 물리 씬 · 계층 쓰기는 게임 스레드의 틱 뒤에 한다.
        _pendingSeconds += context.getDeltaTime().count();
        context.deferPostTickOnComponent( *this, []( WinchComponent& winch, GameObjectManager& )
        {
            const InputSubsystem* const pInput = game::findSubsystem<InputSubsystem>();
            const bool                  bBound = pInput != nullptr && winch._hookAction.empty() == false;
            if ( bBound && pInput->getInputMap().wasActionTriggered( winch._hookAction ) )
                (void)winch.toggleHook();

            const float32 seconds  = winch._pendingSeconds;
            winch._pendingSeconds  = 0.0f;
            const float32 length   = MathUtil::clamp( winch.getRopeLength() + winch._reelSpeed * seconds, winch._minLength, winch._maxLength );
            winch._paidOut         = length - winch._startLength;
            JointComponent* pJoint = winch.getOwner().getComponent<JointComponent>();
            if ( pJoint != nullptr )
                pJoint->setRopeLength( length );
        } );
    }

    bool WinchComponent::toggleHook()
    {
        if ( releaseHook() )
            return true;
        const GameObjectManager* pManager = getOwner().getManager();
        return pManager != nullptr && throwHook( *pManager );
    }

    bool WinchComponent::releaseHook()
    {
        if ( _hookedObjectID == 0 )
            return false;
        vector<GameObject*> listChild;
        getOwner().getChildren( listChild );
        for ( GameObject* pChild : listChild )
        {
            if ( pChild->getObjectID() == _hookedObjectID )
                pChild->detachFromParent( AttachRule::KeepWorld );
        }
        _hookedObjectID = 0;
        return true; // 걸린 물건이 그새 사라졌어도 갈고리는 비운다
    }

    bool WinchComponent::throwHook( const GameObjectManager& manager )
    {
        const JointComponent* pJoint = getOwner().getComponent<JointComponent>();
        float3                hookPoint{};
        const bool            bFreeRope = pJoint != nullptr && pJoint->findPulleyLoad( 0 ) == nullptr;
        if ( bFreeRope == false || pJoint->tryComputePulleyWheelPoint( 0, hookPoint ) == false )
            return false;

        GameObject* pTarget  = nullptr;
        float32     distance = MathUtil::min( _hookRange, _maxLength );
        for ( RigidBodyComponent* pBody : manager.getComponentRegistry().getAll<RigidBodyComponent>() )
        {
            GameObject& object = pBody->getOwner();
            const bool  bLoose = pBody->getBodyType() == PhysicsBodyType::Dynamic && object.getParent() == nullptr && &object != &getOwner();
            if ( bLoose == false )
                continue;
            const float32 candidate = float3::getDistance( pBody->getWorldPosition(), hookPoint );
            if ( candidate > distance )
                continue;
            pTarget  = &object;
            distance = candidate;
        }
        if ( pTarget == nullptr || pTarget->attachToParent( &getOwner(), AttachRule::KeepWorld ) == false )
            return false;
        // 로프 길이를 지금 거리에서 시작해야 걸자마자 튀지 않는다.
        _paidOut        = MathUtil::clamp( distance, _minLength, _maxLength ) - _startLength;
        _hookedObjectID = pTarget->getObjectID();
        return true;
    }

    void WinchComponent::serializeState( StateIO& io )
    {
        io.reflected( *this );
        io.objectID( _hookedObjectID );
    }
} // namespace sw
