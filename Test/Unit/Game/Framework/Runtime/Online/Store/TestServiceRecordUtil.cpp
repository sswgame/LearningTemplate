#include "pch.h"

#include "Engine/Data/Serialization/Format/FormatUpgradeStep.h"
#include "Engine/Data/Serialization/Serializer/BinarySerializer.h"

#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Runtime/Online/Store/ServiceRecordUtil.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Online/Store/ServiceRecordTestRecord.h"

SW_TEST_FILE_BEGIN( TestServiceRecordUtil )
using namespace sw;

namespace
{
    /** @struct ServiceRecordUtilTestAccess @brief `ServiceRecordUtil` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ServiceRecordUtilTestAccess
    {
        template <typename T>
        static uint32 getVersion()
        {
            return T::StaticType()->_metadata->getVersion();
        }
    };
} // namespace

// ServiceRecordUtilTest: 레코드 판은 타입(`REFLECT( Version )`)에 있고, 옛 판 영속 레코드는 그 타입의 패치 사슬로 올라 읽힌다(감사 11 — 이관 계층이 없어
// 판을 올리면 옛 레코드 전부가 읽기 실패였다). 새 판 · 단계가 빠진 판은 손상이다.

namespace
{
    struct ServiceRecordUtilTestPatches
    {
        /** @brief 판 0 → 1: 정수 체력을 실수 체력으로 옮긴다. */
        static bool convertShape0( const ServiceRecordTestShape0& oldRecord, ServiceRecordTestRecord& outRecord )
        {
            outRecord._health = static_cast<float32>( oldRecord._hp );
            return true;
        }
    };

    /** @brief 판 @p version 머리를 붙인 옛 모양 레코드 바이트입니다. */
    vector<uint8> makeShape0Bytes( uint32 version, int32 hp )
    {
        ServiceRecordTestShape0 shape;
        shape._hp = hp;
        vector<uint8> bytes;
        if ( BinarySerializer::serialize( &shape, *ServiceRecordTestShape0::StaticType(), bytes, SerializeWriteParams::versioned( version ) ) == false )
            bytes.clear(); // 쓰지 못하면 빈 바이트 — 읽는 단언이 진다
        return bytes;
    }
} // namespace

SW_STATIC_REGISTRATION( FormatUpgradeStep, serviceRecordTest0To1, FormatUpgradeStep::makeTypePatch<&ServiceRecordUtil::upgradeRecordBody<ServiceRecordTestShape0, ServiceRecordTestRecord, &ServiceRecordUtilTestPatches::convertShape0>>( "sw::ServiceRecordTestRecord", 0 ) );

/**
 * @brief [ServiceRecordUtilTest] 판은 레코드 타입의 `REFLECT( Version )` 이고, 쓴 레코드는 그 판으로 다시 읽힌다
 */
SW_TEST_CASE( ServiceRecordUtilTest, VersionComesFromTheRecordType )
{
    SW_EXPECT_EQUAL( uint32{ 1 }, ServiceRecordUtilTestAccess::getVersion<sw::ServiceRecordTestRecord>() );
    SW_EXPECT_EQUAL( uint32{ 0 }, ServiceRecordUtilTestAccess::getVersion<sw::ServiceRecordTestShape0>() ); // 적지 않으면 0

    sw::ServiceRecordTestRecord record;
    record._health = 4.5f;
    sw::SecretBytes bytes;
    SW_REQUIRE_TRUE( sw::ServiceRecordUtil::encode( record, bytes ) );
    sw::ServiceRecordTestRecord restored;
    SW_REQUIRE_TRUE( sw::ServiceRecordUtil::readDurable( "test/current", bytes.reveal(), restored ) );
    SW_EXPECT_NEAR( 4.5f, restored._health, 1.0e-6f );
}

/**
 * @brief [ServiceRecordUtilTest] 첫 판(0) 영속 레코드는 그 타입의 패치 사슬로 올라 읽히고, 새 판(2)은 손상으로 거절하며 받을 레코드는 그대로다
 */
