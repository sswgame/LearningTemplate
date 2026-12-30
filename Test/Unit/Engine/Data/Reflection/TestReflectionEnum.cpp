#include "pch.h"

#include "Core/Base/EnumUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/String/fixed_string.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Serializer/JSONSerializer.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectValueBinding.h"
#include "Core/ReflectionSchema/ReflectionConstants.h"
#include "Foundation/Reflection/TypeDesc.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Reflection/ReflectionTestSamples.h"
#include "Unit/Engine/Data/Reflection/ScopedTestModule.h"
#include "Unit/Engine/Data/Reflection/TypeRegistryTestAccess.h"

namespace sw
{
    const utf8* HiddenTypeOwner::getColdName()
    {
        return EnumNameCache::getEnumName( Heat::Cold );
    }

    bool HiddenTypeOwner::isHotParsed()
    {
        return EnumNameCache::tryParseEnum<Heat>( "Hot" ) == Heat::Hot;
    }
} // namespace sw

SW_TEST_FILE_BEGIN( TestReflectionEnum )

// ReflectionEnumTest — EnumInfo 등록 · 조회 · 플래그 연산 · 비트플래그 문자열 · 이름 테이블 · 좁은 enum 의 부호.

namespace
{
    const sw::EnumInfo* findEnum( const utf8* pName )
    {
        return sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>().findEnum( sw::hashed_string( pName ) );
    }

    using sw::test::ScopedTestModule;

    /** @brief @p pFullyQualifiedName 에 열거자 목록을 채운 EnumInfo 입니다(모듈 @p pModuleName). */
    sw::EnumInfo makeTestEnum( const utf8* pFullyQualifiedName, const utf8* pModuleName, std::initializer_list<sw::pair<const utf8*, int64>> listEnumerator )
    {
        sw::EnumInfo info;
        info._fullyQualifiedName = sw::hashed_string( pFullyQualifiedName );
        info._name               = info._fullyQualifiedName;
        info._moduleName         = sw::hashed_string( pModuleName );
        info._size               = 1;
        for ( const auto& [pName, value] : listEnumerator )
        {
            const sw::hashed_string name( pName );
            info._mapNameToValue.insert_or_assign( name, value );
            info._mapValueToName.try_emplace( value, name );
        }
        return info;
    }
} // namespace

/**
 * @brief [ReflectionEnumBitFlagTest] 비트플래그 감지와 문자열 — 켜진 비트의 이름을 ` | ` 로 잇는다
 */
SW_TEST_CASE( ReflectionEnumBitFlagTest, BitFlagDetectionAndToString )
{
    const sw::EnumInfo* pInfo = findEnum( "sw::DummyBitFlag" );
    SW_REQUIRE_NOT_NULL( pInfo );
    SW_EXPECT_TRUE( pInfo->_bIsBitFlag == SW_TRUE );

    const int64 flagValue = static_cast<int64>( sw::DummyBitFlag::OptionA ) | static_cast<int64>( sw::DummyBitFlag::OptionC );
    SW_EXPECT_EQUAL( sw::string( "OptionA | OptionC" ), sw::string( pInfo->getFlagsStringByValue( flagValue ) ) );
}

/**
 * @brief [ReflectionEnumBitFlagTest] 비트플래그 글 → 값
 */
SW_TEST_CASE( ReflectionEnumBitFlagTest, StringFlagsToValue )
{
    const sw::EnumInfo* pInfo = findEnum( "sw::DummyBitFlag" );
    SW_REQUIRE_NOT_NULL( pInfo );

    int64 value{ 0 };
    SW_EXPECT_TRUE( pInfo->tryParseText( "OptionB | OptionC", value ) );
    SW_EXPECT_EQUAL( static_cast<int64>( sw::DummyBitFlag::OptionB ) | static_cast<int64>( sw::DummyBitFlag::OptionC ), value );
}

/**
 * @brief [ReflectionEnumInfoTest] 등록된 enum 을 정규 이름으로 찾고, 값 → 이름, 모르는 값은 빈 이름
 */
SW_TEST_CASE( ReflectionEnumInfoTest, FindRegisteredEnumAndValueToString )
{
    const sw::EnumInfo* pInfo = findEnum( "sw::DummyType" );
    SW_REQUIRE_NOT_NULL( pInfo );
    SW_EXPECT_EQUAL( sw::string( "DummyType" ), sw::string( pInfo->_name.c_str() ) );
    SW_EXPECT_EQUAL( sw::string( "None" ), sw::string( pInfo->toString( 0 ) ) ); // 열거자 None 도 표시 글은 "None" 이다
    SW_EXPECT_EQUAL( sw::string_view( "None" ), sw::string_view( pInfo->getCStringByValue( 0 ) ) );
    SW_EXPECT_EQUAL( sw::string( "TypeA" ), sw::string( pInfo->toString( 1 ) ) );
    SW_EXPECT_EQUAL( sw::string( "TypeB" ), sw::string( pInfo->toString( 2 ) ) );
    SW_EXPECT_TRUE( pInfo->toString( 999 ).empty() );
}

/**
 * @brief [ReflectionEnumInfoTest] 손으로 채운 EnumInfo 도 플래그 글을 읽고 쓴다(레지스트리에 올리지 않은 표)
 */
SW_TEST_CASE( ReflectionEnumInfoTest, EnumInfoFlagsStringConversion )
{
    sw::EnumInfo info;
    info._name           = sw::hashed_string( "ESampleFlags" );
    info._bIsBitFlag     = SW_TRUE;
    info._mapNameToValue = {
        { sw::hashed_string( "None" ), 0},
        {sw::hashed_string( "FlagA" ), 1},
        {sw::hashed_string( "FlagB" ), 2},
        {sw::hashed_string( "FlagC" ), 4}
    };
    info._mapValueToName = {
        {0,  sw::hashed_string( "None" )},
        {1, sw::hashed_string( "FlagA" )},
        {2, sw::hashed_string( "FlagB" )},
        {4, sw::hashed_string( "FlagC" )}
    };

    int64 value{ 0 };
    SW_EXPECT_TRUE( info.tryParseText( "FlagA | FlagC", value ) );
    SW_EXPECT_EQUAL( 5, value );
    SW_EXPECT_FALSE( info.getFlagsStringByValue( 5 ).empty() );
}

/**
 * @brief [ReflectionEnumFlagTest] ENUM(Flags) 연산자(|, |=)가 `EnumUtil` 의 제네릭 함수와 함께 돈다
 */
SW_TEST_CASE( ReflectionEnumFlagTest, GeneratedOperatorsWithEnumUtil )
{
    sw::TestFlag flag = sw::TestFlag::Read | sw::TestFlag::Write;
    SW_EXPECT_TRUE( sw::EnumUtil::hasFlag( flag, sw::TestFlag::Read ) );
    SW_EXPECT_TRUE( sw::EnumUtil::hasFlag( flag, sw::TestFlag::Write ) );
    SW_EXPECT_FALSE( sw::EnumUtil::hasFlag( flag, sw::TestFlag::Execute ) );

    flag |= sw::TestFlag::Execute;
    SW_EXPECT_TRUE( sw::EnumUtil::hasFlag( flag, sw::TestFlag::Execute ) );

    flag = sw::EnumUtil::clearFlag( flag, sw::TestFlag::Read );
    SW_EXPECT_FALSE( sw::EnumUtil::hasFlag( flag, sw::TestFlag::Read ) );
    SW_EXPECT_TRUE( sw::EnumUtil::hasAnyFlag( flag, sw::TestFlag::Write | sw::TestFlag::Execute ) );
}

