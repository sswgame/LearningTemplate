#include "pch.h"

#include "Core/String/StringBuilder.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Serialization/Serializer/Archive.h"

#include "Game/Framework/Runtime/World/Land/LandRegistry.h"

#include "Framework/TestCaseRegistration.h"

// LandRegistryTest — 땅 주인 등록의 상한과 그 상한을 넘는 상태 바이트 거절. nogpu.

using namespace sw;

namespace
{
    hashed_string makeOwnerName( int32 index )
    {
        StringBuilder<constant::buffer::kMax64> name;
        name.appendFormat( "kit%#", index );
        return hashed_string( name.c_str() );
    }
} // namespace

/**
 * @brief [LandRegistryTest] 주인은 `kMaxOwnerCount` 명까지 등록되고, 그보다 많은 이름이 든 상태 바이트는 거절한다
 * @details 결함: 상한이 없어 65536 번째 주인이 번호 0(`kNoOwner`)으로, 그 뒤는 앞 번호로 돌아 남의 칸을 쥐었고, 이름 찾기가 개수의 제곱으로 불었다.
 *          변이: `registerOwner` 의 상한 검사를 지우면 마지막 등록이 번호를 받고 읽기가 통과한다.
 */
SW_TEST_CASE( LandRegistryTest, OwnerCountIsCapped )
{
    LandRegistry land;
    land.initialize( 4, 4, 1.0f, AbsolutePosition{} );
    for ( int32 index = 0; index < LandRegistry::kMaxOwnerCount; ++index )
    {
        SW_REQUIRE_TRUE( land.registerOwner( makeOwnerName( index ) ) != LandRegistry::kNoOwner );
    }
    SW_EXPECT_EQUAL( LandRegistry::kNoOwner, land.registerOwner( makeOwnerName( LandRegistry::kMaxOwnerCount ) ) );
    SW_EXPECT_TRUE( land.registerOwner( makeOwnerName( 0 ) ) != LandRegistry::kNoOwner ); // 있는 이름은 그대로 번호를 받는다

    // 가득 찬 땅의 상태를 이미 다른 주인 하나가 든 땅에 읽으면 상한을 넘어 거절한다
    Archive written;
    land.writeState( written );
    LandRegistry other;
    other.initialize( 4, 4, 1.0f, AbsolutePosition{} );
    SW_REQUIRE_TRUE( other.registerOwner( hashed_string( "outsider" ) ) != LandRegistry::kNoOwner );
    Archive reading( written.getData(), written.getSize() );
    SW_EXPECT_FALSE( other.readState( reading ) );
}
