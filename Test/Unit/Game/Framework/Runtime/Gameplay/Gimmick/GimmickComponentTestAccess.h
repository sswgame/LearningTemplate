/**
 * @file GimmickComponentTestAccess.h
 * @brief 테스트가 `GimmickComponent` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Base/expected.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickComponent.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "GimmickComponentTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct GimmickComponentTestAccess @brief `GimmickComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GimmickComponentTestAccess
    {
        static constexpr const utf8* kCircuitField = "_circuit";
        static constexpr const utf8* kRebuild = "rebuild";

        static optional<int32> findNode( const GimmickComponent& self, const hashed_string& id ) { return test::ReflectedFieldRead::readReference<Gimmick>( self, kCircuitField ).findNode( id ); }
        static bool            rebuild( GimmickComponent& self ) { return test::ReflectedMethod<bool()>::call( self, kRebuild ); }
    };
} // namespace sw