/**
 * @brief [ReflectionSchemaNamesTest] ContainerCategory · FunctionNetRole 이름 변환(소스 철자 읽기는 파서 빌드의 static_assert 가 본다, AnnotationLookup.cpp)
 */
SW_TEST_CASE( ReflectionSchemaNamesTest, ContainerCategoryAndNetRoleNames )
{
    SW_EXPECT_EQUAL( sw::string( "Sequence" ), sw::string( sw::ReflectionNameUtil::toString( sw::ContainerCategory::Sequence ) ) );
    SW_EXPECT_EQUAL( sw::string( "Map" ), sw::string( sw::ReflectionNameUtil::toString( sw::ContainerCategory::Map ) ) );
    SW_EXPECT_EQUAL( sw::string( "Server" ), sw::string( sw::ReflectionNameUtil::toString( sw::FunctionNetRole::Server ) ) );
    SW_EXPECT_EQUAL( sw::string( "Client" ), sw::string( sw::ReflectionNameUtil::toString( sw::FunctionNetRole::Client ) ) );
}

/**
 * @brief [ReflectionEnumBitFlagTest] 평범한 연속 열거형은 비트플래그로 등록되지 않는다 — 값 모양(0 이 아닌 값이 모두 2 의 거듭제곱)으로 감지하지 않는다
 * @details 값 모양으로 감지하면 `{ 0, 1, 2 }` 같은 연속 열거형이 비트플래그가 되어 문자열 변환이 `getFlagsStringByValue` 로 가고 인스펙터가 콤보 대신 체크박스를 그린다.
 *          `ENUM( Flags )` 를 적은 열거형은 값 모양과 무관하게 비트플래그다.
 */
SW_TEST_CASE( ReflectionEnumBitFlagTest, PlainSequentialEnumIsNotABitFlag )
{
    for ( const utf8* pName : { "sw::CameraRole", "sw::PackEncryptionType", "sw::CompressionCodecType", "sw::SampleStatus" } )
    {
        const sw::EnumInfo* pInfo = findEnum( pName );
        SW_REQUIRE_NOT_NULL( pInfo );
        SW_EXPECT_TRUE_MSG( pInfo->_bIsBitFlag == SW_FALSE, pName );
    }

    const sw::EnumInfo* pFlagInfo = findEnum( "sw::PackFlag" );
    SW_REQUIRE_NOT_NULL( pFlagInfo );
    SW_EXPECT_TRUE( pFlagInfo->_bIsBitFlag != SW_FALSE );
}

/**
 * @brief [ReflectionEnumInfoTest] 좁은 enum 의 높은 비트 · 음수 값도 메모리에서 읽은 값과 이름의 값이 같다
 * @details 코드젠이 열거자 값을 부호 있는 값으로 적고 런타임이 1 · 2 바이트 enum 을 부호 없이 읽으면, 둘이 엇갈린 값은 이름을 잃는다
 *          (uint8 의 0x80 이 이름에 -128 로, 메모리에서는 128 로 읽혀 `toString` 이 빈다). 부호 있는 좁은 enum 의 음수는 반대로 어긋난다.
 */
SW_TEST_CASE( ReflectionEnumInfoTest, NarrowEnumValuesMatchTheirNamesInMemory )
{
    const auto expectRoundTrip = []( const utf8* pEnumName, auto value, const utf8* pExpectedName )
    {
        const sw::EnumInfo* pInfo = findEnum( pEnumName );
        SW_REQUIRE_NOT_NULL( pInfo );
        auto        storage = value;
        const int64 read    = pInfo->readValueFromMemory( &storage );
        SW_EXPECT_EQUAL( static_cast<int64>( value ), read );
        SW_EXPECT_EQUAL( sw::string( pExpectedName ), sw::string( pInfo->toString( read ) ) );

        auto written = decltype( value ){};
        pInfo->writeValueToMemory( &written, read );
        SW_EXPECT_TRUE( written == value );
    };

    expectRoundTrip( "sw::TestHighBitEnum", sw::TestHighBitEnum::Low, "Low" );
    expectRoundTrip( "sw::TestHighBitEnum", sw::TestHighBitEnum::High, "High" );
    expectRoundTrip( "sw::TestHighBitEnum", sw::TestHighBitEnum::Max, "Max" );
    expectRoundTrip( "sw::TestSignedNarrowEnum", sw::TestSignedNarrowEnum::Negative, "Negative" );
    expectRoundTrip( "sw::TestSignedNarrowEnum", sw::TestSignedNarrowEnum::Positive, "Positive" );
}

/**
 * @brief [ReflectionEnumInfoTest] 텍스트를 enum 으로 읽을 때 모르는 이름은 실패다 — 조용히 0 이 되지 않는다
 * @details 모르는 이름 · 대소문자만 다른 이름 · 숫자를 모두 0 으로 읽으면 orphan 도 로그도 없이 값이 바뀐다. 이름은 철자 그대로만 받고,
 *          알려진 값의 숫자도 받고, 비트플래그는 토큰마다 알려진 이름이어야 한다.
 */
