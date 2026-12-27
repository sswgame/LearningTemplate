#include "pch.h"

#include "Core/String/StringBuilder.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Runtime/World/Land/LandRegistry.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestStateSamples.h"

SW_TEST_FILE_BEGIN( TestLandRegistry )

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

    /** @brief 상태 칸 전수 테스트의 견본입니다. 초기화 전 땅은 크기를 바꿔 읽어도 다시 쓴 바이트가 같아, 연 땅에 주인 하나와 셀 하나를 둔다. */
    void fillLandRegistrySample( void* pValue )
    {
        LandRegistry& land = *static_cast<LandRegistry*>( pValue );
        land.initialize( 2, 2, 1.0f, AbsolutePosition{ float3{ 0.0f, 0.0f, 0.0f } } );
        const uint16 owner = land.registerOwner( hashed_string( "Test.StateSample.Owner" ) );
        (void)land.claimRect( owner, 0, 0, 0, 0, LandTraversal::Blocking ); // 견본이 서지 않으면 전수 테스트가 바이트 차이로 알린다
    }

    SW_TEST_STATE_SAMPLE( LandRegistry, "LandRegistry", &fillLandRegistrySample );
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

/**
 * @brief [LandRegistryTest] 읽기가 지면 그 사이 등록한 주인 이름도 되돌린다
 * @details 변이: 되돌리지 않으면 거절된 상태 바이트의 이름이 등록에 남아, 새 주인이 받을 번호가 밀린다.
 */
SW_TEST_CASE( LandRegistryTest, FailedReadDropsTheOwnersItRegistered )
{
    LandRegistry land;
    land.initialize( 4, 4, 1.0f, AbsolutePosition{} );
    for ( int32 index = 0; index < LandRegistry::kMaxOwnerCount; ++index )
    {
        SW_REQUIRE_TRUE( land.registerOwner( makeOwnerName( index ) ) != LandRegistry::kNoOwner );
    }
    Archive written;
    land.writeState( written );

    LandRegistry other;
    other.initialize( 4, 4, 1.0f, AbsolutePosition{} );
    SW_REQUIRE_EQUAL( uint16( 1 ), other.registerOwner( hashed_string( "outsider" ) ) );
    Archive reading( written.getData(), written.getSize() );
    SW_EXPECT_FALSE( other.readState( reading ) ); // 상한을 넘는 마지막 이름에서 진다 — 그 앞 이름들은 이미 등록됐다
    SW_EXPECT_EQUAL( uint16( 2 ), other.registerOwner( hashed_string( "next" ) ) );
}

SW_TEST_FILE_END()
