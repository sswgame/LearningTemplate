// FormatUpgrade — 판 올림 사슬: 한 판씩 순서대로 올리기, 빠진 단계 · 새 판 · 실패한 단계는 오류, 바이트 형식의 머리(nogpu).
#include "pch.h"

#include "Core/Registry/RegistrationList.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Format/FormatUpgradeStep.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestFormatUpgradeStep )
using namespace sw;

namespace
{
    /** @struct FormatUpgradePayloadTestAccess @brief `FormatUpgradeStep::Payload` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct FormatUpgradePayloadTestAccess
    {
        static constexpr const utf8* kDomainField = "_domain";
        static constexpr const utf8* kRootField = "_root";

        static XMLNode& getRoot( FormatUpgradeStep::Payload& self )
        {
            SW_ASSERT( test::ReflectedFieldRead::edit<FormatUpgradeDomain>( self, kDomainField ) == FormatUpgradeDomain::AssetXML && "only an AssetXML step reads the root" );
            return test::ReflectedFieldRead::edit<XMLNode>( self, kRootField );
        }
    };

    struct FormatUpgradeTestSteps
    {
        static constexpr const utf8* kType = "FormatUpgradeTestType";

        /** @brief v0 → v1: 옛 칸(`speed`)의 값을 새 칸(`walkSpeed`)으로 옮겨 적는다. 옛 칸이 없으면 고칠 수 없다. */
        static bool renameSpeed( FormatUpgradeStep::Payload& payload )
        {
            const utf8* pSpeed = FormatUpgradePayloadTestAccess::getRoot( payload ).findAttribute( "speed" );
            if ( pSpeed == nullptr )
                return false;
            const string value{ pSpeed };
            FormatUpgradePayloadTestAccess::getRoot( payload ).setAttribute( "walkSpeed", value.c_str() );
            return true;
        }

        /** @brief v1 → v2: 새 필수 칸을 데이터로 채운다. */
        static bool addRunSpeed( FormatUpgradeStep::Payload& payload )
        {
            FormatUpgradePayloadTestAccess::getRoot( payload ).setAttribute( "runSpeed", "6" );
            return true;
        }

        /** @brief 바이트 본문 단계: 앞의 값 하나를 읽어 두 칸으로 쓴다(본문이 늘고 읽지 않은 꼬리가 밀린다). */
        static bool splitValue( Archive& inOldBody, Archive& outNewBody )
        {
            uint32 value{ 0 };
            inOldBody >> value;
            outNewBody << value + 1 << value;
            return true;
        }
    };
} // namespace

SW_STATIC_REGISTRATION( FormatUpgradeStep, formatUpgradeTest0, FormatUpgradeStep::makeAssetXML( FormatUpgradeTestSteps::kType, 0, &FormatUpgradeTestSteps::renameSpeed ) );
SW_STATIC_REGISTRATION( FormatUpgradeStep, formatUpgradeTest1, FormatUpgradeStep::makeAssetXML( FormatUpgradeTestSteps::kType, 1, &FormatUpgradeTestSteps::addRunSpeed ) );

/**
 * @brief [FormatUpgradeTest] 옛 판을 현재 판까지 한 판씩 순서대로 올린다 — 같은 판은 그대로다
 */
SW_TEST_CASE( FormatUpgradeTest, RaisesOneVersionAtATime )
{
    sw::XMLDocument doc;
    SW_REQUIRE_TRUE( doc.parse( "<Walker speed=\"3\"/>" ) );
    sw::FormatUpgradeStep::Payload payload = sw::FormatUpgradeStep::Payload::forAssetXML( doc.getRoot( "Walker" ) );
    SW_REQUIRE_TRUE( sw::FormatUpgradeStep::upgrade( "FormatUpgradeTestType", 0, 2, payload ) );
    SW_EXPECT_EQUAL( sw::string( "3" ), sw::string( FormatUpgradePayloadTestAccess::getRoot( payload ).findAttribute( "walkSpeed" ) ) );
    SW_EXPECT_EQUAL( sw::string( "6" ), sw::string( FormatUpgradePayloadTestAccess::getRoot( payload ).findAttribute( "runSpeed" ) ) );
    SW_EXPECT_TRUE( sw::FormatUpgradeStep::upgrade( "FormatUpgradeTestType", 2, 2, payload ) );
}

/**
 * @brief [FormatUpgradeTest] 빠진 단계 · 새 판 · 실패한 단계는 오류다(그대로 읽는 폴백은 없다)
 */
SW_TEST_CASE( FormatUpgradeTest, MissingNewerAndFailingStepsAreErrors )
{
    sw::XMLDocument doc;
    SW_REQUIRE_TRUE( doc.parse( "<Walker/>" ) );
    sw::FormatUpgradeStep::Payload payload = sw::FormatUpgradeStep::Payload::forAssetXML( doc.getRoot( "Walker" ) );
    SW_EXPECT_LOG( "FormatUpgrade.StepMissing" );
    SW_EXPECT_FALSE( sw::FormatUpgradeStep::upgrade( "FormatUpgradeTestType", 2, 3, payload ) );
    SW_EXPECT_LOG( "FormatUpgrade.NewerThanSupported" );
    SW_EXPECT_FALSE( sw::FormatUpgradeStep::upgrade( "FormatUpgradeTestType", 3, 2, payload ) );
    SW_EXPECT_LOG( "FormatUpgrade.StepFailed" );
    SW_EXPECT_FALSE( sw::FormatUpgradeStep::upgrade( "FormatUpgradeTestType", 0, 1, payload ) ); // `speed` 가 없다
}