SW_TEST_CASE( ReflectionEnumInfoTest, TextParseRejectsUnknownNamesInsteadOfZero )
{
    const sw::TypeRegistry& registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const sw::EnumInfo*     pRole    = registry.findEnum( sw::hashed_string( "CameraRole" ) );
    const sw::EnumInfo*     pFlag    = registry.findEnum( sw::hashed_string( "TestFlag" ) );
    SW_REQUIRE_NOT_NULL( pRole );
    SW_REQUIRE_NOT_NULL( pFlag );

    int64 value = -1;
    SW_EXPECT_TRUE( pRole->tryParseText( "Viewport", value ) && value == 1 );
    SW_EXPECT_FALSE( pRole->tryParseText( "viewport", value ) );         // 철자 그대로만 — 대소문자가 다르면 모르는 이름(별칭 없음)
    SW_EXPECT_TRUE( pRole->tryParseText( " 2 ", value ) && value == 2 ); // 알려진 값의 숫자
    SW_EXPECT_FALSE( pRole->tryParseText( "Bogus", value ) );
    SW_EXPECT_FALSE( pRole->tryParseText( "99", value ) );
    SW_EXPECT_FALSE( pRole->tryParseText( "", value ) );

    SW_EXPECT_TRUE( pFlag->tryParseText( "Read | Write", value ) && value == 3 );
    SW_EXPECT_TRUE( pFlag->tryParseText( "Execute", value ) && value == 4 );
    SW_EXPECT_FALSE( pFlag->tryParseText( "execute", value ) );
    SW_EXPECT_FALSE( pFlag->tryParseText( "Read | Bogus", value ) );
    SW_EXPECT_FALSE( pFlag->tryParseText( "64", value ) ); // 모르는 비트

    // 읽기 오류의 제안: 대소문자만 다른 열거자의 철자를 돌려준다(그 철자로 읽지는 않는다). 닮지 않은 글은 제안이 없다.
    SW_EXPECT_TRUE( pRole->findCaseVariantName( "viewport" ) == "Viewport" );
    SW_EXPECT_TRUE( pRole->findCaseVariantName( " VIEWPORT " ) == "Viewport" );
    SW_EXPECT_TRUE( pRole->findCaseVariantName( "Bogus" ).empty() );

    // 직렬화 경로(JSON · XML): 못 읽으면 그 필드는 쓰지 않는다(값은 그대로 — 0 이 되면 안 된다).
    const sw::TypeInfo* pHostType = sw::NarrowEnumHost::StaticType();
    SW_REQUIRE_NOT_NULL( pHostType );
    SW_EXPECT_LOG( "Serialization.UnknownEnumerator" ); // 모르는 열거자 글의 거절이 이 케이스가 보려는 동작이다
    SW_EXPECT_LOG( "Serialization.OrphanValue" );       // 엄격한 읽기가 읽지 못한 칸을 알린다
    sw::NarrowEnumHost fromJSON;
    fromJSON._mode = sw::NarrowEnum::One;
    (void)sw::JSONSerializer::deserialize( &fromJSON, *pHostType, R"({"_mode":"Bogus"})" ).isRead(); // 거절이 기대값 — 아래 단언이 원래 값이 남았는지 본다
    SW_EXPECT_TRUE( fromJSON._mode == sw::NarrowEnum::One );

    sw::NarrowEnumHost source;
    source._mode              = sw::NarrowEnum::Two;
    sw::string   xml          = sw::XMLSerializer::serialize( &source, *pHostType );
    const size_t namePosition = xml.find( "\"Two\"" );
    SW_REQUIRE_TRUE_MSG( namePosition != sw::string::npos, xml.c_str() );
    xml.replace( namePosition, 5, "\"Bogus\"" );
    sw::NarrowEnumHost fromXML;
    fromXML._mode = sw::NarrowEnum::One;
    (void)sw::XMLSerializer::deserialize( &fromXML, *pHostType, xml ).isRead(); // 거절이 기대값 — 아래 단언이 원래 값이 남았는지 본다
    SW_EXPECT_TRUE( fromXML._mode == sw::NarrowEnum::One );

    sw::NarrowEnumHost exactSpelling; // 이름은 철자 그대로만 읽는다(대소문자 별칭을 두지 않는다)
    SW_EXPECT_TRUE( sw::JSONSerializer::deserialize( &exactSpelling, *pHostType, R"({"_mode":"Two"})" ).isRead() );
    SW_EXPECT_TRUE( exactSpelling._mode == sw::NarrowEnum::Two );

    // 쓰는 쪽이 적는 글은 모두 다시 읽힌다 — 등록된 모든 enum 의 모든 값과, 비트플래그의 0(`None`) · 모든 비트 합. 끝 표식(`Count`)은 값이 아니라 뺀다.
    sw::string report;
    registry.forEachEnum( [&report]( const sw::EnumInfo& info )
    {
        const auto expectRoundTrip = [&report, &info]( int64 expected )
        {
            const sw::string written{ info._bIsBitFlag ? info.getFlagsStringByValue( expected ) : info.toString( expected ) };
            int64            parsed = -1;
            if ( info.tryParseText( written.c_str(), parsed ) == false || parsed != expected )
            {
                sw::StringBuilder<sw::constant::buffer::kMax256> line;
                line.appendFormat( "\n  %# %# -> '%#'", info._fullyQualifiedName.c_str(), expected, written );
                report += line.view();
            }
        };
        int64 allBits = 0;
        for ( const auto& [enumValue, name] : info._mapValueToName )
        {
            if ( info.isEndMarker( enumValue ) )
                continue;
            expectRoundTrip( enumValue );
            allBits |= enumValue;
        }
        if ( info._bIsBitFlag )
        {
            expectRoundTrip( 0 );
            expectRoundTrip( allBits );
        }
    } );
    sw::StringBuilder<sw::constant::buffer::kMax256> message;
    message.appendFormat( "enum text that does not read back:%#", report );
    SW_EXPECT_TRUE_MSG( report.empty(), message.c_str() );
}

/**
 * @brief [ReflectionEnumInfoTest] `findEnum` 이 준 포인터는 enum 이 더 등록돼도 그대로이고, 이름 · 정규 이름 · 별칭이 같은 객체를 가리킨다
 * @details 레지스트리가 EnumInfo 를 밀집 배열 해시맵에 값으로 들면, enum 이 하나 더 올라 배열이 커질 때 모든 EnumInfo 가 옮겨져 워커가 씬을
 *          읽으며 들고 있던 포인터가 그 자리에서 죽는다. 짧은 이름 · 별칭이 각자 복사본이면, 다시 등록돼 열거자가 늘어도 별칭으로 찾을 때 옛 목록이 나온다.
 */
SW_TEST_CASE( ReflectionEnumInfoTest, EnumInfoAddressIsStableAndShared )
{
    sw::TypeRegistry&      registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const ScopedTestModule scopedModule( "TestEnumGrowth" );
    const sw::EnumInfo*    pRole = registry.findEnum( sw::hashed_string( "sw::CameraRole" ) );
    SW_REQUIRE_NOT_NULL( pRole );
    SW_EXPECT_TRUE( registry.findEnum( sw::hashed_string( "CameraRole" ) ) == pRole );

    const auto makeEnum = []( const sw::string& fullyQualifiedName, int64 valueCount )
    {
        sw::EnumInfo info;
        info._fullyQualifiedName = sw::hashed_string( fullyQualifiedName.c_str() );
        info._name               = sw::hashed_string( fullyQualifiedName.substr( fullyQualifiedName.rfind( ':' ) + 1 ).c_str() );
        info._moduleName         = sw::hashed_string( "TestEnumGrowth" );
        info._size               = 1;
        for ( int64 value = 0; value < valueCount; ++value )
        {
            sw::fixed_string<sw::constant::buffer::kMax32> valueName;
            formatstring( valueName, "V%#", value );
            const sw::hashed_string name( valueName.c_str() );
            info._mapNameToValue.insert_or_assign( name, value );
            info._mapValueToName.insert_or_assign( value, name );
        }
        return info;
    };

    // 많이 올려 밀집 배열이 여러 번 커지게 한다.
    for ( int32 index = 0; index < 256; ++index )
    {
        sw::StringBuilder<sw::constant::buffer::kMax64> enumName;
        enumName.appendFormat( "swtest::GrowthEnum%#", index );
        sw::TypeRegistryTestAccess::registerEnum( registry, makeEnum( enumName.toString(), 1 ) );
    }
    SW_EXPECT_TRUE( registry.findEnum( sw::hashed_string( "sw::CameraRole" ) ) == pRole );

    // 별칭은 같은 객체다 — 다시 등록되면 새 판이 서고(옛 판은 내용 그대로 남는다) 별칭도 새 판을 가리켜 늘어난 열거자를 본다.
    sw::TypeRegistryTestAccess::registerEnumAlias( registry, "OldGrowthEnum0", "swtest::GrowthEnum0" );
    const sw::EnumInfo* pGrowth = registry.findEnum( sw::hashed_string( "swtest::GrowthEnum0" ) );
    SW_REQUIRE_NOT_NULL( pGrowth );
    SW_EXPECT_TRUE( registry.findEnum( sw::hashed_string( "OldGrowthEnum0" ) ) == pGrowth );
    sw::TypeRegistryTestAccess::registerEnum( registry, makeEnum( "swtest::GrowthEnum0", 3 ) );
    const sw::EnumInfo* pGrowthNew = registry.findEnum( sw::hashed_string( "swtest::GrowthEnum0" ) );
    SW_REQUIRE_NOT_NULL( pGrowthNew );
    SW_EXPECT_TRUE( pGrowthNew != pGrowth );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( pGrowth->_mapValueToName.size() ) ); // 옛 판은 옛 내용 그대로다
    SW_EXPECT_TRUE( registry.findEnum( sw::hashed_string( "OldGrowthEnum0" ) ) == pGrowthNew );
    SW_EXPECT_EQUAL( 3u, static_cast<uint32>( pGrowthNew->_mapValueToName.size() ) );

    // 모듈이 내려가면 이름으로는 못 찾고, 다시 오르면 새 판으로 선다.
    registry.unregisterTypesByModule( "TestEnumGrowth" );
    SW_EXPECT_NULL( registry.findEnum( sw::hashed_string( "swtest::GrowthEnum0" ) ) );
    SW_EXPECT_NULL( registry.findEnum( sw::hashed_string( "OldGrowthEnum0" ) ) );
    sw::TypeRegistryTestAccess::registerEnum( registry, makeEnum( "swtest::GrowthEnum0", 2 ) );
    const sw::EnumInfo* pGrowthRevived = registry.findEnum( sw::hashed_string( "swtest::GrowthEnum0" ) );
    SW_REQUIRE_NOT_NULL( pGrowthRevived );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( pGrowthRevived->_mapValueToName.size() ) );
}

