/**
 * @file RunBuildTestAccess.h
 * @brief 테스트가 `RunBuild` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Gameplay/Progression/RunUpgradeCatalog.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "RunBuildTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct RunBuildTestAccess @brief `RunBuild` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RunBuildTestAccess
    {
        static constexpr const utf8* kGetCurseRooms = "getCurseRooms";
        static constexpr const utf8* kCountTag = "countTag";

        static int32 getCurseRooms( const RunBuild& self, const hashed_string& id ) { return test::ReflectedMethod<int32( const hashed_string& )>::call( self, kGetCurseRooms, id ); }
        static int32 countTag( const RunBuild& self, const RunUpgradeCatalog& catalog, const hashed_string& tag ) { return test::ReflectedMethod<int32( const RunUpgradeCatalog&, const hashed_string& )>::call( self, kCountTag, catalog, tag ); }
    };
} // namespace sw