/**
 * @brief [FormatUpgradeTest] 자리는 데이터가 정한다. 같은 종류 이름의 XML 단계가 있어도 바이트 본문에는 부르지 않고 빠진 단계로 진다
 * @details 자리를 따로 받으면 바이트 본문에 XML 단계를 불러 빈 루트 · 널 바이트를 역참조할 수 있었다. 단계 이름도 자리마다 다르다(중복 검사).
 */
SW_TEST_CASE( FormatUpgradeTest, DomainComesFromThePayload )
{
    sw::vector<uint8>        bytes{ 1u, 2u, 3u };
    sw::FormatUpgradeStep::Payload payload = sw::FormatUpgradeStep::Payload::forReflectedType( bytes );
    SW_EXPECT_TRUE( payload.getDomain() == sw::FormatUpgradeDomain::ReflectedType );
    SW_EXPECT_LOG( "FormatUpgrade.StepMissing" );
    SW_EXPECT_FALSE( sw::FormatUpgradeStep::upgrade( "FormatUpgradeTestType", 0, 1, payload ) );
    SW_EXPECT_EQUAL( size_t{ 3 }, bytes.size() );

    const sw::FormatUpgradeStep xmlStep{ sw::FormatUpgradeDomain::AssetXML, 0, "Type", nullptr };
    const sw::FormatUpgradeStep typeStep{ sw::FormatUpgradeDomain::ReflectedType, 0, "Type", nullptr };
    SW_EXPECT_EQUAL( sw::string( "AssetXML:Type:0" ), xmlStep.getEntryName() );
    SW_EXPECT_EQUAL( sw::string( "ReflectedType:Type:0" ), typeStep.getEntryName() );
}

/**
 * @brief [FormatUpgradeTest] 바이트 형식의 머리는 다른 표 · 새 판 · 옛 판 · 잘린 바이트를 같은 오류 하나로 거절한다
 */
SW_TEST_CASE( FormatUpgradeTest, HeadIsWrittenReadAndRefusedInOnePlace )
{
    constexpr sw::FormatDesc kFormat{ "TFMT", 1 };
    sw::vector<uint8>        bytes;
    kFormat.write( bytes );
    const auto check = [&bytes]( const sw::FormatDesc& format )
    {
        sw::ByteReader reader{ bytes.data(), bytes.size() };
        return format.check( reader );
    };
    SW_EXPECT_TRUE( check( kFormat ).has_value() );
    SW_EXPECT_FALSE( check( sw::FormatDesc{ "TFMT", 0 } ).has_value() ); // 새 판
    SW_EXPECT_FALSE( check( sw::FormatDesc{ "TFMT", 2 } ).has_value() ); // 옛 판
    SW_EXPECT_FALSE( check( sw::FormatDesc{ "OTHR", 1 } ).has_value() );
    SW_EXPECT_LOG( "Format.HeadRefused" );
    sw::ByteReader cut{ bytes.data(), bytes.size() - 1 };
    SW_EXPECT_FALSE( kFormat.read( cut, "cut" ) );
    SW_EXPECT_LOG( "Format.HeadRefused" );
    SW_EXPECT_FALSE( kFormat.accept( 2, "newer" ) );
    SW_EXPECT_TRUE( kFormat.accept( 1, "current" ) );
}

/** @brief [FormatUpgradeTest] 머리까지 든 바이트를 올린 결과는 새 판 머리 뒤에 본문만 올린 결과를 붙인 것과 같다 */
SW_TEST_CASE( FormatUpgradeTest, UpgradeWithHeadMatchesHeadPlusUpgradedBody )
{
    static constexpr sw::FormatDescUpgradeFunction kArrStep[] = { &FormatUpgradeTestSteps::splitValue, &FormatUpgradeTestSteps::splitValue };
    static constexpr sw::StateFormatDesc           kFormat{ "TUPH", kArrStep };

    sw::Archive body;
    body << uint32{ 5 } << uint8{ 0xAB }; // 끝의 1 바이트는 단계가 읽지 않는 꼬리
    sw::vector<uint8> bodyBytes = body.releaseBytes();
    sw::vector<uint8> bytes;
    sw::FormatDesc{ "TUPH", 0 }.write( bytes );
    bytes.insert( bytes.end(), bodyBytes.begin(), bodyBytes.end() );

    SW_REQUIRE_TRUE( sw::FormatUpgradeStep::upgrade( kFormat, 0, bodyBytes ) );
    sw::vector<uint8> expected;
    kFormat.write( expected );
    expected.insert( expected.end(), bodyBytes.begin(), bodyBytes.end() );

    SW_REQUIRE_TRUE( sw::FormatUpgradeStep::upgradeWithHead( kFormat, 0, bytes ) );
    SW_EXPECT_TRUE( bytes == expected );
}

SW_TEST_FILE_END()