/**
 * @brief [ReflectionEnumInfoTest] 다른 열거형을 이미 가리키는 별칭은 덮지 않는다(그 옛 이름으로 저장된 값이 다른 열거형으로 풀리지 않게)
 */
SW_TEST_CASE( ReflectionEnumInfoTest, EnumAliasDoesNotOverwriteAnotherEnum )
{
    sw::TypeRegistry&      registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const ScopedTestModule scopedModule( "TestEnumAliasConflict" );
    sw::TypeRegistryTestAccess::registerEnum( registry, makeTestEnum( "swtest::AliasEnumA", "TestEnumAliasConflict", {
                                                                                                                         { "A0", 0 }
    } ) );
    sw::TypeRegistryTestAccess::registerEnum( registry, makeTestEnum( "swtest::AliasEnumB", "TestEnumAliasConflict", {
                                                                                                                         { "B0", 0 }
    } ) );
    const sw::EnumInfo* pA = registry.findEnum( sw::hashed_string( "swtest::AliasEnumA" ) );
    SW_REQUIRE_NOT_NULL( pA );

    sw::TypeRegistryTestAccess::registerEnumAlias( registry, "OldAliasEnum", "swtest::AliasEnumA" );
    SW_EXPECT_LOG( "Reflection.EnumAliasConflict" );
    sw::TypeRegistryTestAccess::registerEnumAlias( registry, "OldAliasEnum", "swtest::AliasEnumB" );
    SW_EXPECT_TRUE( registry.findEnum( sw::hashed_string( "OldAliasEnum" ) ) == pA );

    sw::TypeRegistryTestAccess::registerEnumAlias( registry, "OldAliasEnum", "swtest::AliasEnumA" ); // 같은 열거형으로 다시 거는 것(핫 리로드)은 받는다
    SW_EXPECT_TRUE( registry.findEnum( sw::hashed_string( "OldAliasEnum" ) ) == pA );

    // 이름만 적은 별칭이 만드는 네임스페이스까지 적은 꼴도 같은 규칙이다(위 `EnumAliasConflict` 가 이것도 받는다).
    sw::TypeRegistryTestAccess::registerEnumAlias( registry, "swtest::QualifiedOldAliasEnum", "swtest::AliasEnumA" );
    sw::TypeRegistryTestAccess::registerEnumAlias( registry, "QualifiedOldAliasEnum", "swtest::AliasEnumB" );
    SW_EXPECT_TRUE( registry.findEnum( sw::hashed_string( "swtest::QualifiedOldAliasEnum" ) ) == pA );
}

/**
 * @brief [ReflectionEnumInfoTest] 정규 이름으로 못 찾아 짧은 이름으로 찾을 때는 앞 범위만 덜 적은 같은 열거형만 받는다. 다른 이름공간의 같은 짧은 이름 열거형은 돌려주지 않는다
 */
SW_TEST_CASE( ReflectionEnumInfoTest, TypeFullyQualifiedNameLeafFallbackKeepsTheNamespace )
{
    sw::TypeRegistry&      registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const ScopedTestModule scopedModule( "TestEnumLeafFallback" );
    sw::EnumInfo           info = makeTestEnum( "swtest::alpha::LeafFallbackType", "TestEnumLeafFallback", { { "A0", 0 } } );
    info._name                  = sw::hashed_string( "LeafFallbackType" );
    sw::TypeRegistryTestAccess::registerEnum( registry, info );
    const sw::EnumInfo* pAlpha = registry.findEnum( sw::hashed_string( "swtest::alpha::LeafFallbackType" ) );
    SW_REQUIRE_NOT_NULL( pAlpha );

    SW_EXPECT_TRUE( registry.findEnumByTypeFullyQualifiedName( sw::hashed_string( "alpha::LeafFallbackType" ) ) == pAlpha );
    SW_EXPECT_TRUE( registry.findEnumByTypeFullyQualifiedName( sw::hashed_string( "sw::swtest::alpha::LeafFallbackType" ) ) == pAlpha );
    SW_EXPECT_NULL( registry.findEnumByTypeFullyQualifiedName( sw::hashed_string( "swtest::beta::LeafFallbackType" ) ) );
    SW_EXPECT_NULL( registry.findEnumByTypeFullyQualifiedName( sw::hashed_string( "swtest::xalpha::LeafFallbackType" ) ) );
}

/**
 * @brief [ReflectionEnumInfoTest] 같은 값에 붙은 별칭 열거자(`Red` · `RED` · `Crimson` = 0)는 이름 해시가 겹쳐도 알리지 않는다
 * @details 알리면 이 케이스가 적지 않은 오류로 실패한다 — 짝인 `EnumeratorsWhoseNameHashesClashAreReported` 가 다른 값의 충돌을 본다.
 */
SW_TEST_CASE( ReflectionEnumInfoTest, EnumeratorAliasesWithTheSameValueAreNotReported )
{
    sw::TypeRegistry&      registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const ScopedTestModule scopedModule( "TestEnumClashFree" );
    sw::TypeRegistryTestAccess::registerEnum( registry, makeTestEnum( "swtest::ClashFreeEnum", "TestEnumClashFree", {
                                                                                                                        {    "Red", 0},
                                                                                                                        {    "RED", 0},
                                                                                                                        {"Crimson", 0},
                                                                                                                        {   "Blue", 1}
    } ) );
    SW_EXPECT_NOT_NULL( registry.findEnum( sw::hashed_string( "swtest::ClashFreeEnum" ) ) );
}

/**
 * @brief [ReflectionEnumInfoTest] 이름 해시가 같은데 값이 다른 열거자 둘은 등록 때 알린다
 * @details 바이너리는 enum 을 열거자 이름 해시(대소문자 무시)로 싣는다. `Red` · `RED` 가 다른 값이면 저장된 데이터가 어느 쪽으로 읽힐지 정해지지 않으므로
 *          등록이 그것을 알려야 한다.
 */
SW_TEST_CASE( ReflectionEnumInfoTest, EnumeratorsWhoseNameHashesClashAreReported )
{
    sw::TypeRegistry&      registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const ScopedTestModule scopedModule( "TestEnumClash" );
    SW_EXPECT_LOG( "Reflection.EnumeratorHashClash" );
    sw::TypeRegistryTestAccess::registerEnum( registry, makeTestEnum( "swtest::ClashingEnum", "TestEnumClash", {
                                                                                                                   {"Red", 0},
                                                                                                                   {"RED", 1}
    } ) );
    SW_EXPECT_NOT_NULL( registry.findEnum( sw::hashed_string( "swtest::ClashingEnum" ) ) );
}

