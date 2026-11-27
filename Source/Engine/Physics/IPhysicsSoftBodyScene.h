/**
 * @file IPhysicsSoftBodyScene.h
 * @brief 물리 씬의 소프트 바디(천 · 헤어 카드) 쪽 인터페이스입니다. 3D 만 있습니다(차원 트레이트의 `kSupportsSoftBody`).
 * @details 언리얼의 Chaos Cloth, 유니티의 `Cloth` 에 해당한다. 2D 씬은 이 인터페이스를 상속하지 않고 빈 `PhysicsNoSoftBodyScene` 을 상속한다.
 *          핸들 · 스레드 · 단위 규칙은 `IPhysicsScene.h` 머리말과 같다. 정점은 씬 스텝이 함께 푼다(따로 부를 것이 없다).
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Engine/Physics/PhysicsBodyDesc.h"
#include "Engine/Physics/PhysicsBodyType.h"

namespace sw
{
    /** @brief 소프트 바디를 다룹니다. */
    class IPhysicsSoftBodyScene
    {
    public:
        virtual ~IPhysicsSoftBodyScene() = default;

        /**
         * @brief 소프트 바디를 만듭니다. 서술이 틀리면(`PhysicsSoftBodyDesc::validate`) 오류를 남기고 무효 핸들을 반환합니다.
         * @details 검증은 여기 한 곳에서 하고 백엔드는 통과한 서술만 받는다 — 백엔드를 바꿔도 거절 규칙 · 로그 id 가 같다.
         */
        PhysicsSoftBodyHandle createSoftBody( const PhysicsSoftBodyDesc& desc ) { return desc.validate() ? createValidSoftBody( desc ) : PhysicsSoftBodyHandle{}; }
        virtual void          destroySoftBody( PhysicsSoftBodyHandle softBody )       = 0;
        virtual bool          isSoftBodyValid( PhysicsSoftBodyHandle softBody ) const = 0;
        /** @brief 정점의 지금 월드 위치를 만든 순서대로 채웁니다(비우고 채웁니다). 무효 핸들이면 false 입니다. */
        virtual bool getSoftBodyVertices( PhysicsSoftBodyHandle softBody, vector<float3>& outListPosition ) const = 0;
        /**
         * @brief 고정 정점을 새 자세에 둡니다 — 고정 정점 하나하나가 서술자의 로컬 위치를 이 자세로 옮긴 곳에 놓입니다. 나머지 정점은 구속을 따라 끌려옵니다.
         * @details 천을 단 오브젝트가 움직일 때 프레임마다 부른다(유니티 Cloth 가 트랜스폼을 따르는 것과 같다). 자는 바디는 깨운다.
         */
        virtual void setSoftBodyPinnedTransform( PhysicsSoftBodyHandle softBody, const float3& position, const quaternion& rotation ) = 0;
        /**
         * @brief 스킨 구속 정점(`PhysicsSoftBodyDesc::_listSkinnedVertex`)이 따를 뼈 자세를 줍니다. @p listJointWorld 는 뼈마다 월드 행렬이고 `_listInverseBind` 와 같은 순서 · 수입니다.
         * @details 다음 스텝이 정점을 스킨 위치(뼈 가중 합)에서 정점마다의 최대 거리 안으로 끌어당긴다.
         *          @p bHardSkinAll 이면 모든 스킨 정점을 스킨 위치에 바로 둔다(순간이동 · 처음 프레임). 수가 다르면 오류를 남기고 아무것도 하지 않는다. 자는 바디는 깨운다.
         */
        virtual void setSoftBodySkinningPose( PhysicsSoftBodyHandle softBody, const vector<float4x4>& listJointWorld, bool bHardSkinAll ) = 0;
        /**
         * @brief 스텝마다 구속을 푸는 반복 수를 바꿉니다(천 LOD). 1 이상이어야 합니다 — 0 이거나 무효 핸들이면 오류를 남기고 아무것도 하지 않습니다.
         * @details 정점 · 구속은 그대로 두고 다음 스텝부터 반복 수만 바뀐다. 다시 만들지 않으므로 튀지 않는다.
         */
        virtual void setSoftBodyIterationCount( PhysicsSoftBodyHandle softBody, uint32 iterationCount ) = 0;
        /**
         * @brief 한 스텝(@p seconds)의 바람을 면마다 겁니다 — 면에 대한 공기의 상대 속도가 면 법선 쪽으로 미는 힘을 세 정점의 속도에 더합니다. 무효 핸들이면 아무것도 하지 않습니다.
         * @details 힘은 ½ · @p dragDensity · 넓이 · |v·n| · (v·n) · n 이다(언리얼 Chaos Cloth 의 Drag 자리). 한 정점이 한 스텝에 받는 속도 변화는 공기에 대한 상대 속도를 넘지 않는다
         *          (가벼운 천이 바람보다 빨리 튀지 않게). 자는 바디는 깨운다.
         * @param dragDensity 공기 밀도 × 항력 계수(kg/m³)입니다.
         */
        virtual void applySoftBodyWind( PhysicsSoftBodyHandle softBody, const float3& windVelocity, float32 dragDensity, float32 seconds ) = 0;

    private:
        /** @brief `validate` 를 통과한 서술로 소프트 바디를 만듭니다. 백엔드 고유 실패(바디 수 상한 등)만 오류를 남기고 무효 핸들입니다. */
        virtual PhysicsSoftBodyHandle createValidSoftBody( const PhysicsSoftBodyDesc& desc ) = 0;
    };
} // namespace sw

namespace sw
{
    /** @brief 소프트 바디가 없는 차원(2D)의 씬이 `IPhysicsSoftBodyScene` 대신 상속하는 빈 자리입니다. 함수가 없으므로 2D 씬에 부르면 컴파일 오류입니다. */
    struct PhysicsNoSoftBodyScene
    {
    };
} // namespace sw