SW_TEST_CASE( ServiceRecordUtilTest, OldVersionIsPatchedNewerIsRefused )
{
    sw::ServiceRecordTestRecord upgraded;
    SW_REQUIRE_TRUE( sw::ServiceRecordUtil::readDurable( "test/old", makeShape0Bytes( 0, 7 ), upgraded ) );
    SW_EXPECT_NEAR( 7.0f, upgraded._health, 1.0e-6f );

    sw::ServiceRecordTestRecord untouched;
    untouched._health = 2.0f;
    SW_EXPECT_LOG( "FormatUpgrade.NewerThanSupported" );
    SW_EXPECT_LOG( "ServiceRecordUtil.DurableRecordVersionBytes" );
    SW_EXPECT_FALSE( sw::ServiceRecordUtil::readDurable( "test/newer", makeShape0Bytes( 2, 9 ), untouched ) );
    SW_EXPECT_NEAR( 2.0f, untouched._health, 1.0e-6f );
}

/**
 * @brief [ServiceRecordUtilTest] 영속 레코드 읽기는 읽기 검사(`REFLECT( ReadValidate )`)를 부른다 — 검사를 어긴 바이트는 손상으로 거절하고 받을 레코드는 그대로다(바른 값은 읽힌다). 쓰기도 같은 검사로 거절한다
 */
SW_TEST_CASE( ServiceRecordUtilTest, ReadValidateRefusesDurableBytes )
{
    sw::ServiceRecordTestChecked even;
    even._count = 4;
    sw::SecretBytes evenBytes;
    SW_REQUIRE_TRUE( sw::ServiceRecordUtil::encode( even, evenBytes ) );
    sw::ServiceRecordTestChecked restored;
    SW_REQUIRE_TRUE( sw::ServiceRecordUtil::readDurable( "test/even", evenBytes.reveal(), restored ) );
    SW_EXPECT_EQUAL( 4, restored._count );

    // 쓰기도 같은 검사로 거절한다 — 틀린 바이트는 이진 직렬화기로 바로 만든다
    sw::ServiceRecordTestChecked odd;
    odd._count = 3;
    sw::SecretBytes oddEncoded;
    SW_EXPECT_LOG( "ServiceRecordUtil.RecordVersionNotWritten" );
    SW_EXPECT_FALSE( sw::ServiceRecordUtil::encode( odd, oddEncoded ) );
    SW_EXPECT_TRUE( oddEncoded.empty() );
    sw::vector<uint8> oddBytes;
    SW_REQUIRE_TRUE( sw::BinarySerializer::serialize( &odd, *sw::ServiceRecordTestChecked::StaticType(), oddBytes, sw::SerializeWriteParams::versioned( ServiceRecordUtilTestAccess::getVersion<sw::ServiceRecordTestChecked>() ).withUnknown( odd._unknownProperties._listValue ) ) );
    SW_EXPECT_LOG( "Validation.Issue" ); // 읽기 검사가 적은 까닭
    SW_EXPECT_LOG( "ServiceRecordUtil.DurableRecordVersionBytes" );
    SW_EXPECT_FALSE( sw::ServiceRecordUtil::readDurable( "test/odd", oddBytes, restored ) );
    SW_EXPECT_EQUAL( 4, restored._count );
}

/**
 * @brief [ServiceRecordUtilTest] 비밀 쓰기(`BinarySerializer::serializeSecret`)는 상한을 넘는 객체를 거절하고 받을 바이트를 비워 둔다. 상한 안이면 일반 쓰기와 같은 바이트다
 */
SW_TEST_CASE( ServiceRecordUtilTest, SecretWriteRefusesObjectOverLimit )
{
    sw::ServiceRecordTestRecord record;
    record._health = 3.0f;
    sw::vector<uint8> plain;
    SW_REQUIRE_TRUE( sw::BinarySerializer::serialize( &record, *sw::ServiceRecordTestRecord::StaticType(), plain ) );
    sw::SecretBytes fitted;
    SW_REQUIRE_TRUE( sw::BinarySerializer::serializeSecret( &record, *sw::ServiceRecordTestRecord::StaticType(), plain.size(), fitted ) );
    SW_EXPECT_TRUE( fitted.reveal() == plain );

    sw::SecretBytes refused;
    SW_EXPECT_LOG( "BinarySerializer.SecretObjectOverLimit" );
    SW_EXPECT_FALSE( sw::BinarySerializer::serializeSecret( &record, *sw::ServiceRecordTestRecord::StaticType(), plain.size() - 1, refused ) );
    SW_EXPECT_TRUE( refused.empty() );
}

SW_TEST_FILE_END()
