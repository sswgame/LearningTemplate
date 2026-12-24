/**
 * @file StrandHairColliderUtil.h
 * @brief 가닥 머리카락의 몸 충돌체를 모읍니다(언리얼 Groom 이 Physics Asset 을 쓰는 자리). 게임 스레드의 패킷 수집이 부릅니다.
 * @details 그룸의 주인이나 그 부모에 `RagdollComponent` 가 있으면 물리 에셋의 구 · 캡슐 셰이프를 지금 바디 자세로 옮겨 싣는다. 머리에 가까운 것부터 상한까지다.
 *          shortcut: 상자 · 볼록 · 삼각형 메시 셰이프는 밀어내지 않는다. 몸을 그런 셰이프로 만드는 물리 에셋이 생기면 상자 밀어내기를 더한다.
 */
#pragma once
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
        /** @brief @p headCenter 에 겉이 가까운 차례로 상한까지 @p outData 의 캡슐에 담습니다. @p listCapsule 의 차례가 바뀝니다. */
        static void assignNearest( const float3& headCenter, vector<StrandHairCapsule>& listCapsule, StrandHairDrawData& outData );
    };
} // namespace sw