/**
 * @brief [ReflectionEnumInfoTest] 지금 열거자 이름이 늘 리다이렉트보다 먼저다 — 정상 경로는 리다이렉트 표를 보지 않는다
 * @details 생성기는 지금 열거자와 같은 옛 이름을 막는다. 손으로 같은 이름을 다른 값으로 넣어도 지금 이름의 값이 나와야 지금 이름 읽기가 표를 거치지 않은 것이다.
 */
SW_TEST_CASE( ReflectionEnumInfoTest, CurrentEnumeratorNameWinsOverItsRedirect )
{
    static constexpr sw::NamedValue<int64> kArrEntry[] = {
        {  "Red", 0},
        {"Green", 1},
    };
    static constexpr sw::NamedValue<int64> kArrRedirect[] = {
        {"Green", 0},
        { "Lime", 1},
    };
    const sw::EnumInfo info = sw::EnumInfo::createFromDesc(
        { "RedirectOrderColor", "RedirectOrderColor", "TestRedirectOrder", kArrEntry, kArrRedirect, nullptr, nullptr, false, 4, true } );

    int64 value{ -1 };
    SW_EXPECT_TRUE( info.tryGetValueByNameHash( sw::hashed_string( "Green" ).getHash(), value ) );
    SW_EXPECT_EQUAL( int64( 1 ), value );
    SW_EXPECT_TRUE( info.tryParseText( "Green", value ) );
    SW_EXPECT_EQUAL( int64( 1 ), value );
    SW_EXPECT_TRUE( info.tryParse( "Green", value ) );
    SW_EXPECT_EQUAL( int64( 1 ), value );

    // 지금 이름에 없는 옛 이름만 표로 간다. 쓰는 이름은 지금 이름이다.
    value = -1;
    SW_EXPECT_TRUE( info.tryGetValueByNameHash( sw::hashed_string( "Lime" ).getHash(), value ) );
    SW_EXPECT_EQUAL( int64( 1 ), value );
    value = -1;
    SW_EXPECT_TRUE( info.tryParseText( "Lime", value ) );
    SW_EXPECT_EQUAL( int64( 1 ), value );
    SW_EXPECT_TRUE( info.getNameByValue( 1 ) == sw::hashed_string( "Green" ) );
    SW_EXPECT_FALSE( info.tryParseText( "Teal", value ) );
}

/**
 * @brief [ReflectionEnumInfoTest] 값이 `0..N-1` 로 빈틈없는 열거형만 이름 배열을 받고, 이름 조회는 배열과 이름 맵이 같은 포인터를 돌려준다
 * @details 생성기가 빈틈없는 열거형의 이름을 `EnumInfo::_listDenseName` 에 채웁니다. 빈틈 · 음수 · 비트 플래그는 목록 없이 이름 맵을 씁니다.
 *          `EnumNameCache::getEnumName<E>` 는 찾은 EnumInfo 를 함수 지역 캐시에 두므로 두 번째 호출도 같은 답이어야 합니다.
 */
SW_TEST_CASE( ReflectionEnumInfoTest, DenseEnumNamesComeFromTheArray )
{
    const sw::EnumInfo* pDense = findEnum( "sw::SampleStatus" );
    SW_REQUIRE_NOT_NULL( pDense );
    SW_EXPECT_EQUAL( size_t( 3 ), pDense->_listDenseName.size() );
    SW_EXPECT_TRUE( pDense->getCStringByValue( 1 ) == pDense->toString( 1 ).data() );
    SW_EXPECT_TRUE( pDense->getCStringByValue( 3 ) == nullptr );
    SW_EXPECT_TRUE( pDense->getCStringByValue( -1 ) == nullptr );

    SW_EXPECT_EQUAL( sw::string_view( "Attacking" ), sw::string_view( sw::EnumNameCache::getEnumName( sw::SampleStatus::Attacking ) ) );
    SW_EXPECT_EQUAL( sw::string_view( "Attacking" ), sw::string_view( sw::EnumNameCache::getEnumName( sw::SampleStatus::Attacking ) ) );
    SW_EXPECT_EQUAL( sw::string_view( "Unknown" ), sw::string_view( sw::EnumNameCache::getEnumName( static_cast<sw::SampleStatus>( 7 ) ) ) );

    for ( const utf8* pFullyQualifiedName : { "sw::TestHighBitEnum", "sw::TestSignedNarrowEnum", "sw::DummyBitFlag" } )
    {
        const sw::EnumInfo* pSparse = findEnum( pFullyQualifiedName );
        SW_REQUIRE_NOT_NULL( pSparse );
        SW_EXPECT_TRUE_MSG( pSparse->_listDenseName.empty(), pFullyQualifiedName );
    }
    SW_EXPECT_EQUAL( sw::string_view( "High" ), sw::string_view( sw::EnumNameCache::getEnumName( sw::TestHighBitEnum::High ) ) );
    SW_EXPECT_EQUAL( sw::string_view( "Negative" ), sw::string_view( sw::EnumNameCache::getEnumName( sw::TestSignedNarrowEnum::Negative ) ) );
}

/**
 * @brief [ReflectionEnumInfoTest] 이름 목록은 등록된 `EnumInfo` 가 가지고, 모듈을 해제해도 묘비의 이름 조회가 살아 있다
 * @details 예전에는 목록이 모듈의 정적 배열을 가리켜, 핫 리로드 해제와 겹친 다른 스레드의 `EnumNameCache::getEnumName` 이 해제된 저장소를 읽을 수 있었다.
 *          등록에 넘긴 원본이 사라져도, 모듈을 해제해 묘비가 되어도 이미 받은 `EnumInfo` 의 이름 조회는 같은 intern 이름을 내야 한다.
 */
SW_TEST_CASE( ReflectionEnumInfoTest, DenseEnumNamesAreOwnedByTheRegisteredInfo )
{
    sw::TypeRegistry&       registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const ScopedTestModule  scopedModule( "TestOwnedDenseEnum" );
    const sw::hashed_string fullyQualifiedName( "swtest::OwnedDenseEnum" );
    {
        sw::EnumInfo source;
        source._name               = sw::hashed_string( "OwnedDenseEnum" );
        source._fullyQualifiedName = fullyQualifiedName;
        source._moduleName         = sw::hashed_string( "TestOwnedDenseEnum" );
        source._mapNameToValue     = {
            { sw::hashed_string( "First" ), 0},
            {sw::hashed_string( "Second" ), 1}
        };
        source._mapValueToName = {
            {0,  sw::hashed_string( "First" )},
            {1, sw::hashed_string( "Second" )}
        };
        source._listDenseName = { sw::hashed_string( "First" ), sw::hashed_string( "Second" ) };
        sw::TypeRegistryTestAccess::registerEnum( registry, source );
        source._listDenseName.clear(); // 등록이 복사했으면 원본을 비워도 등록된 쪽은 그대로다
    }

    const sw::EnumInfo* pInfo = registry.findEnum( fullyQualifiedName );
    SW_REQUIRE_NOT_NULL( pInfo );
    SW_EXPECT_EQUAL( size_t( 2 ), pInfo->_listDenseName.size() );
    SW_EXPECT_EQUAL( sw::string_view( "Second" ), sw::string_view( pInfo->getCStringByValue( 1 ) ) );

    registry.unregisterTypesByModule( "TestOwnedDenseEnum" );
    SW_EXPECT_NULL( registry.findEnum( fullyQualifiedName ) );
    SW_EXPECT_EQUAL( sw::string_view( "Second" ), sw::string_view( pInfo->getCStringByValue( 1 ) ) );
    SW_EXPECT_TRUE( pInfo->getCStringByValue( 1 ) == sw::hashed_string( "Second" ).c_str() );
}

