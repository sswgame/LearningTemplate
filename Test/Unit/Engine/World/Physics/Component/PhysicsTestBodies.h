/**
 * @file PhysicsTestBodies.h
 * @brief 물리 · 게임플레이 테스트가 함께 쓰는 상자 강체 만들기 · 프레임 돌리기 · 접촉 이벤트 세기입니다(Tests 폴더라 배포에 없다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/PhysicsHandle.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/PhysicsBodyType.h"
#include "Engine/World/Physics/Component/RigidBody2DComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

namespace sw::test
{
    struct PhysicsTestBodies
    {
        static constexpr float32 kFrame = 1.0f / 60.0f; ///< `runFrames` 한 프레임(물리 고정 걸음 하나)

        /** @brief 월드를 @p frameCount 프레임(`kFrame` 초씩) 돌립니다. */
        static void runFrames( GameObjectManager& manager, uint32 frameCount )
        {
            for ( uint32 frame = 0; frame < frameCount; ++frame )
            {
                manager.update( GameSeconds{ kFrame } );
            }
        }

        /** @brief @p object 에 반 크기 @p halfExtents 상자 강체를 답니다. 중력 · 트리거는 기본값 그대로다. */
        static RigidBodyComponent* addBox( GameObject& object, const float3& position, const float3& halfExtents, PhysicsBodyType type )
        {
            RigidBodyComponent* pBody = object.addComponent<RigidBodyComponent>();
            if ( pBody == nullptr )
                return nullptr;
            PhysicsShapeDesc3D box;
            box._type        = PhysicsShapeType3D::Box;
            box._halfExtents = halfExtents;
            pBody->setShape( box );
            pBody->setBodyType( type );
            pBody->setLocalPosition( position );
            return pBody;
        }

        /** @brief 이름 @p pName 의 오브젝트를 만들고 상자 강체를 답니다. 만들지 못하면 nullptr 입니다. */
        static RigidBodyComponent* addBox( GameObjectManager& manager, const utf8* pName, const float3& position, const float3& halfExtents, PhysicsBodyType type )
        {
            GameObject* pObject = manager.createGameObject( hashed_string( pName ) );
            return pObject != nullptr ? addBox( *pObject, position, halfExtents, type ) : nullptr;
        }

        /** @brief @p object 에 반 크기 @p halfExtent 정사각형 2D 강체를 답니다. */
        static RigidBody2DComponent* addBox2D( GameObject& object, const float3& localPosition, float32 halfExtent, PhysicsBodyType type, bool bTrigger )
        {
            return addBox2D( object, localPosition, float2{ halfExtent, halfExtent }, type, bTrigger );
        }

        /** @brief @p object 에 반 크기 @p halfExtents 상자 2D 강체를 답니다. 중력은 0 이다(떠 있는 몸 · 트리거). */
        static RigidBody2DComponent* addBox2D( GameObject& object, const float3& localPosition, const float2& halfExtents, PhysicsBodyType type, bool bTrigger )
        {
            RigidBody2DComponent* pBody = object.addComponent<RigidBody2DComponent>();
            if ( pBody == nullptr )
                return nullptr;
            PhysicsShapeDesc2D box;
            box._type        = PhysicsShapeType2D::Box;
            box._halfExtents = halfExtents;
            pBody->setShape( box );
            pBody->setBodyType( type );
            pBody->setGravityFactor( 0.0f );
            pBody->setTrigger( bTrigger );
            pBody->setLocalPosition( localPosition );
            return pBody;
        }

        /** @brief 접촉 이벤트 @p listEvent 가운데 바디 @p body 가 끼고 @p predicate 가 참인 수입니다(2D · 3D 이벤트 모두). */
        template <typename TEvent, typename TPredicate>
        static uint32 countContacts( const vector<TEvent>& listEvent, PhysicsBodyHandle body, TPredicate predicate )
        {
            uint32 count = 0;
            for ( const TEvent& event : listEvent )
            {
                const bool bInvolved = event._bodyA == body || event._bodyB == body;
                count += ( bInvolved && predicate( event ) ) ? 1u : 0u;
            }
            return count;
        }

        /** @brief 접촉 이벤트 @p listEvent 가운데 바디 @p body 가 낀 단계 @p phase 수입니다. */
        template <typename TEvent>
        static uint32 countPhase( const vector<TEvent>& listEvent, PhysicsBodyHandle body, PhysicsContactPhase phase )
        {
            return countContacts( listEvent, body, [phase]( const TEvent& event ) { return event._phase == phase; } );
        }
    };
} // namespace sw::test
