/**
 * @file JoltUtil.h
 * @brief 엔진 수학 타입과 Jolt 수학 타입 사이의 변환과, Jolt 참조 객체를 Jolt 할당자로 만드는 도우미입니다(`Physics/Jolt` 안에서만 씁니다).
 * @details 쿼터니언은 두 쪽 모두 (x, y, z, w) 해밀턴 곱이라 성분을 그대로 옮긴다. 행렬은 넘기지 않는다(엔진은 행 벡터, Jolt 는 열 벡터를 쓴다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"

#include "Engine/World/Physics/Collision/CollisionLayers.h"

#include <Jolt/Jolt.h>
#include <Jolt/Math/Quat.h>
#include <Jolt/Math/Vec3.h>
#include <Jolt/Physics/Body/BodyID.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Collision/TransformedShape.h>
#include <Jolt/Physics/PhysicsSystem.h>

namespace sw
{
    /** @brief 변환 도우미입니다. */
    struct JoltUtil
    {
        static JPH::Vec3  toJolt( const float3& value ) { return JPH::Vec3{ value._x, value._y, value._z }; }
        static JPH::Quat  toJolt( const quaternion& value ) { return JPH::Quat{ value._x, value._y, value._z, value._w }.Normalized(); }
        static float3     toEngine( JPH::Vec3Arg value ) { return float3{ value.GetX(), value.GetY(), value.GetZ() }; }
        static quaternion toEngine( JPH::QuatArg value ) { return quaternion{ value.GetX(), value.GetY(), value.GetZ(), value.GetW() }; }

        /**
         * @brief 씬에서 빠질 바디 @p bodyID(강체 · 소프트 바디)에 닿아 자던 바디를 깨웁니다. 빼기 전에 부른다.
         * @details Jolt 는 바디를 뺄 때 이웃을 깨우지 않아 받침을 잃은 바디가 떠 있다(`setBodyTransform` 과 같은 까닭). 쉬는 바디는 받침과 딱 닿아 있어 경계를 투기적 접촉 거리만큼 넓힌다.
         *          PhysX `removeActor` 의 wakeOnLostTouch · Box2D `b2DestroyBody` 자리다.
         */
        static void wakeBodiesTouching( JPH::PhysicsSystem& system, const JPH::BodyID& bodyID )
        {
            JPH::BodyInterface& bodies = system.GetBodyInterface();
            JPH::AABox          bounds = bodies.GetTransformedShape( bodyID ).GetWorldSpaceBounds();
            bounds.ExpandBy( JPH::Vec3::sReplicate( system.GetPhysicsSettings().mSpeculativeContactDistance ) );
            bodies.ActivateBodiesInAABox( bounds, JPH::BroadPhaseLayerFilter{}, JPH::ObjectLayerFilter{} );
        }

        /**
         * @brief Jolt 참조 객체(`RefTarget`, 마지막 참조가 `delete this` 를 한다)를 그 타입의 `operator new` 로 잡은 메모리에 만듭니다.
         * @details Jolt 타입은 `JPH_OVERRIDE_NEW_DELETE` 로 할당을 `JPH::Allocate`(엔진 할당자로 돌려 둔 것)로 보낸다. 같은 짝으로 잡아야
         *          `delete this` 가 맞는 해제를 호출한다. 정렬이 기본보다 크면 정렬 할당 짝을 쓴다(컴파일러가 `delete` 에서 고르는 것과 같은 기준이다).
         */
        template <typename T, typename... Args>
        static T* createObject( Args&&... args )
        {
            void* pMemory = nullptr;
            if constexpr ( alignof( T ) > __STDCPP_DEFAULT_NEW_ALIGNMENT__ )
                pMemory = T::operator new( sizeof( T ), std::align_val_t{ alignof( T ) } );
            else
                pMemory = T::operator new( sizeof( T ) );
            return sw_placement_new( pMemory ) T( std::forward<Args>( args )... );
        }

        /** @brief `createObject` 로 만든, 참조를 세지 않는 객체를 없앱니다(같은 `operator delete` 짝). */
        template <typename T>
        static void destroyObject( T* pObject )
        {
            if ( pObject == nullptr )
                return;
            pObject->~T();
            if constexpr ( alignof( T ) > __STDCPP_DEFAULT_NEW_ALIGNMENT__ )
                T::operator delete( pObject, std::align_val_t{ alignof( T ) } );
            else
                T::operator delete( pObject );
        }
    };

    /** @brief 엔진 레이어와 Jolt 레이어 사이의 변환입니다. */
    struct JoltLayerUtil
    {
        static constexpr JPH::uint kBroadPhaseLayerCount = 2;
        static constexpr JPH::uint kObjectLayerCount     = CollisionLayers::kLayerCount * 2;

        static JPH::ObjectLayer makeObjectLayer( uint8 layer, bool bMoving ) { return static_cast<JPH::ObjectLayer>( layer * 2u + ( bMoving ? 1u : 0u ) ); }
        static uint8            getLayer( JPH::ObjectLayer objectLayer ) { return static_cast<uint8>( objectLayer / 2u ); }
        static bool             isMoving( JPH::ObjectLayer objectLayer ) { return ( objectLayer & 1u ) != 0; }
    };
} // namespace sw