/**
 * @brief [ReflectionEnumInfoTest] `EnumNameCache` 가 세대를 따라 미등록 → 등록 → 해제의 답을 갱신한다
 * @details 칸은 찾지 못한 답도 기록하므로, 열거형 등록이 세대를 올리지 않으면 등록 뒤에도 "없음"이 남는다.
 *          해제(와 레지스트리 파괴)도 세대를 올려 묘비를 내주지 않아야 한다.
 */
SW_TEST_CASE( ReflectionEnumInfoTest, EnumNameCacheFollowsRegistryGeneration )
{
    sw::TypeRegistry&       registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const ScopedTestModule  scopedModule( "TestEnumNameCache" );
    const sw::hashed_string fullyQualifiedName( "swtest::CachedNameEnum" );
    const sw::EnumNameCache cache;

    SW_EXPECT_NULL( cache.find( fullyQualifiedName ) );
    SW_EXPECT_NULL( cache.find( fullyQualifiedName ) );

    sw::EnumInfo info;
    info._name               = sw::hashed_string( "CachedNameEnum" );
    info._fullyQualifiedName = fullyQualifiedName;
    info._moduleName         = sw::hashed_string( "TestEnumNameCache" );
    info._mapNameToValue     = {
        { sw::hashed_string( "Only" ), 0 }
    };
    info._mapValueToName = {
        { 0, sw::hashed_string( "Only" ) }
    };
    const uint32 generationBefore = sw::TypeRegistry::getGeneration();
    sw::TypeRegistryTestAccess::registerEnum( registry, info );
    SW_EXPECT_TRUE( sw::TypeRegistry::getGeneration() != generationBefore );

    const sw::EnumInfo* pFound = cache.find( fullyQualifiedName );
    SW_REQUIRE_NOT_NULL( pFound );
    SW_EXPECT_TRUE( pFound == registry.findEnum( fullyQualifiedName ) );
    SW_EXPECT_TRUE( cache.find( fullyQualifiedName ) == pFound );

    registry.unregisterTypesByModule( "TestEnumNameCache" );
    SW_EXPECT_NULL( cache.find( fullyQualifiedName ) );
}

/**
 * @brief [ReflectionEnumInfoTest] 항목 표에서 이름 표 · 값 표 · 리다이렉트 · 표식 · 열거자 목록 · 인덱스 목록을 짓는다
 * @details 생성기는 열거형마다 항목 표(`EnumInfoDesc`) 하나만 낸다. 같은 값의 별명은 값 → 이름에서 먼저 적은 열거자가 이기고, `Count` 표식은 열거자 목록에서 빠지고 이름 표에는 남지만 글 읽기는 받지 않는다.
 */
SW_TEST_CASE( ReflectionEnumInfoTest, CreateFromEntryTable )
{
    static constexpr sw::NamedValue<int64> kArrEntry[] = {
        {"Unknown", 0},
        {  "First", 1},
        { "Second", 2},
        {"Primary", 1},
        {  "Count", 3},
    };
    static constexpr sw::NamedValue<int64> kArrRedirect[] = {
        { "OldFirst", 1 },
    };
    const sw::EnumInfo info = sw::EnumInfo::createFromDesc( { "TableEnum", "swtest::TableEnum", "TestTableEnum", kArrEntry, kArrRedirect, "Unknown", "Count", false, 1, false } );

    SW_EXPECT_TRUE( info._fullyQualifiedName == sw::hashed_string( "swtest::TableEnum" ) );
    SW_EXPECT_EQUAL( uint32( 1 ), static_cast<uint32>( info._size ) );
    SW_EXPECT_TRUE( info._bIsSigned == SW_FALSE );
    SW_EXPECT_TRUE( info._bHasInvalid != SW_FALSE && info._invalidValue == 0 );
    SW_EXPECT_TRUE( info._bHasCount != SW_FALSE && info._countValue == 3 );
    SW_EXPECT_TRUE( info.getNameByValue( 1 ) == sw::hashed_string( "First" ) ); // 먼저 적은 열거자

    int64 value{ -1 };
    SW_EXPECT_TRUE( info.tryParseText( "Primary", value ) && value == 1 );
    SW_EXPECT_TRUE( info.tryParseText( "OldFirst", value ) && value == 1 );
    // 끝 표식은 이름으로도 숫자로도 읽히지 않고 받는 값을 건드리지 않는다. 변이: 거절을 빼면 데이터의 `Count` 가 열거 크기 표를 한 줄 넘겨 읽는 색인이 된다.
    SW_EXPECT_TRUE( info.tryParseText( "Count", value ) == false && value == 1 );
    SW_EXPECT_TRUE( info.tryParseText( "3", value ) == false && value == 1 );
    SW_EXPECT_TRUE( info.tryParseText( "Unknown", value ) && value == 0 ); // `Invalid` 표식은 왕복한다(`Key::Unknown`)
    SW_EXPECT_TRUE( info.findCaseVariantName( "count" ).empty() );         // 읽히지 않는 이름은 제안하지 않는다

    SW_EXPECT_EQUAL( size_t( 4 ), info._listEnumerator.size() ); // Count 만 빠진다
    SW_EXPECT_TRUE( info._listEnumerator.front()._name == sw::hashed_string( "Unknown" ) );
    SW_EXPECT_TRUE( info._listEnumerator.back()._name == sw::hashed_string( "Primary" ) );
    SW_EXPECT_TRUE( info._listDenseName.empty() ); // 표식을 빼면 1, 2, 1 — 겹쳐서 인덱스 목록이 없다

    static constexpr sw::NamedValue<int64> kArrDenseEntry[] = {
        {"Zero", 0},
        { "One", 1},
        { "Max", 2},
    };
    const sw::EnumInfo dense = sw::EnumInfo::createFromDesc( { "DenseEnum", "swtest::DenseEnum", "TestTableEnum", kArrDenseEntry, {}, nullptr, "Max", false, 4, true } );
    SW_EXPECT_EQUAL( size_t( 2 ), dense._listDenseName.size() );
    SW_EXPECT_TRUE( dense.getCStringByValue( 1 ) == dense.toString( 1 ).data() );
    SW_EXPECT_TRUE( dense.getCStringByValue( 2 ) == nullptr );
}

/**
 * @brief [ReflectionEnumInfoTest] 열거자 고정 글(`ENUMERATOR( Text = … )`)은 값으로 읽고 철자 그대로 되읽으며, 열거자 이름과 섞이지 않는다
 * @details 글을 이름처럼 intern 하면 대소문자를 가리지 않는 이름 표가 `"viewer"` 를 먼저 올라온 `"Viewer"` 로 돌려준다. 변이: `_text` 를 `hashed_string` 으로 바꾸면 첫 줄이 진다.
 */
