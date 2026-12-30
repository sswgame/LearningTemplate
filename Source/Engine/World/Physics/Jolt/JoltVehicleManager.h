/**
 * @file JoltVehicleManager.h
 * @brief Jolt 씬의 바퀴 차 묶음입니다. `VehicleConstraint` 와 `WheeledVehicleController`(엔진, 자동 변속, 디퍼렌셜), 원기둥 쓸기 바퀴 충돌을 씁니다.
 * @details 차는 구속이면서 스텝 리스너다(바퀴 충돌과 서스펜션은 스텝 앞에서 푼다). 만들 때 둘 다 넣고 지울 때 둘 다 뺀다. 씬이 차체 바디를 검증해 넘기고,
 *          차체를 지우면 그 차도 지운다(`destroyAttachedTo`). 같은 입력과 같은 스텝이면 같은 결과가 나온다(같은 실행 안에서의 Jolt 결정성).
 *          Jolt 헤더를 include 하므로 `Physics/Jolt` 밖에서는 보지 않는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/SlotHandleTable.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Math/Math.h"

#include "Engine/World/Physics/IPhysicsScene.h"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/BodyID.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Vehicle/VehicleCollisionTester.h>
#include <Jolt/Physics/Vehicle/VehicleConstraint.h>

namespace sw
{
    /** @brief 바디 핸들(`PhysicsBodyHandle::packed`) → 면 속도 표입니다(씬의 것). 스텝 사이에만 쓰이고 스텝 중에는 잡 스레드가 읽기만 합니다. */
    using JoltSurfaceVelocityMap = unordered_map<uint64, float3>;

    /**
     * @class JoltVehicleManager
     * @brief 한 Jolt 씬의 바퀴 차들입니다. 파일 머리말 참고. 게임 스레드에서만 쓴다.
     */
    class JoltVehicleManager
    {
    public:
        /** @param mapSurfaceVelocity 씬의 면 속도 표(컨베이어)입니다. 차의 제어기가 스텝 중에 읽습니다. */
        JoltVehicleManager( JPH::PhysicsSystem& system, const JoltSurfaceVelocityMap& mapSurfaceVelocity )
            : _system{ system }
            , _mapSurfaceVelocity{ mapSurfaceVelocity }
        {
        }
        ~JoltVehicleManager() { clear(); }
        JoltVehicleManager( const JoltVehicleManager& )            = delete;
        JoltVehicleManager& operator=( const JoltVehicleManager& ) = delete;

        /**
         * @brief 차를 만듭니다. 차체는 씬이 검증한 동적 바디이고, 서술은 `PhysicsWheeledVehicleDesc::validate` 를 통과한 것입니다.
         * @param testerLayer 바퀴 충돌이 쓰는 차체의 오브젝트 레이어입니다.
         * @return 서술이 틀렸거나(바퀴 · 구동 차축) 차체를 잠그지 못하면 오류를 남기고 무효 핸들입니다.
         */
        [[nodiscard]] PhysicsVehicleHandle create( PhysicsBodyHandle chassis, const JPH::BodyID& chassisBodyID, JPH::ObjectLayer testerLayer, const PhysicsWheeledVehicleDesc& desc );
        /** @brief 차를 지웁니다. @return 지운 차의 차체입니다(씬이 깨운다). 없는 차면 무효 핸들입니다. */
        PhysicsBodyHandle destroy( PhysicsVehicleHandle vehicle );
        bool              isValid( PhysicsVehicleHandle vehicle ) const;
        /** @brief 운전 입력을 넣습니다. @return 입력이 있어 깨워야 할 차체입니다(자는 바디에는 구속이 돌지 않는다). 없으면 무효 핸들입니다. */
        PhysicsBodyHandle setInput( PhysicsVehicleHandle vehicle, float32 forward, float32 right, float32 brake, float32 handBrake );
        bool              tryGetState( PhysicsVehicleHandle vehicle, PhysicsVehicleState& outState ) const;
        /** @brief 차가 하나도 없는지입니다(바디 파괴가 차 표를 훑을지 정한다). */
        bool empty() const { return _vehicles.empty(); }
        /** @brief 차체(`PhysicsBodyHandle::packed`)가 @p uniqueBody 에 든 차를 지웁니다(바디를 지우기 전에 씬이 부른다). */
        void destroyAttachedTo( const unordered_set<uint64>& uniqueBody );
        /** @brief 차체가 @p body 인 차가 있는지입니다(구속이 그 바디를 붙들고 있어 다시 지을 수 없다). */
        bool isAttachedTo( PhysicsBodyHandle body ) const
        {
            bool bAttached = false;
            _vehicles.forEachHandle( [&bAttached, body]( SlotHandle /*handle*/, const Record& record )
            { bAttached = bAttached || record._chassis == body; } );
            return bAttached;
        }
        /** @brief 차마다 @p function( 차체, 구속 ) 을 핸들 차례로 부릅니다(씬의 시뮬레이션 상태 뜨기 · 되돌리기). */
        template <typename TFunction>
        void forEachConstraint( TFunction&& function ) const
        {
            _vehicles.forEachHandle( [&function]( SlotHandle /*handle*/, const Record& record )
            { function( record._chassis, record._pConstraint.GetPtr() ); } );
        }
        /** @brief 모든 차를 시스템에서 빼고 지웁니다(씬이 바디를 지우기 전에 부른다). */
        void clear();

    private:
        /** @brief 바퀴 차 하나입니다. 구속(스텝 리스너이기도 합니다)과 바퀴 충돌 테스터, 차체를 담습니다. */
        struct Record
        {
            JPH::Ref<JPH::VehicleConstraint>      _pConstraint;
            JPH::Ref<JPH::VehicleCollisionTester> _pTester;
            PhysicsBodyHandle                     _chassis{};
            JPH::BodyID                           _chassisBodyID{};
        };

        /** @brief 구속을 시스템에서 제거합니다(구속과 스텝 리스너 모두). */
        void remove( Record& record );

    private:
        JPH::PhysicsSystem&           _system;
        const JoltSurfaceVelocityMap& _mapSurfaceVelocity;
        SlotHandleTable<Record>       _vehicles;
    };
} // namespace sw
