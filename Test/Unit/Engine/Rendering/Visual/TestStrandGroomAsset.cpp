// `.groom` 바이트는 신뢰 경계다 — 왕복하고, 어느 길이로 잘려도 · 개수를 꾸며도 거절하고 쓰던 내용을 남긴다(nogpu).
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Visual/StrandGroomAsset.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestStrandGroomAsset )
using namespace sw;

namespace
{
    /** @struct StrandGroomAssetTestAccess @brief `StrandGroomAsset` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct StrandGroomAssetTestAccess
    {
        static constexpr const utf8* kReadFromBytes = "readFromBytes";

        static bool readFromBytes( StrandGroomAsset& self, const uint8* pData, size_t byteCount, string_view sourceLabel ) { return test::ReflectedMethod<bool( const uint8*, size_t, string_view )>::call( self, kReadFromBytes, pData, byteCount, sourceLabel ); }
    };

    struct StrandGroomAssetTestUtil
    {
        /** @brief 세 점짜리 가닥 둘입니다. */
        static StrandGroomAsset makeGroom()
        {
            StrandGroomAsset groom;
            groom._pointCount = 3;
            for ( uint32 pointIndex = 0; pointIndex < 6; ++pointIndex )
            {
                groom._listPoint.push_back( float3{ static_cast<float32>( pointIndex ), 1.5f, -2.0f } );
            }
            return groom;
        }
    };
} // namespace

SW_TEST_CASE( StrandGroomAssetTest, RoundTripsAndRefusesDamagedBytes )
{
    SW_EXPECT_LOG( "Format.HeadRefused" );
    SW_EXPECT_LOG( "StrandGroomAsset.Malformed" );

    const StrandGroomAsset source = StrandGroomAssetTestUtil::makeGroom();
    vector<uint8>          bytes;
    source.makeBytes( bytes );

    StrandGroomAsset read;
    SW_REQUIRE_TRUE( StrandGroomAssetTestAccess::readFromBytes( read, bytes.data(), bytes.size(), "good" ) );
    SW_EXPECT_EQUAL( 3u, read._pointCount );
    SW_EXPECT_EQUAL( 2u, read.getStrandCount() );
    SW_EXPECT_TRUE( read._listPoint == source._listPoint );

    for ( size_t length = 0; length < bytes.size(); ++length )
    {
        StrandGroomAsset truncated;
        SW_EXPECT_FALSE( StrandGroomAssetTestAccess::readFromBytes( truncated, bytes.data(), length, "truncated" ) );
        SW_EXPECT_TRUE( truncated._listPoint.empty() );
    }

    // 머리 8 바이트 뒤가 점 수, 가닥 수다. 큰 개수는 버퍼를 잡기 전에 거절한다.
    constexpr uint32 kHuge = 0xFFFFFFFFu;
    for ( const size_t countOffset : { size_t{ 8 }, size_t{ 12 } } )
    {
        vector<uint8> crafted = bytes;
        Memory::copy( crafted.data() + countOffset, &kHuge, sizeof( kHuge ) );
        SW_EXPECT_FALSE( StrandGroomAssetTestAccess::readFromBytes( read, crafted.data(), crafted.size(), "crafted" ) );
    }

    vector<uint8> longer = bytes;
    longer.push_back( 0 );
    SW_EXPECT_FALSE( StrandGroomAssetTestAccess::readFromBytes( read, longer.data(), longer.size(), "longer" ) );
    SW_EXPECT_TRUE( read._listPoint == source._listPoint );
}

SW_TEST_CASE( StrandGroomAssetTest, RestPointsCarryRootToTipRatio )
{
    vector<float4> listRest;
    StrandGroomAssetTestUtil::makeGroom().computeRestPoints( listRest );
    SW_REQUIRE_EQUAL( listRest.size(), size_t{ 6 } );
    SW_EXPECT_NEAR( listRest[3]._x, 3.0f, 1e-6f );
    SW_EXPECT_NEAR( listRest[3]._w, 0.0f, 1e-6f );
    SW_EXPECT_NEAR( listRest[4]._w, 0.5f, 1e-6f );
    SW_EXPECT_NEAR( listRest[5]._w, 1.0f, 1e-6f );
}

SW_TEST_FILE_END()