SW_TEST_CASE( ReflectionEnumInfoTest, EnumeratorTextRoundTripsBySpelling )
{
    static constexpr sw::NamedValue<int64> kArrEntry[] = {
        {  "None", 0},
        {"Viewer", 1},
        { "Count", 2},
    };
    static constexpr sw::NamedValue<int64> kArrText[] = {
        {  "none", 0},
        {"viewer", 1},
    };
    const sw::EnumInfo info = sw::EnumInfo::createFromDesc( { "TextEnum", "swtest::TextEnum", "TestTextEnum", kArrEntry, {}, nullptr, "Count", false, 1, false, nullptr, 0, kArrText } );

    SW_EXPECT_TRUE( sw::string_view( info.findTextByValue( 1 ) ) == "viewer" );
    SW_EXPECT_TRUE( sw::string_view( info.findTextByValue( 0 ) ) == "none" );
    SW_EXPECT_TRUE( info.findTextByValue( 2 ) == nullptr ); // 끝 표식 · 선언 밖 값은 글이 없다
    SW_EXPECT_TRUE( sw::string_view( info.getCStringByValue( 1 ) ) == "Viewer" ); // 이름은 그대로다

    int64 value{ -1 };
    SW_EXPECT_TRUE( info.tryParseDeclaredText( "viewer", value ) && value == 1 );
    SW_EXPECT_TRUE( info.tryParseDeclaredText( "Viewer", value ) == false && value == 1 ); // 열거자 이름 · 다른 대소문자는 글이 아니다
    SW_EXPECT_TRUE( info.tryParse( "viewer", value ) == false && value == 1 );             // 글은 이름이 아니다

    // 글을 적지 않은 열거형은 어느 값도 글이 없다.
    const sw::EnumInfo plain = sw::EnumInfo::createFromDesc( { "PlainEnum", "swtest::PlainEnum", "TestTextEnum", kArrEntry, {}, nullptr, "Count", false, 1, false } );
    SW_EXPECT_TRUE( plain.findTextByValue( 1 ) == nullptr );
    SW_EXPECT_TRUE( plain.tryParseDeclaredText( "viewer", value ) == false );
}

/**
 * @brief [ReflectionEnumInfoTest] 열거자 값(`ENUMERATOR( Data = … )`)은 생성 코드가 등록한 표에서 열거자마다 읽힌다
 * @details 헤더에 적은 원문이 생성 코드 · 등록 · 조회를 다 지난다. 값을 적지 않은 열거형은 표가 없다.
 */
SW_TEST_CASE( ReflectionEnumInfoTest, EnumeratorDataReadsDeclaredValues )
{
    SW_EXPECT_EQUAL( 1, sw::EnumNameCache::getEnumData<sw::SampleTraits>( sw::SampleTraitType::Light )._weight );
    SW_EXPECT_EQUAL( 7, sw::EnumNameCache::getEnumData<sw::SampleTraits>( sw::SampleTraitType::Heavy )._weight );
    SW_EXPECT_TRUE( sw::string_view( sw::EnumNameCache::getEnumData<sw::SampleTraits>( sw::SampleTraitType::Light )._pText ) == "a, b" );
    SW_EXPECT_TRUE( sw::EnumNameCache::findEnumInfo<sw::SampleStatus>()->_pData == nullptr );
}

/**
 * @brief [ReflectionEnumInfoTest] `isValidValue` 는 표식(Invalid · Count)만 거절하고, `isDeclaredValue` 는 선언 밖 값도 거절한다. 비트 플래그는 선언한 비트의 조합만 받는다
 */
SW_TEST_CASE( ReflectionEnumInfoTest, ValueChecksRejectSentinelsAndUndeclaredValues )
{
    static constexpr sw::NamedValue<int64> kArrMarkedEntry[] = {
        {"Unknown", 0},
        {  "First", 1},
        { "Second", 2},
        {  "Count", 3},
    };
    const sw::EnumInfo marked = sw::EnumInfo::createFromDesc( { "MarkedEnum", "swtest::MarkedEnum", "TestValueCheck", kArrMarkedEntry, {}, "Unknown", "Count", false, 1, false } );
    SW_EXPECT_FALSE( marked.isValidValue( 0 ) );
    SW_EXPECT_TRUE( marked.isValidValue( 1 ) );
    SW_EXPECT_FALSE( marked.isValidValue( 3 ) );
    SW_EXPECT_FALSE( marked.isValidValue( 9 ) );
    SW_EXPECT_FALSE( marked.isDeclaredValue( 0 ) );
    SW_EXPECT_TRUE( marked.isDeclaredValue( 2 ) );
    SW_EXPECT_FALSE( marked.isDeclaredValue( 3 ) );

    static constexpr sw::NamedValue<int64> kArrPlainEntry[] = {
        {"Zero", 0},
        {"Five", 5},
    };
    const sw::EnumInfo plain = sw::EnumInfo::createFromDesc( { "PlainEnum", "swtest::PlainEnum", "TestValueCheck", kArrPlainEntry, {}, nullptr, nullptr, false, 1, false } );
    SW_EXPECT_TRUE( plain.isValidValue( 9 ) ); // 표식이 없으면 거절할 것이 없다
    SW_EXPECT_TRUE( plain.isDeclaredValue( 5 ) );
    SW_EXPECT_FALSE( plain.isDeclaredValue( 3 ) );
    SW_EXPECT_FALSE( plain.isDeclaredValue( 9 ) );

    static constexpr sw::NamedValue<int64> kArrFlagEntry[] = {
        { "Read", 1},
        {"Write", 2},
        {  "Run", 4},
    };
    const sw::EnumInfo flags = sw::EnumInfo::createFromDesc( { "FlagEnum", "swtest::FlagEnum", "TestValueCheck", kArrFlagEntry, {}, nullptr, nullptr, true, 1, false } );
    SW_EXPECT_TRUE( flags.isDeclaredValue( 0 ) );
    SW_EXPECT_TRUE( flags.isDeclaredValue( 5 ) );
    SW_EXPECT_FALSE( flags.isDeclaredValue( 8 ) );
    SW_EXPECT_FALSE( flags.isDeclaredValue( 9 ) ); // 아는 비트에 모르는 비트가 섞였다
}

/**
 * @brief [ReflectionEnumInfoTest] 칸이 묶어 둔 형식(`PropertyValueBindings`)은 모듈이 내려가면 옛 열거를 내주지 않고, 다시 오르면 새 판으로 묶인다
 */
SW_TEST_CASE( ReflectionEnumInfoTest, PropertyValueBindingsFollowModuleUnload )
{
    sw::TypeRegistry&               registry = sw::engine::EngineScopeUtil::getSubsystem<sw::TypeRegistry>();
    const ScopedTestModule          scopedModule( "TestValueBinding" );
    const sw::hashed_string         fullyQualifiedName( "swtest::BoundEnum" );
    const sw::PropertyValueBindings bindings{};
    sw::TypeRegistryTestAccess::registerEnum( registry, makeTestEnum( "swtest::BoundEnum", "TestValueBinding", {
                                                                                                                   { "A0", 0 }
    } ) );
    const sw::EnumInfo* pFirst = registry.findEnum( fullyQualifiedName );
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_EXPECT_TRUE( bindings._value.resolve( fullyQualifiedName, registry )._pEnum == pFirst );
    SW_EXPECT_TRUE( bindings._value.resolve( fullyQualifiedName, registry )._pEnum == pFirst ); // 묶은 답

    registry.unregisterTypesByModule( "TestValueBinding" );
    SW_EXPECT_NULL( bindings._value.resolve( fullyQualifiedName, registry )._pEnum );

    sw::TypeRegistryTestAccess::registerEnum( registry, makeTestEnum( "swtest::BoundEnum", "TestValueBinding", {
                                                                                                                   {"A0", 0},
                                                                                                                   {"A1", 1}
    } ) );
    const sw::EnumInfo* pSecond = registry.findEnum( fullyQualifiedName );
    SW_REQUIRE_NOT_NULL( pSecond );
    SW_EXPECT_TRUE( bindings._value.resolve( fullyQualifiedName, registry )._pEnum == pSecond );
}

/**
 * @brief [ReflectionEnumInfoTest] 끝 열거자 `Count` 는 `ENUM( Count = … )` 없이 개수 표식이다
 */
