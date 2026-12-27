/**
 * @file StrandHairColliderUtil.h
 * @brief 가닥 머리카락의 몸 충돌체를 모읍니다(언리얼 Groom 이 Physics Asset 을 쓰는 자리). 게임 스레드의 패킷 수집이 부릅니다.
 * @details 그룸의 주인이나 그 부모에 `RagdollComponent` 가 있으면 물리 에셋의 구 · 캡슐 셰이프를 지금 바디 자세로 옮겨 싣는다. 머리에 가까운 것부터 상한까지다.
 *          shortcut: 상자 · 볼록 · 삼각형 메시 셰이프는 밀어내지 않는다. 몸을 그런 셰이프로 만드는 물리 에셋이 생기면 상자 밀어내기를 더한다.
 */
#pragma once
#include "Core/Algorithm/NearestTracker.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Rendering/Visual/Component/StrandHairComponent.h"

namespace sw
{
    class Scene;
    struct PhysicsShapeDesc3D;

    /**
     * @class StrandHairCapsulePicker
     * @brief 몸 캡슐을 하나씩 받아 머리에 겉이 가까운 것부터 상한(`SW_STRAND_HAIR_CAPSULE_CAPACITY`)까지 쥐고 그리기 값에 옮깁니다.
     * @details 바디를 모두 모아 정렬하지 않는다 — 머리카락마다 프레임마다 도는 길이라 고정 칸(`NearestList`)에 바로 끼운다.
     */
    class SW_API StrandHairCapsulePicker
    {
    public:
        explicit StrandHairCapsulePicker( const float3& headCenter )
            : _headCenter{ headCenter }
            , _nearest{}
        {
        }

        /** @brief 후보 @p capsule 하나를 받습니다. 가득 찼으면 머리에서 겉이 가장 먼 것이 빠집니다. */
        void offer( const StrandHairCapsule& capsule );
        /** @brief 쥔 캡슐을 가까운 차례로 @p outData 의 `_arrCapsule` · `_capsuleCount` 에 씁니다. */
        void writeTo( StrandHairDrawData& outData ) const;

    private:
        float3                                                          _headCenter;
        NearestList<StrandHairCapsule, SW_STRAND_HAIR_CAPSULE_CAPACITY> _nearest;
    };

    /**
     * @class StrandHairColliderUtil
     * @brief 가닥 머리카락의 그리기 값과 몸 캡슐을 모으는 도우미입니다.
     */
    class SW_API StrandHairColliderUtil
    {
    public:
        /** @brief 켜진 가닥 머리카락의 그리기 값을 몸 캡슐과 함께 @p outList 에 싣습니다. */
        static void collectDrawData( Scene& scene, vector<StrandHairDrawData>& outList );
        /** @brief 바디 자세에 놓인 셰이프 @p shape 를 월드 캡슐로 바꿉니다. 구 · 캡슐이 아니면 false 입니다. */
        [[nodiscard]] static bool tryMakeCapsule( const PhysicsShapeDesc3D& shape, const float3& bodyPosition, const quaternion& bodyRotation, StrandHairCapsule& outCapsule );
        /** @brief @p point 에서 캡슐 @p capsule 겉까지의 거리(m, 안이면 음수)입니다. 상한을 넘는 몸 캡슐은 머리에서 이 거리가 가까운 것부터 남는다. */
        [[nodiscard]] static float32 computeSurfaceDistance( const float3& point, const StrandHairCapsule& capsule );
    };
} // namespace sw
