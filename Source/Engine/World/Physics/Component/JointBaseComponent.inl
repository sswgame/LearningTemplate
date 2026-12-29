/**
 * @file JointBaseComponent.inl
 * @brief `JointBaseComponent` 의 차원 템플릿 몸체입니다. 3D · 2D 관절 .cpp 만 포함합니다(몸체가 보는 씬 · 오브젝트 헤더를 관절 헤더를 읽는 모든 TU 에 싣지 않는다).
 */
#pragma once
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Physics/Component/JointBaseComponent.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

namespace sw
{
    template <typename TDimension>
    float32 JointBaseComponent::getSceneJointPosition() const
    {
        const ScenePhysicsSubsystem* const      pPhysics = findScenePhysics();
        const typename TDimension::Scene* const pScene   = pPhysics != nullptr ? pPhysics->findScene<TDimension>() : nullptr;
        return pScene != nullptr ? pScene->getJointPosition( _joint ) : 0.0f;
    }

    template <typename TDimension>
    void JointBaseComponent::applyMotor( PhysicsMotorMode mode, float32 target, float32 maxForce )
    {
        _motorMode                                  = mode;
        _motorTarget                                = target;
        _motorMaxForce                              = maxForce;
        const ScenePhysicsSubsystem* const pPhysics = findScenePhysics();
        typename TDimension::Scene* const  pScene   = pPhysics != nullptr ? pPhysics->findScene<TDimension>() : nullptr;
        if ( pScene != nullptr && _joint.isValid() )
            pScene->setJointMotor( _joint, PhysicsJointMotor{ target, maxForce, mode } );
    }

    template <typename TDimension>
    void JointBaseComponent::destroyJoint( ScenePhysicsSubsystem& physics )
    {
        if ( _joint.isValid() )
        {
            typename TDimension::Scene* const pScene = physics.findScene<TDimension>();
            if ( pScene != nullptr )
                pScene->destroyJoint( _joint );
        }
        _joint      = PhysicsJointHandle{};
        _jointBodyA = PhysicsBodyHandle{};
        _jointBodyB = PhysicsBodyHandle{};
    }

    template <typename TBody>
    const TBody* JointBaseComponent::findConnectedBody() const
    {
        if ( _bConnectToWorld )
            return nullptr;
        for ( const GameObject* pObject = getOwner().getParent(); pObject != nullptr; pObject = pObject->getParent() )
        {
            const TBody* pBody = pObject->template getComponent<TBody>();
            if ( pBody != nullptr )
                return pBody;
        }
        return nullptr;
    }

    template <typename TBody>
    const TBody* JointBaseComponent::findPulleyLoadBody( uint32 index ) const
    {
        vector<GameObject*> listChild;
        getOwner().getChildren( listChild );
        uint32 found = 0;
        for ( const GameObject* pChild : listChild )
        {
            const TBody* pBody = pChild->template getComponent<TBody>();
            if ( pBody == nullptr )
                continue;
            if ( found == index )
                return pBody;
            ++found;
        }
        return nullptr;
    }

    template <typename TDimension, typename TBody, typename TMakeDesc>
    void JointBaseComponent::updateJoint( ScenePhysicsSubsystem& physics, TMakeDesc&& makeDesc )
    {
        if ( isSimulated() == false )
        {
            releasePhysics( physics );
            return;
        }
        typename TDimension::Scene* const pScene = physics.getScene<TDimension>();
        if ( pScene == nullptr )
            return;
        if ( consumeRebuild() )
            releasePhysics( physics ); // 지은 바디 핸들도 비워서 아래 바디 비교가 거절 표시를 푼다

        // 도르래의 두 짐은 자식 둘이다(하나면 반대쪽은 월드에 묶인 윈치). 짐이 관절 오브젝트의 부모 · 자신이면 움직이는 부모가 자식 바디를 순간이동시킨다.
        const bool              bPulley = _jointType == PhysicsJointType::Pulley;
        const TBody*            pBodyA  = bPulley ? findPulleyLoadBody<TBody>( 0 ) : getOwner().template getComponent<TBody>();
        const TBody*            pBodyB  = bPulley ? findPulleyLoadBody<TBody>( 1 ) : findConnectedBody<TBody>();
        const PhysicsBodyHandle bodyA   = pBodyA != nullptr ? pBodyA->getBodyHandle() : PhysicsBodyHandle{};
        const PhysicsBodyHandle bodyB   = pBodyB != nullptr ? pBodyB->getBodyHandle() : PhysicsBodyHandle{};
        // 이은 바디가 바뀌었거나(다시 지어짐) 사라졌으면 관절을 다시 짓는다. 관절은 이 컴포넌트와, 이은 바디를 지울 때의 백엔드만 지우고 바디는 그
        // 강체 컴포넌트만 지우며 그때 핸들이 바뀐다 — 핸들 비교가 그 경우를 다 잡으므로 프레임마다 백엔드에 묻지 않고 Debug 에서만 확인한다.
        const bool bBodiesChanged = bodyA != _jointBodyA || bodyB != _jointBodyB;
        SW_ASSERT( _joint.isValid() == false || bBodiesChanged || pScene->isJointValid( _joint ) );
        if ( _joint.isValid() && bBodiesChanged )
            releasePhysics( physics );
        if ( bBodiesChanged )
            _bJointRejected = SW_FALSE;
        // 바디가 있는지는 핸들로 안다 — 강체 컴포넌트가 바디를 놓으면 핸들을 비우므로(바디 단계가 관절 단계보다 먼저 돈다) 백엔드에 묻지 않는다.
        const bool bJointDecided = _joint.isValid() || _bJointRejected == SW_TRUE;
        if ( bJointDecided || bodyA.isValid() == false )
            return;
        if ( pBodyB != nullptr && bodyB.isValid() == false )
            return; // 부모 바디가 아직 없다 — 다음 프레임
        SW_ASSERT( pScene->isBodyValid( bodyA ) && ( pBodyB == nullptr || pScene->isBodyValid( bodyB ) ) );

        float3     position{};
        quaternion rotation{};
        float3     scale{};
        if ( PhysicsComponent::readWorldPose( *this, position, rotation, scale ) == false )
            return; // 배율 0 — 축을 정할 수 없다(`readWorldPose` 가 알렸다). 배율이 돌아오면 만든다
        PhysicsJointDesc<TDimension> desc = makeDesc( position, rotation, pBodyA, pBodyB );
        desc._bodyA                       = bodyA;
        desc._bodyB                       = bodyB;
        desc._motor                       = PhysicsJointMotor{ _motorTarget, _motorMaxForce, _motorMode };
        desc._minLimit                    = _minLimit;
        desc._maxLimit                    = _maxLimit;
        desc._type                        = _jointType;
        desc._bLimitsEnabled              = _bLimitsEnabled;
        desc._bCollideConnectedBodies     = _bCollideConnectedBodies;
        _joint                            = pScene->createJoint( desc );
        _jointBodyA                       = bodyA;
        _jointBodyB                       = bodyB;
        _bJointRejected                   = _joint.isValid() ? SW_FALSE : SW_TRUE; // 거절은 백엔드가 알렸다 — 값을 고칠 때까지 프레임마다 다시 알리지 않는다
    }
} // namespace sw