SW_TEST_CASE( ReflectionEnumInfoTest, TrailingCountIsTheCountSentinel )
{
    const sw::EnumInfo* pInfo = findEnum( "sw::TestTrailingCountEnum" );
    SW_REQUIRE_NOT_NULL( pInfo );
    SW_EXPECT_TRUE( pInfo->_bHasCount != SW_FALSE );
    SW_EXPECT_EQUAL( static_cast<int64>( sw::TestTrailingCountEnum::Count ), pInfo->_countValue );
    SW_EXPECT_EQUAL( size_t( 3 ), pInfo->_listEnumerator.size() );
    SW_EXPECT_TRUE( pInfo->_listEnumerator[2]._name == sw::hashed_string( "Gamma" ) );
    SW_EXPECT_EQUAL( size_t( 3 ), pInfo->_listDenseName.size() );
    SW_EXPECT_TRUE( pInfo->getCStringByValue( static_cast<int64>( sw::TestTrailingCountEnum::Count ) ) == nullptr );
    SW_EXPECT_EQUAL( sw::kEnumCount<sw::TestTrailingCountEnum>, pInfo->_listEnumerator.size() ); // Core EnumArray 와 같은 개수
}

/**
 * @brief [ReflectionEnumInfoTest] 반사하지 않는 클래스의 private 열거도 이름 ↔ 값이 왕복한다
 */
SW_TEST_CASE( ReflectionEnumInfoTest, PrivateEnumInAnUnreflectedOwnerIsRegistered )
{
    SW_EXPECT_EQUAL( sw::string_view( "Cold" ), sw::string_view( sw::HiddenTypeOwner::getColdName() ) );
    SW_EXPECT_TRUE( sw::HiddenTypeOwner::isHotParsed() );
    SW_EXPECT_NOT_NULL( findEnum( "HiddenTypeOwner::Heat" ) );
}

/**
 * @brief [ReflectionEnumInfoTest] 서로 다른 두 형식의 클래스 안 `Type` 는 `바깥::Type` 로 올라 겹치지 않고, 칸의 형식 글 · 직렬화가 각자의 열거를 찾는다
 */
SW_TEST_CASE( ReflectionEnumInfoTest, NestedEnumsWithTheSameLeafNameStayApart )
{
    SW_EXPECT_EQUAL( sw::string_view( "Green" ), sw::string_view( sw::EnumNameCache::getEnumName( sw::NestedTypeLight::Type::Green ) ) );
    SW_EXPECT_EQUAL( sw::string_view( "Open" ), sw::string_view( sw::EnumNameCache::getEnumName( sw::NestedTypeDoor::Type::Open ) ) );
    SW_EXPECT_TRUE( sw::EnumNameCache::tryParseEnum<sw::NestedTypeLight::Type>( "Red" ) == sw::NestedTypeLight::Type::Red );
    SW_EXPECT_FALSE( sw::EnumNameCache::tryParseEnum<sw::NestedTypeLight::Type>( "Open" ).has_value() );
    SW_EXPECT_NULL( findEnum( "Type" ) ); // 잎 이름은 올리지 않는다

    const sw::TypeInfo* pLightType = sw::NestedTypeLight::StaticType();
    const sw::TypeInfo* pDoorType = sw::NestedTypeDoor::StaticType();
    for ( const auto& [pType, pEnumName] : { sw::make_pair( pLightType, "NestedTypeLight::Type" ), sw::make_pair( pDoorType, "NestedTypeDoor::Type" ) } )
    {
        const sw::PropertyInfo* pProperty = pType->findProperty( "_type" );
        SW_REQUIRE_NOT_NULL( pProperty );
        SW_EXPECT_EQUAL( sw::string( pEnumName ), sw::string( pProperty->_typeName.c_str() ) );
        SW_EXPECT_TRUE( findEnum( pProperty->_typeName.c_str() ) == findEnum( pEnumName ) );
        SW_EXPECT_NOT_NULL( findEnum( pEnumName ) );
    }

    sw::NestedTypeLight light;
    light._type     = sw::NestedTypeLight::Type::Green;
    light._listType = { sw::NestedTypeLight::Type::Red, sw::NestedTypeLight::Type::Off };
    light._mapTypeCount[sw::NestedTypeLight::Type::Red] = 3;
    const sw::expected<sw::string> lightSerialized = sw::JSONSerializer::serialize( &light, *pLightType );
    SW_REQUIRE_TRUE( lightSerialized.has_value() );
    const sw::string& lightText = *lightSerialized;
    SW_EXPECT_TRUE_MSG( lightText.find( "Green" ) != sw::string::npos, lightText.c_str() );
    sw::NestedTypeLight loadedLight;
    SW_EXPECT_TRUE( sw::JSONSerializer::deserialize( &loadedLight, *pLightType, lightText ).isRead() );
    SW_EXPECT_TRUE( loadedLight._type == light._type );
    SW_EXPECT_TRUE( loadedLight._listType == light._listType );
    SW_EXPECT_EQUAL( 3, loadedLight._mapTypeCount[sw::NestedTypeLight::Type::Red] );

    sw::NestedTypeDoor door;
    door._type                = sw::NestedTypeDoor::Type::Open;
    door._listType            = { sw::NestedTypeDoor::Type::Open, sw::NestedTypeDoor::Type::Shut };
    const sw::string doorText = sw::XMLSerializer::serialize( &door, *pDoorType );
    SW_EXPECT_TRUE_MSG( doorText.find( "Open" ) != sw::string::npos, doorText.c_str() );
    sw::NestedTypeDoor loadedDoor;
    SW_EXPECT_TRUE( sw::XMLSerializer::deserialize( &loadedDoor, *pDoorType, doorText ).isRead() );
    SW_EXPECT_TRUE( loadedDoor._type == door._type );
    SW_EXPECT_TRUE( loadedDoor._listType == door._listType );
}

/**
 * @brief [ReflectionEnumBitFlagTest] 플래그 글은 단일 비트 이름만 쓴다 — 조합 열거자는 풀어 적고, 단일 비트 이름이 없는 비트만 조합 이름으로 적는다
 */
SW_TEST_CASE( ReflectionEnumBitFlagTest, FlagTextUsesSingleBitNames )
{
    const sw::EnumInfo* pInfo = findEnum( "sw::TestCompositeFlag" );
    SW_REQUIRE_NOT_NULL( pInfo );

    const sw::string allText{ pInfo->getFlagsStringByValue( 0x07 ) };
    for ( const utf8* pName : { "Red", "Green", "Blue" } )
    {
        SW_EXPECT_TRUE_MSG( allText.find( pName ) != sw::string::npos, pName );
    }
    SW_EXPECT_TRUE( allText.find( "All" ) == sw::string::npos );
    SW_EXPECT_TRUE( allText.find( "Cyan" ) == sw::string::npos );
    SW_EXPECT_EQUAL( sw::string( "Pair" ), sw::string( pInfo->getFlagsStringByValue( 0x30 ) ) );

    sw::vector<sw::hashed_string> listName;
    SW_EXPECT_EQUAL( int64( 0 ), pInfo->collectFlagNames( 0x37, listName ) ); // 값을 잃지 않는다
    SW_EXPECT_EQUAL( size_t( 4 ), listName.size() );

    int64 value{ 0 };
    SW_EXPECT_TRUE( pInfo->tryParseText( allText, value ) && value == 0x07 ); // 쓴 글을 그대로 읽는다
    SW_EXPECT_TRUE( pInfo->tryParseText( "All", value ) && value == 0x07 );   // 손으로 쓴 조합 이름도 받는다
    SW_EXPECT_TRUE( pInfo->tryParseText( "Cyan | Red", value ) && value == 0x07 );
}

SW_TEST_FILE_END()
