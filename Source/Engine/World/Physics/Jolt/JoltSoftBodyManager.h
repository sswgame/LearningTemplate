/**
 * @file JoltSoftBodyManager.h
 * @brief Jolt 씬의 소프트 바디(천 · 헤어 카드) 묶음입니다. `SoftBodySharedSettings` 에 정점 · 면을 넣고 늘어남 · 비틀림 · 굽힘 구속을 만듭니다.
 * @details 정점은 씬 스텝(`PhysicsSystem::Update`)이 강체와 함께 푼다. 고정 정점은 역질량 0 이라 구속이 움직이지 않고, `setPinnedTransform`
 *          이 위치를 직접 쓴다(Jolt 의 키네마틱 정점 방식). 몸 자리는 만든 때 그대로 둔다(`mUpdatePosition` 끔) — 정점이 질량 중심 기준이라
 *          몸이 정점을 따라 옮겨 다니면 고정 정점의 로컬 위치를 매번 다시 맞춰야 한다. 천이 멀리 가지 않는 쓰임(옷 · 깃발 · 커튼)이라 넓은 단계 상자가
 *          커지는 값은 작다. 소프트 바디는 접촉 이벤트 · 질의 결과의 바디 표에 들지 않는다(강체 이벤트를 내지 않는다).
 *          굽힘 구속은 거리형(`EBendType::Distance`, 공유 변 맞은편 두 정점 사이 거리)이다. 이면각형(`Dihedral`)은 쓰지 않는다 — 두 삼각형이 180° 로
 *          접혀 법선이 반대가 되면 각도 부호(`(n2 × n1) · e`)가 반올림 잡음으로 정해져 보정이 반복마다 뒤집히고, 바닥에 떨어져 접히는 천이
 *          수만 m 로 발산했다(Windows 에서 떨어뜨리는 자세 24 가지 중 4 가지, 리눅스 CI 는 기본 자세에서). 거리형은 접혀도 특이점이 없다.
 *          Jolt 헤더를 include 하므로 `Physics/Jolt` 밖에서는 보지 않는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/SlotHandleTable.h"
#include "Core/Container/vector.h"

#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/PhysicsBodyDesc.h"

#include <Jolt/Jolt.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyID.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/SoftBody/SoftBodySharedSettings.h>

namespace sw
{
    class IPhysicsDebugRenderer;

    /**
     * @class JoltSoftBodyManager
     * @brief 한 Jolt 씬의 소프트 바디들입니다. 파일 머리말 참고. 게임 스레드에서만 쓴다.
     */
    class JoltSoftBodyManager
    {
    public:
        JoltSoftBodyManager( JPH::PhysicsSystem& system, JPH::TempAllocator& tempAllocator )
            : _system{ system }
            , _tempAllocator{ tempAllocator }
        {
        }
        ~JoltSoftBodyManager() { clear(); }
        JoltSoftBodyManager( const JoltSoftBodyManager& )            = delete;
        JoltSoftBodyManager& operator=( const JoltSoftBodyManager& ) = delete;

        /**
         * @brief `PhysicsSoftBodyDesc::validate` 를 통과한 서술로 소프트 바디를 만들어 시스템에 넣습니다. 바디 수 상한에 닿으면 오류를 남기고 무효 핸들입니다.
         * @param objectLayer 서술의 엔진 레이어를 씬이 옮긴 Jolt 오브젝트 레이어입니다.
         */
        [[nodiscard]] PhysicsSoftBodyHandle create( const PhysicsSoftBodyDesc& desc, JPH::ObjectLayer objectLayer );
        void                                destroy( PhysicsSoftBodyHandle softBody );
        bool                                isValid( PhysicsSoftBodyHandle softBody ) const;
        bool                                tryGetVertices( PhysicsSoftBodyHandle softBody, vector<float3>& outListPosition ) const;
        void                                setPinnedTransform( PhysicsSoftBodyHandle softBody, const float3& position, const quaternion& rotation );
        void                                setSkinningPose( PhysicsSoftBodyHandle softBody, const vector<float4x4>& listJointWorld, bool bHardSkinAll );
        void                                setIterationCount( PhysicsSoftBodyHandle softBody, uint32 iterationCount );
        void                                setGravityFactor( PhysicsSoftBodyHandle softBody, float32 factor );
        void                                applyWind( PhysicsSoftBodyHandle softBody, const float3& windVelocity, float32 dragDensity, float32 seconds );
        /** @brief 소프트 바디마다 늘어남 구속을 선으로 냅니다(씬의 `drawDebug`). */
        void drawDebug( IPhysicsDebugRenderer& renderer ) const;
        /** @brief 모든 소프트 바디를 시스템에서 빼고 지웁니다(씬이 바디를 지우기 전에 부른다). */
        void clear();
        /** @brief 천을 모두 @p delta 만큼 옮깁니다(`IPhysicsScene::applyWorldOffset`). 정점은 질량 중심 기준이라 함께 옮는다. */
        void applyWorldOffset( const JPH::Vec3& delta );
        /** @brief 모든 소프트 바디의 정점 수 합입니다(자는 것 포함 — 씬이 한 스레드로 스텝할지 고른다). */
        uint32 getVertexCount() const { return _vertexCount; }
        /** @brief 소프트 바디마다 @p visitor( 사용자 값, Jolt 번호 ) 를 부릅니다. 차례는 정해져 있지 않다(리플레이 키가 사용자 값 · 차례로 정렬한다). */
        template <typename TVisitor>
        void forEachBody( TVisitor&& visitor ) const
        {
            _softBodies.forEachHandle( [&visitor]( SlotHandle /*slot*/, const Record& record )
            { visitor( record._userData, record._bodyID ); } );
        }

    private:
        /**
         * @brief 소프트 바디 하나입니다.
         * @details Jolt 는 정점을 질량 중심 기준으로 든다. 몸 자리를 고정해(`mUpdatePosition` 끔) 질량 중심 변환이 만든 때 그대로이고, 고정 정점은
         *          그 변환의 역으로 로컬 위치를 만든다.
         */
        struct Record
        {
            JPH::BodyID    _bodyID{};
            uint64         _userData{ 0 };       ///< `PhysicsSoftBodyDesc::_userData`
            vector<uint32> _listPinnedVertex;    ///< 고정 정점 인덱스(서술자 순서)
            vector<float3> _listPinnedRestLocal; ///< 고정 정점의 서술자 로컬 위치(`_listPinnedVertex` 와 같은 순서)
            uint32         _jointCount{ 0 };     ///< 스킨 구속이 기대하는 뼈 수(`_listInverseBind` 의 수 — 0 이면 스킨 구속이 없다)
            uint32         _vertexCount{ 0 };    ///< 정점 수(`_vertexCount` 합에서 뺄 몫)
        };

        /** @brief 살아 있는 바디가 나눠 쓰는 공유 설정 한 벌과 그것을 지은 값입니다. */
        struct SharedSettingsEntry
        {
            PhysicsSoftBodySharedDesc             _desc;
            JPH::Ref<JPH::SoftBodySharedSettings> _pSettings;
        };

        /** @brief @p desc 와 비트가 같은 값으로 지은 공유 설정입니다. 없으면 빈 참조입니다. */
        JPH::Ref<JPH::SoftBodySharedSettings> findSharedSettings( const PhysicsSoftBodySharedDesc& desc ) const;
        /** @brief 소프트 바디를 시스템에서 빼고 지웁니다. */
        void remove( const Record& record );

    private:
        JPH::PhysicsSystem&         _system;
        JPH::TempAllocator&         _tempAllocator;
        SlotHandleTable<Record>     _softBodies;
        vector<SharedSettingsEntry> _listSharedSettings; ///< 값이 다른 것마다 하나. 쓰는 바디가 없으면 `destroy` 가 뺀다
        vector<float3>              _listWindForce;      ///< `applyWind` 가 정점마다 모으는 힘(몸 로컬 — 할당을 재사용한다)
        vector<JPH::Mat44>          _listJointScratch;   ///< `setSkinningPose` 가 뼈마다 모으는 질량 중심 기준 행렬(할당을 재사용한다)
        uint32                      _vertexCount{ 0 };   ///< 모든 소프트 바디의 정점 수 합
    };
} // namespace sw
