/**
 * @file GimmickTestUtil.h
 * @brief 기믹 회로의 출력을 이름으로 읽습니다(게임은 회로를 묶을 때 `resolveOutput` 으로 푼 번호만 쓴다).
 */
#pragma once
#include "Game/Framework/Runtime/Gameplay/Gimmick/Gimmick.h"

#include "Framework/TestCaseRegistration.h"

namespace sw::test
{
    struct GimmickTestUtil
    {
        /** @brief 노드 @p node 의 출력 @p name 이 켜졌는지입니다. 종류가 선언하지 않은 이름이면 테스트가 진다. */
        static bool isOutputOn( const Gimmick& circuit, int32 node, const hashed_string& name )
        {
            const optional<int32> port = circuit.resolveOutput( node, name );
            SW_EXPECT_TRUE( port.has_value() );
            return port.has_value() && circuit.getOutput( node, *port );
        }
    };
} // namespace sw::test
