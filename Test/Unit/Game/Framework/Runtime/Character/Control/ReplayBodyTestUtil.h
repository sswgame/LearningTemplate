/**
 * @file ReplayBodyTestUtil.h
 * @brief 리플레이 키 테스트가 강체 자리를 기록하고 견주는 도우미입니다(Tests 폴더라 배포에 없다).
 * @details 되돌린 뒤 같은 걸음에서 비트까지 같은 자리인지 본다(결정론). 그래서 허용 오차 없이 성분마다 == 로 견준다.
 */
#pragma once
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

namespace sw::test
{
    struct ReplayBodyTestUtil
    {
        /** @brief @p pObject 의 첫 강체의 월드 자리입니다. 강체가 없으면 (-1e9, -1e9, -1e9) 입니다. */
        static float3 readPosition( const GameObject* pObject )
        {
            const RigidBodyComponent* pBody = pObject != nullptr ? pObject->getComponent<RigidBodyComponent>() : nullptr;
            return pBody != nullptr ? pBody->getWorldPosition() : float3{ -1.0e9f, -1.0e9f, -1.0e9f };
        }

        static bool isSame( const float3& left, const float3& right ) { return left._x == right._x && left._y == right._y && left._z == right._z; }
    };
} // namespace sw::test
