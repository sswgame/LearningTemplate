#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Radians.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Serialization/Format/SchemaOrphanValue.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/BinarySerializer.h"
#include "Engine/Data/Serialization/Serializer/ContainerVisitor.h"
#include "Engine/Data/Serialization/Serializer/JSONSerializer.h"
#include "Engine/Data/Serialization/Serializer/ObjectReadSession.h"
#include "Engine/Data/Serialization/Serializer/PropertyConstraints.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/Serializer/SerializeReadParams.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/ReflectValueBinding.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"
#include "Framework/ScopedAllocationCount.h"
#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedAssetIndex.h"
#include "Unit/Engine/Data/Reflection/ReflectionTestSamples.h"
#include "Unit/Engine/Data/Serialization/Serializer/PinnedValueTestUtil.h"
#include "Unit/Engine/Data/Serialization/Serializer/SerializerSample.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <algorithm>

SW_TEST_FILE_BEGIN( TestPropertySerializer )

// ValueSerializerTest · PropertySerializerTest · PropertyConstraintsTest · SchemaMigrateTest · DataPathTest · JSONSerializerTest —직렬화 공통 도우미: 값 텍스트 왕복 · 범위 밖 정수 거절 · 키 철자 일치 · 모르는 이름 · 비트필드 한 칸만 쓰기 ·
// 페이로드 끝까지 읽기 · 선언 범위(경계 포함) · 선언 기본값, 판 정확 일치(옛 판은 이관하지 않고 거절) · orphan 정책(텍스트는 버리고 알림, 바이너리는 거절) ·
// 값으로만 옮기는 강제 변환(스칼라 · 다른 enum · 글 blob · 비트필드는 그 비트만) · 스크래치 인스턴스 · 기록 타입 이름 찾기, 데이터 경로 칸(읽지 않은 칸 · 앞뒤 공백 · 빈 글은 비움)(nogpu).

using namespace sw;

namespace
{
    /** @struct SchemaReadUtilTestAccess @brief `SchemaReadUtil` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SchemaReadUtilTestAccess
    {
        static constexpr const utf8* kCreateScratchInstance = "createScratchInstance";
        static constexpr const utf8* kDestroyScratchInstance = "destroyScratchInstance";
        static constexpr const utf8* kApplyPropertyTextCoerced = "applyPropertyTextCoerced";
        static constexpr const utf8* kFinishVersionedRead = "finishVersionedRead";
        static constexpr const utf8* kIsValueOnlyCoercion = "isValueOnlyCoercion";
        static constexpr const utf8* kTryCoerceBinaryPayload = "tryCoerceBinaryPayload";

        static void*           createScratchInstance( const TypeInfo& typeInfo, vector<uint8>& listStorage ) { return test::ReflectedMethod<void*( const TypeInfo&, vector<uint8>& )>::callStatic<SchemaReadUtil>( kCreateScratchInstance, typeInfo, listStorage ); }
        static void            destroyScratchInstance( void* pInstance, const TypeInfo& typeInfo ) { test::ReflectedMethod<void( void*, const TypeInfo& )>::callStatic<SchemaReadUtil>( kDestroyScratchInstance, pInstance, typeInfo ); }
        static bool            applyPropertyTextCoerced( const PropertyInfo& prop, MutableObjectAddress instance, string_view valueString, const SerializeContext& context ) { return test::ReflectedMethod<bool( const PropertyInfo&, MutableObjectAddress, string_view, const SerializeContext& )>::callStatic<SchemaReadUtil>( kApplyPropertyTextCoerced, prop, instance, valueString, context ); }
        static bool            finishVersionedRead( uint32 fromVersion, uint32 currentVersion, const TypeInfo& typeInfo, const vector<SchemaOrphanValue>& listOrphan, SchemaOrphanPolicy orphanPolicy ) { return test::ReflectedMethod<bool( uint32, uint32, const TypeInfo&, const vector<SchemaOrphanValue>&, SchemaOrphanPolicy )>::callStatic<SchemaReadUtil>( kFinishVersionedRead, fromVersion, currentVersion, typeInfo, listOrphan, orphanPolicy ); }
        static bool            isValueOnlyCoercion( const hashed_string& targetTypeName, const hashed_string& wireTypeName ) { return test::ReflectedMethod<bool( const hashed_string&, const hashed_string& )>::callStatic<SchemaReadUtil>( kIsValueOnlyCoercion, targetTypeName, wireTypeName ); }
        static FieldReadResult tryCoerceBinaryPayload( MutableValueAddress value, const hashed_string& targetTypeName, const uint8* pPayload, size_t payloadSize, const SerializeContext& context, const hashed_string& wireTypeName, BinaryWireVersion wireVersion = kCurrentBinaryWireVersion ) { return test::ReflectedMethod<FieldReadResult( MutableValueAddress, const hashed_string&, const uint8*, size_t, const SerializeContext&, const hashed_string&, BinaryWireVersion )>::callStatic<SchemaReadUtil>( kTryCoerceBinaryPayload, value, targetTypeName, pPayload, payloadSize, context, wireTypeName, wireVersion ); }
    };

    /** @brief 샘플 타입입니다. 코드젠이 올린 타입이라 늘 있다. */
    const TypeInfo& getSampleType()
    {
        return *SerializerSample::StaticType();
    }

    /** @brief 샘플의 프로퍼티입니다. 이름이 틀리면 테스트 결함이라 멈춘다. */
    const PropertyInfo& getSampleProperty( const utf8* pName )
    {
        const PropertyInfo* pProp = getSampleType().findProperty( hashed_string( pName ) );
        if ( pProp == nullptr )
            FatalFormat::reportFatalError( "SerializerSample has no property '%#'", pName );
        return *pProp;
    }

    const SerializeContext& getContext()
    {
        return SerializeContext::getDefault( SerializePurpose::Authoring );
    }

    template <typename T>
    vector<uint8> toBytes( const T& value )
    {
        vector<uint8> bytes( sizeof( T ) );
        Memory::copy( bytes.data(), &value, sizeof( T ) );
        return bytes;
    }

    /** @brief 글 blob(`[길이 u32][바이트]`)입니다. */
    vector<uint8> makeTextBlob( string_view text )
    {
        vector<uint8> bytes;
        ByteOrderCodec::appendUint32( bytes, static_cast<uint32>( text.size() ) );
        bytes.insert( bytes.end(), text.begin(), text.end() );
        return bytes;
    }

    SchemaOrphanValue makeTextOrphan( const utf8* pWrittenName )
    {
        SchemaOrphanValue orphan;
        orphan._writtenName = pWrittenName;
        orphan._nameHash    = static_cast<uint32>( hashed_string::computeHash( string_view{ pWrittenName } ) );
        orphan._text        = "1";
        return orphan;
    }

    /** @brief 스크래치 파괴가 형식의 파괴 함수를 몇 번 불렀는지 셉니다(`SchemaMigrateTest.ScratchLifetimeIsPaired`). */
    struct XScratchDestroyCounter
    {
        static inline int32 s_count = 0;

        static void destroy( void* pInstance )
        {
            ++s_count;
            std::destroy_at( static_cast<SerializerSample*>( pInstance ) );
        }
    };

    template <typename TName, typename = void>
    struct XCanReportAs : std::false_type
    {
    };
    template <typename TName>
    struct XCanReportAs<TName, std::void_t<decltype( SerializeReadParams().reportAs( std::declval<TName>() ) )>> : std::true_type
    {
    };
} // namespace

/** @brief [ValueSerializerTest] 값 하나를 글로 쓰고 다시 읽으면 같은 값이고, 읽지 못하는 글은 값을 그대로 둔다 */
SW_TEST_CASE( ValueSerializerTest, ValueTextRoundTripsAndBadTextKeepsTheValue )
{
    int32 count = 42;
    SW_EXPECT_EQUAL( string( "42" ), ValueSerializer::formatValueText( ValueAddress{ &count }, hashed_string( "int32" ), getContext() ) );
    int32 parsed = 0;
    SW_REQUIRE_TRUE( ValueSerializer::parseTextValue( MutableValueAddress{ &parsed }, hashed_string( "int32" ), "-17", getContext() ) );
    SW_EXPECT_EQUAL( -17, parsed );
    SW_EXPECT_FALSE( ValueSerializer::parseTextValue( MutableValueAddress{ &parsed }, hashed_string( "int32" ), "abc", getContext() ) );
    SW_EXPECT_EQUAL( -17, parsed );

    float32 ratio = 0.0f;
    SW_REQUIRE_TRUE( ValueSerializer::parseTextValue( MutableValueAddress{ &ratio }, hashed_string( "float32" ), "0.25", getContext() ) );
    SW_EXPECT_NEAR( 0.25f, ratio, 1e-6 );
    string name;
    SW_REQUIRE_TRUE( ValueSerializer::parseTextValue( MutableValueAddress{ &name }, hashed_string( "string" ), "Orc Chief", getContext() ) );
    SW_EXPECT_EQUAL( string( "Orc Chief" ), name );
}

/** @brief [ValueSerializerTest] 큰따옴표로 감싼 글 값(JSON 글 `"BC1"`)도 쓰고 읽으면 같은 값이다 — 읽기가 따옴표 한 쌍을 벗기니 쓰기가 한 쌍을 더 씌운다 */
SW_TEST_CASE( ValueSerializerTest, QuotedStringValueRoundTrips )
{
    const string quoted = "\"BC1\"";
    const string text   = ValueSerializer::formatValueText( ValueAddress{ &quoted }, hashed_string( "string" ), getContext() );
    string       parsed;
    SW_REQUIRE_TRUE( ValueSerializer::parseTextValue( MutableValueAddress{ &parsed }, hashed_string( "string" ), text, getContext() ) );
    SW_EXPECT_EQUAL( quoted, parsed );
    const string plain = "Orc Chief";
    SW_EXPECT_EQUAL( plain, ValueSerializer::formatValueText( ValueAddress{ &plain }, hashed_string( "string" ), getContext() ) );
}

/** @brief [ValueSerializerTest] 경계 값: 좁은 정수 칸은 범위 끝까지 받고, 넘거나 음수인 글은 감지 않고 거절한다 */
SW_TEST_CASE( ValueSerializerTest, OutOfRangeIntegerTextIsRejectedNotWrapped )
{
    uint8 small = 9;
    SW_REQUIRE_TRUE( ValueSerializer::parseTextValue( MutableValueAddress{ &small }, hashed_string( "uint8" ), "255", getContext() ) );
    SW_EXPECT_EQUAL( uint8( 255 ), small );
    SW_REQUIRE_TRUE( ValueSerializer::parseTextValue( MutableValueAddress{ &small }, hashed_string( "uint8" ), "0", getContext() ) );
    SW_EXPECT_EQUAL( uint8( 0 ), small );
    SW_EXPECT_LOG( "Serialization.IntegerOutOfRange" );
    SW_EXPECT_FALSE( ValueSerializer::parseTextValue( MutableValueAddress{ &small }, hashed_string( "uint8" ), "256", getContext() ) );
    SW_EXPECT_FALSE( ValueSerializer::parseTextValue( MutableValueAddress{ &small }, hashed_string( "uint8" ), "-1", getContext() ) );
    SW_EXPECT_EQUAL( uint8( 0 ), small );
}

/** @brief [PropertySerializerTest] 키는 대소문자를 무시해 맞추고 철자가 갈리면 경고한다. 모르는 이름 해시는 목록 끝(없음)이다 */
SW_TEST_CASE( PropertySerializerTest, KeysIgnoreCaseAndUnknownNamesAreNotFound )
{
    const vector<PropertyInfo>& listProp = getSampleType()._listProperty;
    const optional<uint32>      keyIndex = PropertySerializer::findPropertyIndexByKey( listProp, "_count" );
    SW_REQUIRE_TRUE( keyIndex.has_value() );
    SW_EXPECT_TRUE( listProp[*keyIndex]._name == hashed_string( "_count" ) );
    SW_EXPECT_LOG( "Serialization.NameCaseMismatch" );
    SW_EXPECT_TRUE( PropertySerializer::findPropertyIndexByKey( listProp, "_Count" ) == keyIndex );
    SW_EXPECT_FALSE( PropertySerializer::findPropertyIndexByKey( listProp, "_missing" ).has_value() );
    const uint32 unknownHash = static_cast<uint32>( hashed_string::computeHash( string_view{ "_notAField" } ) );
    SW_EXPECT_FALSE( PropertySerializer::findPropertyIndexByNameHash( listProp, unknownHash ).has_value() );
    const optional<uint32> countIndex = PropertySerializer::findPropertyIndexByNameHash( listProp, hashed_string( "_count" ).getHash() );
    SW_REQUIRE_TRUE( countIndex.has_value() );
    SW_EXPECT_TRUE( listProp[*countIndex]._name == hashed_string( "_count" ) );
}

/**
 * @brief [PropertySerializerTest] XML · JSON 리플렉션 읽기는 대소문자만 다른 키 · 속성을 그 칸으로 읽고 경고한다. 값 글은 대소문자를 그대로 둔다
 * @details 음성 대조: 이름 찾기가 철자 그대로면 `_COUNT` 가 모르는 키라 칸이 0 으로 남는다.
 */
SW_TEST_CASE( PropertySerializerTest, ReflectionReadsCaseVariantKeysIntoTheField )
{
    SW_EXPECT_LOG( "Serialization.NameCaseMismatch" );
    SerializerSample fromJSON;
    fromJSON._count = 0;
    SW_EXPECT_TRUE( JSONSerializer::deserialize( &fromJSON, getSampleType(), R"({"_COUNT":7})" ).isRead() );
    SW_EXPECT_EQUAL( 7, fromJSON._count );

    SerializerSample fromXML;
    fromXML._count = 0;
    SW_EXPECT_TRUE( XMLSerializer::deserialize( &fromXML, getSampleType(), R"(<SerializerSample _Count="9"/>)" ).isRead() );
    SW_EXPECT_EQUAL( 9, fromXML._count );
}

/** @brief [PropertySerializerTest] 값 비교는 형식대로 견준다 — 숫자 · 글(철자까지) · 열거형 · 처리기 값 · 구조체 안의 칸 · 개수가 같은 목록의 원소가 다르면 다르다 */
SW_TEST_CASE( PropertySerializerTest, PropertyValuesCompareByType )
{
    const auto isEqualField = []( const utf8* pName, const SerializerSample& a, const SerializerSample& b )
    { return PropertySerializer::isPropertyValueEqual( getSampleProperty( pName ), ObjectAddress{ &a }, ObjectAddress{ &b }, getContext() ); };
    const SerializerSample base;
    SerializerSample       changed;
    for ( const utf8* pName : { "_count", "_ratio", "_name", "_small", "_mode", "_bFirst", "_path" } )
    {
        SW_EXPECT_TRUE_MSG( isEqualField( pName, base, changed ), pName );
    }
    changed._count  = 1;
    changed._ratio  = 0.5f;
    changed._name   = "a";
    changed._small  = 2;
    changed._mode   = SerializerSampleMode::Fast;
    changed._bFirst = 1;
    SW_REQUIRE_TRUE( PropertySerializer::applyPropertyText( getSampleProperty( "_path" ), MutableObjectAddress{ &changed }, "Game/A.xml", getContext() ) );
    for ( const utf8* pName : { "_count", "_ratio", "_name", "_small", "_mode", "_bFirst", "_path" } )
    {
        SW_EXPECT_FALSE_MSG( isEqualField( pName, base, changed ), pName );
    }
    SerializerSample upper = changed;
    upper._name            = "A";
    SW_EXPECT_FALSE( isEqualField( "_name", changed, upper ) );

    const TypeInfo&     groupType = *SerializerSampleGroup::StaticType();
    const PropertyInfo* pList     = groupType.findProperty( hashed_string( "_listText" ) );
    const PropertyInfo* pPart     = groupType.findProperty( hashed_string( "_part" ) );
    SW_REQUIRE_NOT_NULL( pList );
    SW_REQUIRE_NOT_NULL( pPart );
    SerializerSampleGroup left;
    left._listText = { "a", "b" };
    SerializerSampleGroup right{ left };
    SW_EXPECT_TRUE( PropertySerializer::isPropertyValueEqual( *pList, ObjectAddress{ &left }, ObjectAddress{ &right }, getContext() ) );
    SW_EXPECT_TRUE( PropertySerializer::isPropertyValueEqual( *pPart, ObjectAddress{ &left }, ObjectAddress{ &right }, getContext() ) );
    right._listText[1] = "c"; // 개수는 같다
    right._part._extra = 2.0f;
    SW_EXPECT_FALSE( PropertySerializer::isPropertyValueEqual( *pList, ObjectAddress{ &left }, ObjectAddress{ &right }, getContext() ) );
    SW_EXPECT_FALSE( PropertySerializer::isPropertyValueEqual( *pPart, ObjectAddress{ &left }, ObjectAddress{ &right }, getContext() ) );
    right._listText = { "a" };
    SW_EXPECT_FALSE( PropertySerializer::isPropertyValueEqual( *pList, ObjectAddress{ &left }, ObjectAddress{ &right }, getContext() ) );
}

/** @brief [PropertySerializerTest] 비트필드 하나를 글로 쓰거나 옮겨도 같은 바이트의 이웃 비트는 그대로이고, 불리언이 아닌 글은 거절한다 */
SW_TEST_CASE( PropertySerializerTest, BitFieldHelpersTouchOnlyTheirOwnBit )
{
    const PropertyInfo& first  = getSampleProperty( "_bFirst" );
    const PropertyInfo& second = getSampleProperty( "_bSecond" );
    SerializerSample    sample;
    sample._bFirst = 1;
    SW_REQUIRE_TRUE( PropertySerializer::applyPropertyText( second, MutableObjectAddress{ &sample }, "true", getContext() ) );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( sample._bFirst ) );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( sample._bSecond ) );
    SW_EXPECT_FALSE( PropertySerializer::applyPropertyText( second, MutableObjectAddress{ &sample }, "maybe", getContext() ) );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( sample._bSecond ) );
    SW_EXPECT_EQUAL( string( "true" ), PropertySerializer::formatPropertyText( first, ObjectAddress{ &sample }, getContext() ) );

    SerializerSample target;
    target._bSecond = 1;
    SW_EXPECT_FALSE( PropertySerializer::isPropertyValueEqual( first, ObjectAddress{ &sample }, ObjectAddress{ &target }, getContext() ) );
    SW_REQUIRE_TRUE( PropertySerializer::copyPropertyValue( first, ObjectAddress{ &sample }, MutableObjectAddress{ &target }, getContext() ) );
    SW_EXPECT_TRUE( PropertySerializer::isPropertyValueEqual( first, ObjectAddress{ &sample }, ObjectAddress{ &target }, getContext() ) );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( target._bFirst ) );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( target._bSecond ) ); // 이웃 비트는 옮기지 않았다

    SerializerSample cleared;
    cleared._bSecond = 1;
    SW_REQUIRE_TRUE( SchemaReadUtilTestAccess::applyPropertyTextCoerced( first, MutableObjectAddress{ &cleared }, "1", getContext() ) );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( cleared._bFirst ) );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( cleared._bSecond ) );
}

/** @brief [PropertySerializerTest] 저작 칸 복사는 선언된 설정을 값 · 글 · 비트필드째 옮긴다 — 서버가 세운 사본 몸이 씬 원본의 설정을 받는 길이다 */
SW_TEST_CASE( PropertySerializerTest, AuthoredPropertiesCopyEverySetting )
{
    SerializerSample source;
    source._count   = 42;
    source._name    = "copied";
    source._mode    = SerializerSampleMode::Fast;
    source._bSecond = 1;
    SerializerSample target;
    target._bFirst = 1;
    SW_REQUIRE_TRUE( PropertySerializer::copyAuthoredProperties( getSampleType(), ObjectAddress{ &source }, MutableObjectAddress{ &target } ) );
    SW_EXPECT_EQUAL( 42, target._count );
    SW_EXPECT_EQUAL( string( "copied" ), target._name );
    SW_EXPECT_TRUE( target._mode == SerializerSampleMode::Fast );
    SW_EXPECT_EQUAL( 0, static_cast<int32>( target._bFirst ) ); // 원본의 비트도 설정이다 — 꺼진 값이 옮겨진다
    SW_EXPECT_EQUAL( 1, static_cast<int32>( target._bSecond ) );

    // 실행 중 값(NoSave · RuntimeState)은 설정이 아니라 사본의 것으로 남는다.
    PurposePlainSample stateSource;
    stateSource._plain     = 3;
    stateSource._transient = 4;
    stateSource._runtime   = 5;
    PurposePlainSample stateTarget;
    SW_REQUIRE_TRUE( PropertySerializer::copyAuthoredProperties( *PurposePlainSample::StaticType(), ObjectAddress{ &stateSource }, MutableObjectAddress{ &stateTarget } ) );
    SW_EXPECT_EQUAL( 3, stateTarget._plain );
    SW_EXPECT_EQUAL( 0, stateTarget._transient );
    SW_EXPECT_EQUAL( 0, stateTarget._runtime );
}

/** @brief [ValueSerializerTest] 바이너리 실수 칸은 NaN · 무한대를 거절하고 값 · 위치를 그대로 둔다 — 텍스트 읽기 · `Archive` 와 같은 규칙이다 */
SW_TEST_CASE( ValueSerializerTest, BinaryFloatRefusesNonFinite )
{
    const SerializeContext::BinaryReadFunction* pReadFloat  = getContext().findBinaryReader( hashed_string( "float32" ) );
    const SerializeContext::BinaryReadFunction* pReadDouble = getContext().findBinaryReader( hashed_string( "float64" ) );
    SW_REQUIRE_NOT_NULL( pReadFloat );
    SW_REQUIRE_NOT_NULL( pReadDouble );

    const uint32 arrFloatBits[] = { 0x7FC00000u, 0x7F800000u, 0xFF800000u };
    for ( const uint32 bits : arrFloatBits )
    {
        vector<uint8> bytes;
        ByteOrderCodec::appendUint32( bytes, bits );
        float32 value  = 1.0f;
        size_t  offset = 0;
        SW_EXPECT_FALSE( ( *pReadFloat )( &value, bytes.data(), bytes.size(), offset ) );
        SW_EXPECT_EQUAL( 1.0f, value );
        SW_EXPECT_EQUAL( size_t{ 0 }, offset );
    }
    vector<uint8> nanDouble;
    ByteOrderCodec::appendUint64( nanDouble, 0x7FF8000000000000ull );
    float64 doubleValue = 1.0;
    size_t  offset      = 0;
    SW_EXPECT_FALSE( ( *pReadDouble )( &doubleValue, nanDouble.data(), nanDouble.size(), offset ) );
    SW_EXPECT_EQUAL( 1.0, doubleValue );

    // `Radians` 는 실수형이 아니라 Layout `angle` 갈래로 거른다
    const SerializeContext::BinaryReadFunction* pReadAngle = getContext().findBinaryReader( hashed_string( "Radians" ) );
    SW_REQUIRE_NOT_NULL( pReadAngle );
    for ( const uint32 bits : arrFloatBits )
    {
        vector<uint8> bytes;
        ByteOrderCodec::appendUint32( bytes, bits );
        Radians angle       = Radians::fromRadians( 1.0f );
        size_t  angleOffset = 0;
        SW_EXPECT_FALSE( ( *pReadAngle )( &angle, bytes.data(), bytes.size(), angleOffset ) );
        SW_EXPECT_TRUE( angle == Radians::fromRadians( 1.0f ) );
        SW_EXPECT_EQUAL( size_t{ 0 }, angleOffset );
    }

    vector<uint8> finite;
    ByteOrderCodec::appendFloat32( finite, 2.5f );
    float32 value = 0.0f;
    offset        = 0;
    SW_EXPECT_TRUE( ( *pReadFloat )( &value, finite.data(), finite.size(), offset ) );
    SW_EXPECT_EQUAL( 2.5f, value );
    SW_EXPECT_EQUAL( size_t{ 4 }, offset );
}

/** @brief [PropertySerializerTest] 프로퍼티 바이너리는 끝까지 읽어야 Read 다 — 남는 바이트 · 잘린 바이트는 이 필드만 실패이고 값은 그대로다 */
SW_TEST_CASE( PropertySerializerTest, PropertyBinaryMustBeReadToTheEnd )
{
    const PropertyInfo& nameProp = getSampleProperty( "_name" );
    SerializerSample    source;
    source._name = "payload";
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( PropertySerializer::writePropertyBinary( nameProp, ObjectAddress{ &source }, bytes, getContext() ) );

    SerializerSample target;
    SW_EXPECT_TRUE( PropertySerializer::applyPropertyBinary( nameProp, MutableObjectAddress{ &target }, bytes.data(), bytes.size(), getContext() ) == FieldReadResult::Read );
    SW_EXPECT_EQUAL( string( "payload" ), target._name );

    SerializerSample trailing;
    vector<uint8>    trailingBytes = bytes;
    trailingBytes.push_back( 0 );
    SW_EXPECT_TRUE( PropertySerializer::applyPropertyBinary( nameProp, MutableObjectAddress{ &trailing }, trailingBytes.data(), trailingBytes.size(), getContext() ) ==
                    FieldReadResult::FieldFailed );
    SerializerSample truncated;
    truncated._name = "before";
    SW_EXPECT_TRUE( PropertySerializer::applyPropertyBinary( nameProp, MutableObjectAddress{ &truncated }, bytes.data(), bytes.size() - 1, getContext() ) ==
                    FieldReadResult::FieldFailed );
    SW_EXPECT_EQUAL( string( "before" ), truncated._name );

    SW_EXPECT_TRUE( ValueSerializer::hasBinaryValueCodec( hashed_string( "int32" ), getContext() ) );
    SW_EXPECT_FALSE( ValueSerializer::hasBinaryValueCodec( hashed_string( "ValueSerializerTest.NoSuchType" ), getContext() ) );
    vector<uint8> nothing;
    int32         value = 3;
    SW_EXPECT_FALSE( ValueSerializer::serializeValueBinary( ValueAddress{ &value }, hashed_string( "ValueSerializerTest.NoSuchType" ), nothing, getContext() ) );
    SW_EXPECT_TRUE( nothing.empty() ); // 실패한 쓰기는 0 바이트를 남기지 않는다
}

/** @brief [PropertyConstraintsTest] 선언 범위는 경계를 포함하고, 넘으면 칸마다 오류 한 줄과 함께 거절한다 */
SW_TEST_CASE( PropertyConstraintsTest, DeclaredRangeIsInclusiveAndViolationsAreListed )
{
    SerializerSample sample;
    sample._count = 0;
    SW_EXPECT_TRUE( PropertyConstraints::isWithinDeclaredRanges( getSampleType(), ObjectAddress{ &sample } ) );
    sample._count = 100;
    SW_EXPECT_TRUE( PropertyConstraints::isWithinDeclaredRanges( getSampleType(), ObjectAddress{ &sample } ) );

    sample._count = 101;
    vector<string> listError;
    PropertyConstraints::collectRangeErrors( getSampleType(), ObjectAddress{ &sample }, "", listError );
    SW_REQUIRE_EQUAL( size_t( 1 ), listError.size() );
    SW_EXPECT_TRUE( listError[0].find( "_count" ) != string::npos );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_FALSE( PropertyConstraints::isWithinDeclaredRanges( getSampleType(), ObjectAddress{ &sample } ) );
}

/** @brief [PropertySerializerTest] 글 형식이 적지 않은 칸은 optional 만 비우고 나머지는 지금 값 그대로다 */
SW_TEST_CASE( PropertySerializerTest, MissingFieldClearsOnlyOptional )
{
    SerializerSample sample;
    sample._count = 5;
    sample._limit = 7;
    PropertySerializer::applyPropertyDefault( getSampleProperty( "_limit" ), MutableObjectAddress{ &sample } );
    PropertySerializer::applyPropertyDefault( getSampleProperty( "_count" ), MutableObjectAddress{ &sample } );
    SW_EXPECT_FALSE( sample._limit.has_value() );
    SW_EXPECT_EQUAL( 5, sample._count );
}

/** @brief [SchemaMigrateTest] 판은 정확히 같아야 한다 — 옛 판(앞선 빌드의 데이터)은 이관하지 않고 거절하며, 오류에 텍스트 orphan 의 적힌 이름이 실린다 */
SW_TEST_CASE( SchemaMigrateTest, AnotherVersionIsRejectedWithoutMigration )
{
    const vector<SchemaOrphanValue> listOrphan{ makeTextOrphan( "_oldName" ) };
    SW_EXPECT_LOG( "Schema.VersionMismatch" );
    SW_EXPECT_FALSE( SchemaReadUtilTestAccess::finishVersionedRead( 1, 2, getSampleType(), listOrphan, SchemaOrphanPolicy::Ignore ) );
    SW_EXPECT_FALSE( SchemaReadUtilTestAccess::finishVersionedRead( 3, 2, getSampleType(), {}, SchemaOrphanPolicy::Ignore ) ); // 앞선 판도 받지 않는다
    SW_EXPECT_TRUE( SchemaReadUtilTestAccess::finishVersionedRead( 2, 2, getSampleType(), {}, SchemaOrphanPolicy::Reject ) );
}

/** @brief [SchemaMigrateTest] 판이 같을 때 orphan 은 정책을 따른다 — 텍스트(Ignore)는 버리고 한 번 알리고, 바이너리(Reject)는 하나라도 있으면 거절한다 */
SW_TEST_CASE( SchemaMigrateTest, OrphanPolicyDropsWithAWarningOrRejects )
{
    const vector<SchemaOrphanValue> listOrphan{ makeTextOrphan( "_typo" ), makeTextOrphan( "_typo" ), makeTextOrphan( "_gone" ) };
    SW_EXPECT_LOG( "Schema.FieldsDropped" );
    SW_EXPECT_LOG( "Schema.OrphansRejected" );
    SW_EXPECT_TRUE( SchemaReadUtilTestAccess::finishVersionedRead( 0, 0, getSampleType(), listOrphan, SchemaOrphanPolicy::Ignore ) );
    SW_EXPECT_FALSE( SchemaReadUtilTestAccess::finishVersionedRead( 0, 0, getSampleType(), listOrphan, SchemaOrphanPolicy::Reject ) );
}

/**
 * @brief [SchemaMigrateTest] 모르는 이름이 많은 문서도 경고 한 줄로 끝난다 — 이름 집합은 해시 표라 수만 개도 선형 탐색을 되풀이하지 않고, 로그는 앞 몇 개와 남은 수만 적는다
 * @details 모르는 이름마다 지난 이름 목록을 훑으면 n 개에 O(n²) 이고, 이름을 모두 이은 로그 한 줄이 문서만큼 커진다.
 */
SW_TEST_CASE( SchemaMigrateTest, ManyDroppedNamesWarnOnceInBoundedText )
{
    vector<SchemaOrphanValue> listOrphan;
    for ( uint32 index = 0; index < 20000; ++index )
    {
        StringBuilder<constant::buffer::kMax64> name;
        name.appendFormat( "_flood%#", index % 10000 ); // 같은 이름이 두 번씩 온다
        listOrphan.push_back( SchemaOrphanValue::makeUnknownName( name.view(), nullptr, "1" ) );
    }
    SW_EXPECT_LOG( "Schema.FieldsDropped" );
    SW_EXPECT_TRUE( SchemaReadUtilTestAccess::finishVersionedRead( 0, 0, getSampleType(), listOrphan, SchemaOrphanPolicy::Ignore ) );
}

/** @brief [SchemaMigrateTest] JSON 읽기: 모르는 키와 틀린 형식의 값은 넘기고 아는 칸은 읽는다. 틀린 칸은 읽기 전 값으로 남고, 옛 판 문서는 거절한다 */
SW_TEST_CASE( SchemaMigrateTest, JSONReadSkipsUnknownKeysAndWrongTypesAndRejectsAnotherVersion )
{
    SerializerSample sample;
    sample._ratio = 0.5f;
    SW_EXPECT_LOG( "Schema.FieldsDropped" );
    SW_REQUIRE_TRUE( JSONSerializer::deserialize( &sample, getSampleType(), R"({"_schemaVersion":3,"_count":12,"_unknownKey":1,"_ratio":"abc"})", SerializeReadParams::versioned( 3, ReadStrictness::Soft ) ).isRead() );
    SW_EXPECT_EQUAL( 12, sample._count );
    SW_EXPECT_NEAR( 0.5f, sample._ratio, 1e-6 ); // 읽지 못한 칸은 읽기 전 값

    SerializerSample old;
    SW_EXPECT_LOG( "Schema.VersionMismatch" );
    SW_EXPECT_FALSE( JSONSerializer::deserialize( &old, getSampleType(), R"({"_schemaVersion":2,"_count":12})", SerializeReadParams::versioned( 3, ReadStrictness::Soft ) ).isRead() );
}

/** @brief [SchemaMigrateTest] 바이너리 읽기는 같은 빌드의 산출물만 받는다 — 판이 다르면 거절하고, 같으면 왕복한다 */
SW_TEST_CASE( SchemaMigrateTest, BinaryVersionedReadAcceptsOnlyTheSameVersion )
{
    SerializerSample source;
    source._count = 33;
    source._name  = "bin";
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( BinarySerializer::serialize( &source, getSampleType(), bytes, SerializeWriteParams::versioned( 5 ), getContext() ) );
    SerializerSample target;
    SW_REQUIRE_TRUE( BinarySerializer::deserialize( &target, getSampleType(), bytes.data(), bytes.size(), SerializeReadParams::versioned( 5, ReadStrictness::Soft ) ).isRead() );
    SW_EXPECT_EQUAL( 33, target._count );
    SW_EXPECT_EQUAL( string( "bin" ), target._name );

    SerializerSample other;
    SW_EXPECT_LOG( "Schema.VersionMismatch" );
    SW_EXPECT_FALSE( BinarySerializer::deserialize( &other, getSampleType(), bytes.data(), bytes.size(), SerializeReadParams::versioned( 6, ReadStrictness::Soft ) ).isRead() );
    SW_EXPECT_EQUAL( 0, other._count );
}

/**
 * @brief [SchemaMigrateTest] 바이너리 쓰기 입구의 버전 머리는 본문 앞의 uint32 하나다 — 세이브 · 레코드 · 버스 바이트가 모드 인자로 옮겨도 그대로인지 고정한다.
 *        엄격 판 읽기는 다른 판을 본문을 읽기 전에 `VersionMismatch` 로 가르고 읽은 판을 돌려준다(혼합 빌드 코덱이 쓴다).
 */
SW_TEST_CASE( SchemaMigrateTest, BinaryVersionHeaderPrefixesThePlainStream )
{
    SerializerSample source;
    source._count = 7;
    source._name  = "layout";
    vector<uint8> plain;
    vector<uint8> versioned;
    SW_REQUIRE_TRUE( BinarySerializer::serialize( &source, getSampleType(), plain, {}, getContext() ) );
    SW_REQUIRE_TRUE( BinarySerializer::serialize( &source, getSampleType(), versioned, SerializeWriteParams::versioned( 9 ), getContext() ) );
    SW_REQUIRE_TRUE( versioned.size() == plain.size() + sizeof( uint32 ) );
    const uint32 header = static_cast<uint32>( versioned[0] ) | ( static_cast<uint32>( versioned[1] ) << 8 ) | ( static_cast<uint32>( versioned[2] ) << 16 ) |
                          ( static_cast<uint32>( versioned[3] ) << 24 );
    SW_EXPECT_EQUAL( 9u, header );
    SW_EXPECT_TRUE( std::equal( plain.begin(), plain.end(), versioned.begin() + sizeof( uint32 ) ) );

    SerializerSample    strict;
    const SerializeRead read = BinarySerializer::deserialize( &strict, getSampleType(), versioned.data(), versioned.size(), SerializeReadParams::versioned( 9, ReadStrictness::Strict ) );
    SW_EXPECT_TRUE( read.isRead() );
    SW_EXPECT_EQUAL( 9u, read._readVersion );
    SW_EXPECT_EQUAL( 7, strict._count );

    SerializerSample    mismatch;
    const SerializeRead other = BinarySerializer::deserialize( &mismatch, getSampleType(), versioned.data(), versioned.size(), SerializeReadParams::versioned( 8, ReadStrictness::Strict ) );
    SW_EXPECT_TRUE( other._result == SerializeReadResult::VersionMismatch );
    SW_EXPECT_EQUAL( 9u, other._readVersion );
    SW_EXPECT_EQUAL( 0, mismatch._count );
}

/** @brief [SchemaMigrateTest] 아카이브의 판 읽기는 판이 다르면 대상을 건드리지 않는다 — 읽은 판을 출력 인자로 받지 않고, 거절은 본문을 읽기 전이다 */
SW_TEST_CASE( SchemaMigrateTest, ArchiveVersionedReadLeavesTheTargetOnVersionMismatch )
{
    SerializerSample source;
    source._count = 33;
    source._name  = "bin";
    Archive written;
    SW_REQUIRE_TRUE( BinarySerializer::serialize( &source, getSampleType(), written, SerializeWriteParams::versioned( 5 ), getContext() ) );

    SerializerSample target;
    target._count = 7;
    target._name  = "kept";
    Archive mismatched( written.getData(), written.getSize() );
    SW_EXPECT_LOG( "Schema.VersionMismatch" );
    SW_EXPECT_FALSE( BinarySerializer::deserialize( &target, getSampleType(), mismatched, SerializeReadParams::versioned( 6, ReadStrictness::Soft ), getContext() ).isRead() );
    SW_EXPECT_EQUAL( 7, target._count );
    SW_EXPECT_EQUAL( string( "kept" ), target._name );

    Archive matched( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( BinarySerializer::deserialize( &target, getSampleType(), matched, SerializeReadParams::versioned( 5, ReadStrictness::Soft ), getContext() ).isRead() );
    SW_EXPECT_EQUAL( 33, target._count );
    SW_EXPECT_EQUAL( string( "bin" ), target._name );
}

/** @brief [SchemaMigrateTest] 값으로만 옮기는 쌍: 기록 타입을 아는 스칼라 → 다른 스칼라 · 글, 다른 enum → 이름. 같은 타입 · 모르는 기록 타입 · 글 → 수는 아니다 */
SW_TEST_CASE( SchemaMigrateTest, ValueOnlyCoercionPairs )
{
    const hashed_string modeType = getSampleProperty( "_mode" )._typeName;
    SW_EXPECT_TRUE( SchemaReadUtilTestAccess::isValueOnlyCoercion( hashed_string( "int32" ), hashed_string( "float32" ) ) );
    SW_EXPECT_TRUE( SchemaReadUtilTestAccess::isValueOnlyCoercion( hashed_string( "string" ), hashed_string( "int32" ) ) );
    SW_EXPECT_TRUE( SchemaReadUtilTestAccess::isValueOnlyCoercion( hashed_string( "string" ), modeType ) );
    SW_EXPECT_FALSE( SchemaReadUtilTestAccess::isValueOnlyCoercion( hashed_string( "int32" ), hashed_string( "int32" ) ) );
    SW_EXPECT_FALSE( SchemaReadUtilTestAccess::isValueOnlyCoercion( hashed_string( "int32" ), hashed_string{} ) );
    SW_EXPECT_FALSE( SchemaReadUtilTestAccess::isValueOnlyCoercion( hashed_string( "int32" ), hashed_string( "string" ) ) );
    SW_EXPECT_FALSE( SchemaReadUtilTestAccess::isValueOnlyCoercion( modeType, modeType ) );
}

/** @brief [SchemaMigrateTest] 형식이 바뀐 칸: 수는 값으로 옮기고(비트 재해석 없음), 값이 맞지 않거나 크기가 틀린 페이로드는 실패이며 대상은 그대로다 */
SW_TEST_CASE( SchemaMigrateTest, CoercedBinaryPayloadMovesTheValue )
{
    const SerializeContext& context = getContext();

    const vector<uint8> hundred = toBytes( int32( 100 ) );
    float32             asFloat = 0.0f;
    SW_REQUIRE_TRUE( SchemaReadUtilTestAccess::tryCoerceBinaryPayload( MutableValueAddress{ &asFloat }, hashed_string( "float32" ), hundred.data(), hundred.size(), context, hashed_string( "int32" ) ) ==
                     FieldReadResult::Read );
    SW_EXPECT_NEAR( 100.0f, asFloat, 1e-6 );

    const vector<uint8> oneAndHalf = toBytes( 1.5f );
    string              asText;
    SW_REQUIRE_TRUE( SchemaReadUtilTestAccess::tryCoerceBinaryPayload( MutableValueAddress{ &asText }, hashed_string( "string" ), oneAndHalf.data(), oneAndHalf.size(), context, hashed_string( "float32" ) ) ==
                     FieldReadResult::Read );
    float32 reread = 0.0f;
    SW_REQUIRE_TRUE( ValueSerializer::parseTextValue( MutableValueAddress{ &reread }, hashed_string( "float32" ), asText, context ) );
    SW_EXPECT_NEAR( 1.5f, reread, 1e-6 ); // 비트값(1069547520)이 아니라 수

    int32 asInt = -9;
    SW_EXPECT_TRUE( SchemaReadUtilTestAccess::tryCoerceBinaryPayload( MutableValueAddress{ &asInt }, hashed_string( "int32" ), oneAndHalf.data(), oneAndHalf.size(), context, hashed_string( "float32" ) ) ==
                    FieldReadResult::FieldFailed );
    SW_EXPECT_TRUE( SchemaReadUtilTestAccess::tryCoerceBinaryPayload( MutableValueAddress{ &asInt }, hashed_string( "int32" ), hundred.data(), 3, context, hashed_string( "float64" ) ) ==
                    FieldReadResult::FieldFailed ); // 기록 타입과 크기가 맞지 않는 손상
    SW_EXPECT_EQUAL( -9, asInt );

    const vector<uint8> textBlob = makeTextBlob( "42" );
    SW_REQUIRE_TRUE( SchemaReadUtilTestAccess::tryCoerceBinaryPayload( MutableValueAddress{ &asInt }, hashed_string( "int32" ), textBlob.data(), textBlob.size(), context, hashed_string( "string" ) ) == FieldReadResult::Read );
    SW_EXPECT_EQUAL( 42, asInt );
    SW_EXPECT_TRUE( SchemaReadUtilTestAccess::tryCoerceBinaryPayload( MutableValueAddress{ &asInt }, hashed_string( "int32" ), nullptr, 0, context, hashed_string( "int32" ) ) == FieldReadResult::FieldFailed );
}

/**
 * @brief [SchemaMigrateTest] 기록 타입을 모르는 페이로드는 옮기지 않는다 — 크기가 같은 수 · 글 칸에 비트를 재해석하거나 크기로 정수라 짐작해 글로 적지 않는다
 * @details 지운 타입의 4 바이트가 float32 칸에 비트 그대로 읽히거나(100 → 1.4e-43) 글 칸에 "100" 으로 들어가던 짐작 경로를 막는다.
 */
SW_TEST_CASE( SchemaMigrateTest, UnknownWireTypeIsNotGuessed )
{
    const SerializeContext& context = getContext();
    const vector<uint8>     hundred = toBytes( int32( 100 ) );
    float32                 asFloat = 2.0f;
    SW_EXPECT_TRUE( SchemaReadUtilTestAccess::tryCoerceBinaryPayload( MutableValueAddress{ &asFloat }, hashed_string( "float32" ), hundred.data(), hundred.size(), context, hashed_string{} ) == FieldReadResult::FieldFailed );
    SW_EXPECT_NEAR( 2.0f, asFloat, 1e-6 );
    string asText{ "kept" };
    SW_EXPECT_TRUE( SchemaReadUtilTestAccess::tryCoerceBinaryPayload( MutableValueAddress{ &asText }, hashed_string( "string" ), hundred.data(), hundred.size(), context, hashed_string{} ) == FieldReadResult::FieldFailed );
    SW_EXPECT_EQUAL( string( "kept" ), asText );
}

/** @brief [SchemaMigrateTest] 형식이 바뀐 비트필드 칸은 그 비트만 쓴다 — 같은 바이트의 이웃 비트가 지워지지 않고, 옮기지 못하면 비트도 그대로다 */
SW_TEST_CASE( SchemaMigrateTest, CoercedBitFieldWritesOnlyItsBit )
{
    const PropertyInfo& second = getSampleProperty( "_bSecond" );
    SerializerSample    sample;
    sample._bFirst = 1;

    const vector<uint8> one = toBytes( int32( 1 ) );
    SW_REQUIRE_TRUE( SchemaReadUtil::tryCoercePropertyBinary( second, MutableObjectAddress{ &sample }, one.data(), one.size(), getContext(), hashed_string( "int32" ), kCurrentBinaryWireVersion ) ==
                     FieldReadResult::Read );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( sample._bFirst ) );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( sample._bSecond ) );

    const vector<uint8> textBlob = makeTextBlob( "maybe" );
    SW_EXPECT_TRUE( SchemaReadUtil::tryCoercePropertyBinary( second, MutableObjectAddress{ &sample }, textBlob.data(), textBlob.size(), getContext(), hashed_string( "string" ),
                                                             kCurrentBinaryWireVersion ) == FieldReadResult::FieldFailed );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( sample._bFirst ) );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( sample._bSecond ) );
}

/** @brief [SchemaMigrateTest] 스크래치 인스턴스는 기본 생성된 값으로 서고(글 칸은 빈 글), 짝을 맞춰 파괴된다 */
SW_TEST_CASE( SchemaMigrateTest, ScratchInstanceStartsDefaultAndIsDestroyed )
{
    vector<uint8> listStorage;
    void*         pScratch = SchemaReadUtilTestAccess::createScratchInstance( getSampleType(), listStorage );
    SW_REQUIRE_NOT_NULL( pScratch );
    const SerializerSample& scratch = *static_cast<const SerializerSample*>( pScratch );
    SW_EXPECT_TRUE( scratch._name.empty() );
    SW_EXPECT_EQUAL( 0, static_cast<int32>( scratch._bFirst ) );
    SchemaReadUtilTestAccess::destroyScratchInstance( pScratch, getSampleType() );
}

/**
 * @brief [SchemaMigrateTest] 스크래치는 생성자와 파괴 함수가 짝으로 있을 때만 생성자로 세우고 파괴 함수로 부순다. 하나라도 없으면 둘 다 칸 단위다
 * @details 생성자만 있고 파괴 함수가 없는 형식을 생성자로 세운 뒤 칸 단위로 부수면 반사 밖 멤버가 파괴되지 않는다.
 */
SW_TEST_CASE( SchemaMigrateTest, ScratchLifetimeIsPaired )
{
    TypeInfo paired                 = getSampleType();
    paired._destroyInstance         = &XScratchDestroyCounter::destroy;
    XScratchDestroyCounter::s_count = 0;
    vector<uint8> listStorage;
    void*         pScratch = SchemaReadUtilTestAccess::createScratchInstance( paired, listStorage );
    SW_REQUIRE_NOT_NULL( pScratch );
    SchemaReadUtilTestAccess::destroyScratchInstance( pScratch, paired );
    SW_EXPECT_EQUAL( 1, XScratchDestroyCounter::s_count );

    TypeInfo unpaired         = getSampleType();
    unpaired._destroyInstance = nullptr;
    pScratch                  = SchemaReadUtilTestAccess::createScratchInstance( unpaired, listStorage );
    SW_REQUIRE_NOT_NULL( pScratch );
    SW_EXPECT_TRUE( static_cast<const SerializerSample*>( pScratch )->_name.empty() ); // 칸 단위로 세운 글 칸
    SchemaReadUtilTestAccess::destroyScratchInstance( pScratch, unpaired );
    SW_EXPECT_EQUAL( 1, XScratchDestroyCounter::s_count );
}

/** @brief [SchemaMigrateTest] 읽기 출처 이름은 살아 있는 글만 받는다 — 옵션이 글자 주소만 들어 임시 문자열은 컴파일되지 않는다(`soft` · `withUnknown` 과 같다) */
SW_TEST_CASE( SchemaMigrateTest, ReportAsRejectsTemporaryStrings )
{
    static_assert( XCanReportAs<const string&>::value, "a living string is accepted" );
    static_assert( XCanReportAs<string_view>::value, "a view is accepted" );
    static_assert( XCanReportAs<const utf8*>::value, "a literal is accepted" );
    static_assert( XCanReportAs<string>::value == false, "a temporary string would dangle" );
    SW_EXPECT_EQUAL( string_view{ "file.xml" }, SerializeReadParams().reportAs( "file.xml" ).getSourceName() );
}

/** @brief [SchemaMigrateTest] 다른 enum 으로 적힌 값은 열거자 이름으로 옮긴다 — 글 칸은 이름을 받고, 이름 해시가 수로 읽히지 않는다 */
SW_TEST_CASE( SchemaMigrateTest, EnumOfAnotherTypeMovesByEnumeratorName )
{
    const hashed_string        modeType = getSampleProperty( "_mode" )._typeName;
    const SerializerSampleMode fast     = SerializerSampleMode::Fast;
    vector<uint8>              payload;
    SW_REQUIRE_TRUE( ValueSerializer::serializeValueBinary( ValueAddress{ &fast }, modeType, payload, getContext() ) );
    string asText;
    SW_REQUIRE_TRUE( SchemaReadUtilTestAccess::tryCoerceBinaryPayload( MutableValueAddress{ &asText }, hashed_string( "string" ), payload.data(), payload.size(), getContext(), modeType ) ==
                     FieldReadResult::Read );
    SW_EXPECT_TRUE( asText.find( "Fast" ) != string::npos );
    int32 asInt = 4;
    SW_EXPECT_TRUE( SchemaReadUtilTestAccess::tryCoerceBinaryPayload( MutableValueAddress{ &asInt }, hashed_string( "int32" ), payload.data(), payload.size(), getContext(), modeType ) ==
                    FieldReadResult::FieldFailed );
    SW_EXPECT_EQUAL( 4, asInt );
}

/** @brief [SchemaMigrateTest] 글 강제 변환: 따옴표 친 수 · 수로 적힌 글은 옮기고, 수가 아닌 글은 수 칸에 들어가지 않는다 */
SW_TEST_CASE( SchemaMigrateTest, TextCoercionStripsQuotesAndRejectsNonNumbers )
{
    int32 number = 0;
    SW_REQUIRE_TRUE( SchemaReadUtil::parseTextValueCoerced( MutableValueAddress{ &number }, hashed_string( "int32" ), nullptr, "\"7\"", getContext() ) );
    SW_EXPECT_EQUAL( 7, number );
    SW_EXPECT_FALSE( SchemaReadUtil::parseTextValueCoerced( MutableValueAddress{ &number }, hashed_string( "int32" ), nullptr, "abc", getContext() ) );
    SW_EXPECT_EQUAL( 7, number );
    string text;
    SW_REQUIRE_TRUE( SchemaReadUtil::parseTextValueCoerced( MutableValueAddress{ &text }, hashed_string( "string" ), nullptr, "123", getContext() ) );
    SW_EXPECT_EQUAL( string( "123" ), text );
    SW_EXPECT_FALSE( SchemaReadUtil::parseTextValueCoerced( MutableValueAddress{ nullptr }, hashed_string( "int32" ), nullptr, "1", getContext() ) );
}

/** @brief [SchemaMigrateTest] 기록 타입 해시는 등록 타입 · enum 이름으로 바뀌고, 모르는 해시는 빈 이름이다(이관이 칸 실패로 돌려준다) */
SW_TEST_CASE( SchemaMigrateTest, WireTypeNameIsFoundOrEmpty )
{
    const hashed_string modeType = getSampleProperty( "_mode" )._typeName;
    SW_EXPECT_TRUE( SchemaReadUtil::findWireTypeName( static_cast<uint32>( hashed_string( "int32" ).getHash() ) ) == hashed_string( "int32" ) );
    SW_EXPECT_FALSE( SchemaReadUtil::findWireTypeName( static_cast<uint32>( modeType.getHash() ) ).empty() );
    SW_EXPECT_TRUE( SchemaReadUtil::findWireTypeName( static_cast<uint32>( hashed_string::computeHash( string_view{ "SchemaMigrateTest.NoSuchType" } ) ) ).empty() );
}

/** @brief [BinarySerializerTest] 쿠킹 배치 스트림은 태그 스트림과 같은 값을 읽고 더 작으며, 이어 쓴 Archive 에서 끝을 알고, 켜지 않은 읽기와 배치가 다른 읽기는 하나도 쓰지 않고 거절한다 */
SW_TEST_CASE( BinarySerializerTest, SchemaLayoutStreamMatchesTheTaggedValues )
{
    SerializerSampleGroup source;
    source._listText    = { "alpha", "beta" };
    source._part._count = 11;
    source._part._name  = "part";
    source._part._extra = 2.25f;
    source._count       = 42;

    const TypeInfo&  type        = *SerializerSampleGroup::StaticType();
    SerializeContext cookContext = SerializeContext::deriveFromDefault( SerializePurpose::Authoring );
    cookContext.setSchemaLayout( true );

    vector<uint8> taggedBytes;
    vector<uint8> layoutBytes;
    SW_REQUIRE_TRUE( BinarySerializer::serialize( &source, type, taggedBytes ) );
    SW_REQUIRE_TRUE( BinarySerializer::serialize( &source, type, layoutBytes, {}, cookContext ) );
    SW_EXPECT_TRUE( layoutBytes.size() < taggedBytes.size() );

    const auto expectSame = [&source]( const SerializerSampleGroup& read )
    {
        SW_EXPECT_TRUE( read._listText == source._listText );
        SW_EXPECT_EQUAL( source._part._count, read._part._count );
        SW_EXPECT_EQUAL( source._part._name, read._part._name );
        SW_EXPECT_EQUAL( source._part._extra, read._part._extra );
        SW_EXPECT_EQUAL( source._count, read._count );
    };
    // 켠 문맥은 머리로 두 꼴을 가린다. 소프트 읽기도 모르는 칸이 없다.
    SerializerSampleGroup strictRead;
    SW_REQUIRE_TRUE( BinarySerializer::deserialize( &strictRead, type, layoutBytes.data(), layoutBytes.size(), {}, cookContext ).isRead() );
    expectSame( strictRead );
    SerializerSampleGroup     softRead;
    vector<SchemaOrphanValue> listOrphan;
    SW_EXPECT_TRUE( BinarySerializer::deserialize( &softRead, type, layoutBytes.data(), layoutBytes.size(), SerializeReadParams::soft( listOrphan ), cookContext )._result == SerializeReadResult::Read );
    SW_EXPECT_TRUE( listOrphan.empty() );
    expectSame( softRead );

    // 한 Archive 에 배치 스트림과 태그 스트림을 이어 써도 스스로 끝을 안다.
    Archive archive;
    SW_REQUIRE_TRUE( BinarySerializer::serialize( &source, type, archive, {}, cookContext ) );
    SW_REQUIRE_TRUE( BinarySerializer::serialize( &source, type, archive ) );
    Archive               reader( archive.getData(), archive.getSize() );
    SerializerSampleGroup first;
    SerializerSampleGroup second;
    SW_REQUIRE_TRUE( BinarySerializer::deserialize( &first, type, reader, {}, cookContext ).isRead() );
    SW_REQUIRE_TRUE( BinarySerializer::deserialize( &second, type, reader, {}, cookContext ).isRead() );
    expectSame( first );
    expectSame( second );

    // 아카이브 버퍼에 바로 쓴 바이트는 벡터에 이어 쓴 바이트와 같다.
    vector<uint8> appended;
    SW_REQUIRE_TRUE( BinarySerializer::serialize( &source, type, appended, {}, cookContext ) );
    SW_REQUIRE_TRUE( BinarySerializer::serialize( &source, type, appended ) );
    SW_EXPECT_TRUE( archive.releaseBytes() == appended );

    // 켜지 않은 문맥(세이브 · 메시지 · 스냅샷)은 모르는 버전으로 거절한다 — 값을 하나도 쓰지 않는다.
    SerializerSampleGroup untouched;
    for ( const SerializePurpose purpose : { SerializePurpose::Authoring, SerializePurpose::Snapshot, SerializePurpose::SaveGame } )
    {
        SW_EXPECT_LOG( "BinarySerializer.BinaryStreamWireVersion" );
        SW_EXPECT_FALSE( BinarySerializer::deserialize( &untouched, type, layoutBytes.data(), layoutBytes.size(), {}, SerializeContext::getDefault( purpose ) ).isRead() );
    }
    // 0 으로 채워진 머리는 첫 버전(0)이 아니라 버전 없는 바이트다 — 빈 객체로 읽지 않는다.
    const vector<uint8> zeroHeader( sizeof( uint32 ), uint8{ 0 } );
    SW_EXPECT_LOG( "BinarySerializer.BinaryStreamWireVersion" );
    SW_EXPECT_FALSE( BinarySerializer::deserialize( &untouched, type, zeroHeader.data(), zeroHeader.size() ).isRead() );
    // 배치 해시가 다르면(다른 빌드의 쿠킹본) 값을 하나도 쓰지 않고 거절한다.
    vector<uint8> otherLayout = layoutBytes;
    otherLayout[sizeof( uint32 )] ^= 1;
    SW_EXPECT_LOG( "BinarySerializer.SchemaLayoutMismatch" );
    SW_EXPECT_FALSE( BinarySerializer::deserialize( &untouched, type, otherLayout.data(), otherLayout.size(), {}, cookContext ).isRead() );
    listOrphan.clear();
    SW_EXPECT_TRUE( BinarySerializer::deserialize( &untouched, type, otherLayout.data(), otherLayout.size(), SerializeReadParams::soft( listOrphan ), cookContext )._result == SerializeReadResult::Rejected );
    // 잘린 스트림은 읽지 않는다.
    SW_EXPECT_FALSE( BinarySerializer::deserialize( &untouched, type, layoutBytes.data(), 2, {}, cookContext ).isRead() );
    SW_EXPECT_EQUAL( 0, untouched._count );
    SW_EXPECT_TRUE( untouched._listText.empty() );
    SW_EXPECT_FALSE( BinarySerializer::deserialize( &untouched, type, layoutBytes.data(), layoutBytes.size() - 1, {}, cookContext ).isRead() );
}

/** @brief [BinarySerializerTest] 위조된 값 크기(32 비트 size_t 에서 자리와 더하면 넘치는 크기 포함)와 머리 개수가 틀린 배치 스트림은 읽지 않는다 — 값은 그대로다 */
SW_TEST_CASE( BinarySerializerTest, CorruptPayloadSizeAndCountAreRejected )
{
    SerializerSampleGroup source;
    source._listText = { "alpha" };
    source._count    = 42;

    const TypeInfo&  type        = *SerializerSampleGroup::StaticType();
    SerializeContext cookContext = SerializeContext::deriveFromDefault( SerializePurpose::Authoring );
    cookContext.setSchemaLayout( true );
    vector<uint8> taggedBytes;
    vector<uint8> layoutBytes;
    SW_REQUIRE_TRUE( BinarySerializer::serialize( &source, type, taggedBytes ) );
    SW_REQUIRE_TRUE( BinarySerializer::serialize( &source, type, layoutBytes, {}, cookContext ) );

    const auto writeWordAt = []( vector<uint8>& inoutBytes, const size_t offset, const uint32 value )
    { Memory::copy( inoutBytes.data() + offset, &value, sizeof( value ) ); };
    const auto expectRejected = [&type]( const vector<uint8>& bytes, const SerializeContext& context )
    {
        SerializerSampleGroup     read;
        vector<SchemaOrphanValue> listOrphan;
        SW_EXPECT_FALSE( BinarySerializer::deserialize( &read, type, bytes.data(), bytes.size(), {}, context ).isRead() );
        SW_EXPECT_TRUE( BinarySerializer::deserialize( &read, type, bytes.data(), bytes.size(), SerializeReadParams::soft( listOrphan ), context )._result == SerializeReadResult::NotParsed );
        SW_EXPECT_TRUE( read._listText.empty() );
        SW_EXPECT_EQUAL( 0, read._count );
    };
    // 첫 값의 크기 칸 — 태그 스트림은 머리 · 이름 해시 · 형식 해시 뒤, 배치 스트림은 머리 · 배치 해시 뒤다.
    for ( const uint32 corruptSize : { 0xFFFFFFFFu, 0xFFFFFFFFu - 15u, static_cast<uint32>( taggedBytes.size() ) } )
    {
        vector<uint8> corruptTagged = taggedBytes;
        writeWordAt( corruptTagged, sizeof( uint32 ) * 3, corruptSize );
        expectRejected( corruptTagged, getContext() );
        vector<uint8> corruptLayout = layoutBytes;
        writeWordAt( corruptLayout, sizeof( uint32 ) * 2, corruptSize );
        expectRejected( corruptLayout, cookContext );
    }

    uint32 header = 0;
    Memory::copy( &header, layoutBytes.data(), sizeof( header ) );
    vector<uint8> corruptCount = layoutBytes;
    writeWordAt( corruptCount, 0, header + 1 );
    SerializerSampleGroup read;
    SW_EXPECT_FALSE( BinarySerializer::deserialize( &read, type, corruptCount.data(), corruptCount.size(), {}, cookContext ).isRead() );
}

/** @brief [BinarySerializerTest] 배치 스트림이 담지 못하는 쓰기(모르는 칸을 다시 싣기 · 저작이 아닌 목적)는 오류로 멈춘다 */
SW_TEST_CASE( BinarySerializerTest, SchemaLayoutRejectsWhatItCannotHold )
{
    const SerializerSampleGroup source;
    const TypeInfo&             type        = *SerializerSampleGroup::StaticType();
    SerializeContext            cookContext = SerializeContext::deriveFromDefault( SerializePurpose::Authoring );
    cookContext.setSchemaLayout( true );
    SerializeContext saveContext = SerializeContext::deriveFromDefault( SerializePurpose::SaveGame );
    saveContext.setSchemaLayout( true );

    SchemaOrphanValue unknown;
    unknown._nameHash = hashed_string::computeHash( "_fieldOfAnotherBuild" );
    vector<uint8> bytes;
    SW_EXPECT_LOG( "BinarySerializer.SchemaLayoutCannotHold" );
    const vector<SchemaOrphanValue> listUnknown{ unknown };
    SW_EXPECT_FALSE( BinarySerializer::serialize( &source, type, bytes, SerializeWriteParams{}.withUnknown( listUnknown ), cookContext ) );
    SW_EXPECT_FALSE( BinarySerializer::serialize( &source, type, bytes, {}, saveContext ) );
}

/**
 * @brief [XMLSerializerPropertyTest] 파일 글은 기본값과 같은 칸을 빼고, 다시 읽으면 모든 칸을 쓴 글과 같은 값이다.
 * @details 필수 칸 · 열쇠 칸 · 값이 있는 optional 은 기본값과 같아도 남는다. 구조체 칸은 그 칸의 기본값과, 목록 원소는 형식의 기본값과 견준다.
 */
SW_TEST_CASE( XMLSerializerPropertyTest, FileTextOmitsDefaultValues )
{
    const TypeInfo&            type       = *SerializerSampleDefaults::StaticType();
    const SerializeWriteParams fileParams = SerializeWriteParams().withoutDefaults();

    const SerializerSampleDefaults defaults;
    const string                   defaultText = XMLSerializer::serialize( &defaults, type, fileParams );
    for ( const utf8* pKept : { "_key=", "_needed=\"3\"", "_limit=\"4\"" } )
    {
        SW_EXPECT_TRUE_MSG( defaultText.find( pKept ) != string::npos, defaultText.c_str() );
    }
    for ( const utf8* pOmitted : { "_plain", "_part", "_listPart" } )
    {
        SW_EXPECT_TRUE_MSG( defaultText.find( pOmitted ) == string::npos, defaultText.c_str() );
    }
    SW_EXPECT_TRUE( XMLSerializer::serialize( &defaults, type ).find( "_plain=\"7\"" ) != string::npos ); // 고르지 않으면 모든 칸을 쓴다

    SerializerSampleDefaults changed;
    changed._limit       = nullopt;
    changed._part._count = 0; // 형식의 기본값이지만 이 칸의 기본값(9)과 다르다
    changed._listPart.resize( 2 );
    changed._listPart[1]._name = "second";
    SerializerSampleDefaults   reread;
    const string               changedText = XMLSerializer::serialize( &changed, type, fileParams );
    SW_REQUIRE_TRUE_MSG( XMLSerializer::deserialize( &reread, type, changedText ).isRead(), changedText.c_str() );
    SW_EXPECT_TRUE( changedText.find( "_extra" ) == string::npos );
    SW_EXPECT_EQUAL( XMLSerializer::serialize( &changed, type ), XMLSerializer::serialize( &reread, type ) );
}

/** @brief [XMLSerializerPropertyTest] 되풀이된 원소와 자리가 틀린 칸(속성 값을 원소로, 원소 칸을 속성으로)은 모르는 칸으로 알린다 — 알림 없이 초기값이 되지 않는다 */
SW_TEST_CASE( XMLSerializerPropertyTest, RepeatedAndMisplacedPropertiesAreReported )
{
    const auto readOrphanCount = []( string_view text ) -> size_t
    {
        SerializerSampleGroup     group;
        vector<SchemaOrphanValue> listOrphan;
        SW_EXPECT_TRUE( XMLSerializer::deserialize( &group, *SerializerSampleGroup::StaticType(), text, SerializeReadParams::soft( listOrphan ) )._result == SerializeReadResult::Read );
        return listOrphan.size();
    };
    SW_EXPECT_EQUAL( size_t{ 0 }, readOrphanCount( R"(<SerializerSampleGroup _count="3"><_listText><item>a</item></_listText><_part _count="2" /></SerializerSampleGroup>)" ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, readOrphanCount( R"(<SerializerSampleGroup><_listText><item>a</item></_listText><_listText><item>b</item></_listText></SerializerSampleGroup>)" ) ); // 둘째 목록은 읽지 않는다
    SW_EXPECT_EQUAL( size_t{ 1 }, readOrphanCount( R"(<SerializerSampleGroup><_part _count="1" /><_part _count="2" /></SerializerSampleGroup>)" ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, readOrphanCount( R"(<SerializerSampleGroup><_count>5</_count></SerializerSampleGroup>)" ) );                // 속성이어야 할 값
    SW_EXPECT_EQUAL( size_t{ 1 }, readOrphanCount( R"(<SerializerSampleGroup _listText="a" />)" ) );                                          // 원소여야 할 값
    SW_EXPECT_EQUAL( size_t{ 1 }, readOrphanCount( R"(<SerializerSampleGroup><_part><_count>5</_count></_part></SerializerSampleGroup>)" ) ); // 안쪽 원소도 같다
    SW_EXPECT_EQUAL( size_t{ 1 }, readOrphanCount( R"(<SerializerSampleGroup><_unknown _name="_count" /></SerializerSampleGroup>)" ) );       // 아는 칸 이름을 `_name` 속성에 적어도 모르는 자식이다

    SW_EXPECT_LOG( "Serialization.OrphanValue" );
    SerializerSampleGroup group;
    SW_EXPECT_FALSE( XMLSerializer::deserialize( &group, *SerializerSampleGroup::StaticType(), R"(<SerializerSampleGroup><_count>5</_count></SerializerSampleGroup>)" ).isRead() );
}

/**
 * @brief [XMLSerializerPropertyTest] 목록의 겹친 열쇠(`InheritKey`, 대소문자 무시)와 맵의 겹친 키는 XML · JSON 엄격 읽기 실패다. 빈 열쇠는 겹침이 아니고, 상태를 되살리는 소프트 읽기는 받는다
 * @details 결함이면 읽기가 성공하고 id 찾기는 첫 줄만, 맵은 뒤 값만 남아 둘 중 한 줄이 말없이 죽는다.
 */
SW_TEST_CASE( XMLSerializerPropertyTest, RepeatedKeysFailTheStrictRead )
{
    const TypeInfo&       type         = *SerializerSampleKeyed::StaticType();
    constexpr string_view kDistinct    = R"(<SerializerSampleKeyed><_listRow><SerializerSampleKeyedRow _id="a" /><SerializerSampleKeyedRow /><SerializerSampleKeyedRow /></_listRow>)"
                                         R"(<_mapCount><entry key="a">1</entry><entry key="b">2</entry></_mapCount></SerializerSampleKeyed>)";
    constexpr string_view kRepeatedRow = R"(<SerializerSampleKeyed><_listRow><SerializerSampleKeyedRow _id="a" /><SerializerSampleKeyedRow _id="A" /></_listRow></SerializerSampleKeyed>)";
    constexpr string_view kRepeatedMap = R"(<SerializerSampleKeyed><_mapCount><entry key="a">1</entry><entry key="a">2</entry></_mapCount></SerializerSampleKeyed>)";

    SerializerSampleKeyed distinct;
    SW_EXPECT_TRUE( XMLSerializer::deserialize( &distinct, type, kDistinct ).isRead() );
    SW_EXPECT_EQUAL( size_t{ 3 }, distinct._listRow.size() );

    SerializerSampleKeyed     restored;
    vector<SchemaOrphanValue> listOrphan;
    SW_EXPECT_TRUE( XMLSerializer::deserialize( &restored, type, kRepeatedRow, SerializeReadParams::soft( listOrphan ) )._result == SerializeReadResult::Read );

    SW_EXPECT_LOG( "Serialization.RepeatedKey" );
    SerializerSampleKeyed rejected;
    SW_EXPECT_FALSE( XMLSerializer::deserialize( &rejected, type, kRepeatedRow ).isRead() );
    SW_EXPECT_FALSE( XMLSerializer::deserialize( &rejected, type, kRepeatedMap ).isRead() );
    SW_EXPECT_FALSE( JSONSerializer::deserialize( &rejected, type, R"({"_listRow":[{"_id":"a"},{"_id":"A"}]})" ).isRead() );
}

/** @brief [XMLSerializerPropertyTest] 읽기 한 번의 orphan 은 개수 상한(`ObjectReadSession::kOrphanLimits`)까지 받고, 하나라도 넘으면 객체째 거절한다 */
SW_TEST_CASE( XMLSerializerPropertyTest, OrphanCountLimitRejectsTheObject )
{
    const auto makeText = []( const uint64 unknownCount )
    {
        string text = "<SerializerSampleGroup>";
        for ( uint64 index = 0; index < unknownCount; ++index )
        {
            text += "<_unknown />";
        }
        text += "</SerializerSampleGroup>";
        return text;
    };
    const uint64 maxCount = ObjectReadSession::kOrphanLimits._maxCount;

    SerializerSampleGroup     atLimit;
    vector<SchemaOrphanValue> listOrphan;
    SW_EXPECT_TRUE( XMLSerializer::deserialize( &atLimit, *SerializerSampleGroup::StaticType(), makeText( maxCount ), SerializeReadParams::soft( listOrphan ) )._result == SerializeReadResult::Read );
    SW_EXPECT_EQUAL( maxCount, static_cast<uint64>( listOrphan.size() ) );

    SW_EXPECT_LOG( "Serialization.TooManyOrphans" );
    SerializerSampleGroup overLimit;
    listOrphan.clear();
    SW_EXPECT_TRUE( XMLSerializer::deserialize( &overLimit, *SerializerSampleGroup::StaticType(), makeText( maxCount + 1 ), SerializeReadParams::soft( listOrphan ) )._result == SerializeReadResult::Rejected );
}

/**
 * @brief [SchemaMigrateTest] 세 형식(JSON · XML · 바이너리)의 소프트 읽기는 같은 원본에서 같은 결과를 낸다. 모르는 칸 둘은 같은 이름 해시의 orphan 이 되고,
 *        아는 칸만 읽히며, 적히지 않은 칸은 읽기 전 값이다(세 형식이 `ObjectReadSession` 하나로 읽는다)
 */
SW_TEST_CASE( SchemaMigrateTest, ThreeFormatsReadTheSameOrphansAndValues )
{
    SerializerSamplePart source;
    source._count             = 9;
    source._name              = "written";
    source._extra             = 4.5f;
    const TypeInfo& partType  = *SerializerSamplePart::StaticType();
    const TypeInfo& groupType = *SerializerSampleGroup::StaticType();

    const expected<string> json = JSONSerializer::serialize( &source, partType );
    SW_REQUIRE_TRUE( json.has_value() );
    // XML 은 루트 이름이 타입 이름이라, 받는 타입의 이름으로 바꿔 같은 칸을 다른 타입으로 읽는다.
    const string  xml = StringUtil::replace( XMLSerializer::serialize( &source, partType ), "SerializerSamplePart", "SerializerSampleGroup" );
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( BinarySerializer::serialize( &source, partType, bytes ) );

    vector<uint32> listExpectedHash{ static_cast<uint32>( hashed_string::computeHash( string_view{ "_name" } ) ), static_cast<uint32>( hashed_string::computeHash( string_view{ "_extra" } ) ) };
    VectorUtil::sort( listExpectedHash );
    const auto expectSameRead = [&listExpectedHash]( const bool bRead, const SerializerSampleGroup& read, const vector<SchemaOrphanValue>& listOrphan )
    {
        SW_EXPECT_TRUE( bRead );
        SW_EXPECT_EQUAL( 9, read._count );
        SW_EXPECT_TRUE( read._listText == vector<string>{ "kept" } ); // 적히지 않은 칸은 읽기 전 값이다
        vector<uint32> listHash;
        for ( const SchemaOrphanValue& orphan : listOrphan )
        {
            listHash.push_back( orphan._nameHash );
        }
        VectorUtil::sort( listHash );
        SW_EXPECT_TRUE( listHash == listExpectedHash );
    };

    {
        SerializerSampleGroup read;
        read._listText = { "kept" };
        vector<SchemaOrphanValue> listOrphan;
        expectSameRead( JSONSerializer::deserialize( &read, groupType, *json, SerializeReadParams::soft( listOrphan ) )._result == SerializeReadResult::Read, read, listOrphan );
    }
    {
        SerializerSampleGroup read;
        read._listText = { "kept" };
        vector<SchemaOrphanValue> listOrphan;
        expectSameRead( XMLSerializer::deserialize( &read, groupType, xml, SerializeReadParams::soft( listOrphan ) )._result == SerializeReadResult::Read, read, listOrphan );
    }
    {
        SerializerSampleGroup read;
        read._listText = { "kept" };
        vector<SchemaOrphanValue> listOrphan;
        expectSameRead( BinarySerializer::deserialize( &read, groupType, bytes.data(), bytes.size(), SerializeReadParams::soft( listOrphan ) ).isRead(), read, listOrphan );
    }
}

/**
 * @brief [SchemaMigrateTest] 안쪽 구조체 세션과 바깥 세션이 되돌릴 바이트를 한 버퍼에 담아도 각자 제 칸만 되돌린다
 * @details 변이: 안쪽 세션이 버퍼를 처음부터 쓰면 바깥 칸이 안쪽 칸의 바이트로 되돌려진다.
 */
SW_TEST_CASE( SchemaMigrateTest, NestedReadsRestoreTheirOwnValues )
{
    SerializerSampleGroup group;
    group._count       = 42;
    group._part._extra = 2.5f;
    vector<SchemaOrphanValue> listOrphan;
    const SerializeReadResult result = XMLSerializer::deserialize( &group, *SerializerSampleGroup::StaticType(), R"(<SerializerSampleGroup _count="x"><_part _count="5" _extra="abc" /></SerializerSampleGroup>)",
                                                                   SerializeReadParams::soft( listOrphan ) )
                                           ._result;
    SW_EXPECT_TRUE( result == SerializeReadResult::Read );
    SW_EXPECT_EQUAL( 42, group._count );
    SW_EXPECT_EQUAL( 5, group._part._count );
    SW_EXPECT_NEAR( 2.5f, group._part._extra, 0.0f );
    SW_EXPECT_EQUAL( size_t{ 2 }, listOrphan.size() );
}

/**
 * @brief [BinarySerializerTest] 읽지 못한 칸을 넘기는 읽기가 되돌리려고 더 하는 할당은 버퍼 하나(블록과 반복자 세대)뿐이다 — 안쪽 구조체가 몇이든 같다
 * @details 스폰은 컴포넌트마다 이 읽기를 지난다. 변이: 세션마다 버퍼를 두면 안쪽 구조체 하나에 할당이 둘 이상 는다.
 */
SW_TEST_CASE( BinarySerializerTest, ContinuingReadAllocatesOneBuffer )
{
    SerializerSampleGroup source;
    source._count      = 3;
    source._part._name = "part";
    const TypeInfo& type = *SerializerSampleGroup::StaticType();
    vector<uint8>   bytes;
    SW_REQUIRE_TRUE( BinarySerializer::serialize( &source, type, bytes ) );
    SerializeContext skipContext = SerializeContext::deriveFromDefault( SerializePurpose::Snapshot );
    skipContext.setAllowUnknownProperties( true );
    const auto countAllocations = [&]( const SerializeContext& context ) -> uint64
    {
        SerializerSampleGroup             read;
        const test::ScopedAllocationCount allocations;
        const bool                        bRead = BinarySerializer::deserialize( &read, type, bytes.data(), bytes.size(), {}, context ).isRead();
        const uint64                      count = allocations.getCount();
        SW_EXPECT_TRUE( bRead );
        SW_EXPECT_EQUAL( 3, read._count );
        return count;
    };
    const SerializeContext& strictContext = SerializeContext::getDefault( SerializePurpose::Snapshot );
    (void)countAllocations( strictContext ); // 형식마다 한 번 찾는 묶음을 먼저 채운다
    (void)countAllocations( skipContext );
    const uint64 strictCount = countAllocations( strictContext );
    const uint64 skipCount   = countAllocations( skipContext );
    SW_EXPECT_TRUE( skipCount <= strictCount + 2u );
}

/** @brief [DataPathTest] 만든 직후의 칸은 읽지 않음이고, 데이터 읽기가 앞뒤 공백을 뺀 경로를 넣으며, 빈 글은 칸을 비운다 */
SW_TEST_CASE( DataPathTest, TextHandlerTrimsAndEmptyTextClears )
{
    const hashed_string typeName( "DataPath" );
    DataPath            path;
    SW_EXPECT_FALSE( path.isSet() );
    SW_EXPECT_TRUE( path == "" );
    SW_REQUIRE_TRUE( ValueSerializer::parseTextValue( MutableValueAddress{ &path }, typeName, "  engine/shaders/unindexed.hlsl \t", getContext() ) );
    SW_REQUIRE_TRUE( path.isSet() );
    SW_EXPECT_EQUAL( string( "engine/shaders/unindexed.hlsl" ), path.get() );
    SW_EXPECT_EQUAL( string( "engine/shaders/unindexed.hlsl" ), ValueSerializer::formatValueText( ValueAddress{ &path }, typeName, getContext() ) );
    SW_REQUIRE_TRUE( ValueSerializer::parseTextValue( MutableValueAddress{ &path }, typeName, "   ", getContext() ) );
    SW_EXPECT_FALSE( path.isSet() );
}

/** @brief [DataPathTest] 저장 꼴은 정체성이다 — GUID 글을 지금 경로로 읽고, 색인에 있는 경로 글도 GUID 로 쓴다. 색인에 없는 GUID 는 읽기 오류이고 값은 그대로다 */
SW_TEST_CASE( DataPathTest, ReferenceIsStoredAsAGUID )
{
    const hashed_string        typeName( "DataPath" );
    const AssetGUID            guid     = *AssetGUID::tryParse( "0000000000000000000000000000da7a" );
    const expected<AssetIndex> registry = AssetIndex::merge( vector<AssetIndexLayer>{
        AssetIndexLayer{ "one", { AssetIndexEntry{ guid, "engine/shaders/moved/toon.hlsl" } } }
    } );
    SW_REQUIRE_TRUE( registry.has_value() );
    const test::ScopedAssetIndex scope{ *registry };

    DataPath path;
    SW_EXPECT_TRUE( ValueSerializer::parseTextValue( MutableValueAddress{ &path }, typeName, "guid:0000000000000000000000000000da7a", getContext() ) );
    SW_EXPECT_TRUE( path == "engine/shaders/moved/toon.hlsl" );
    DataPath fromPath;
    SW_EXPECT_TRUE( ValueSerializer::parseTextValue( MutableValueAddress{ &fromPath }, typeName, "engine/shaders/moved/toon.hlsl", getContext() ) );
    SW_EXPECT_EQUAL( string( "guid:0000000000000000000000000000da7a" ), ValueSerializer::formatValueText( ValueAddress{ &fromPath }, typeName, getContext() ) );
    // 값 비교(`hasSameText`)의 답은 저장 글이 같은지와 같다.
    DataPath other;
    SW_EXPECT_TRUE( ValueSerializer::parseTextValue( MutableValueAddress{ &other }, typeName, "engine/shaders/unindexed.hlsl", getContext() ) );
    SW_EXPECT_TRUE( path.hasSameText( fromPath ) );
    SW_EXPECT_FALSE( path.hasSameText( other ) );
    SW_EXPECT_LOG( "DataPath.ReferenceNotResolved" );
    SW_EXPECT_FALSE( ValueSerializer::parseTextValue( MutableValueAddress{ &path }, typeName, "guid:0000000000000000000000000000dead", getContext() ) );
    SW_EXPECT_TRUE( path == "engine/shaders/moved/toon.hlsl" );
}

/** @brief [DataPathTest] 데이터 경로 칸은 세 형식(JSON · 바이너리)으로 왕복하고, 문서에 없으면 읽지 않은 칸으로 남는다 */
SW_TEST_CASE( DataPathTest, RoundTripsAndStaysUnsetWhenAbsent )
{
    SerializerSample source;
    SW_REQUIRE_TRUE( PropertySerializer::applyPropertyText( getSampleProperty( "_path" ), MutableObjectAddress{ &source }, "common/materials/a.material", getContext() ) );
    SerializerSample fromJSON;
    SW_REQUIRE_TRUE( JSONSerializer::deserialize( &fromJSON, getSampleType(), JSONSerializer::serialize( &source, getSampleType() ).value() ).isRead() );
    SW_EXPECT_TRUE( fromJSON._path == "common/materials/a.material" );

    vector<uint8> bytes;
    SW_REQUIRE_TRUE( BinarySerializer::serialize( &source, getSampleType(), bytes ) );
    SerializerSample fromBinary;
    SW_REQUIRE_TRUE( BinarySerializer::deserialize( &fromBinary, getSampleType(), bytes.data(), bytes.size() ).isRead() );
    SW_EXPECT_TRUE( fromBinary._path == "common/materials/a.material" );

    SerializerSample absent;
    SW_REQUIRE_TRUE( JSONSerializer::deserialize( &absent, getSampleType(), R"({"_count":1})" ).isRead() );
    SW_EXPECT_FALSE( absent._path.isSet() );
}

/** @brief [JSONSerializerTest] 글 처리기 값은 수 · 불리언처럼 생겨도 JSON 문자열로 써서 같은 글로 돌아온다. 수 형식 칸만 JSON 수다 */
SW_TEST_CASE( JSONSerializerTest, TextHandlerValueThatLooksNumericRoundTripsAsString )
{
    for ( const utf8* pText : { "1E5", "1.50", "true", "null" } )
    {
        SerializerSample source;
        source._count = 3;
        SW_REQUIRE_TRUE( PropertySerializer::applyPropertyText( getSampleProperty( "_path" ), MutableObjectAddress{ &source }, pText, getContext() ) );
        const expected<string> json = JSONSerializer::serialize( &source, getSampleType() );
        SW_REQUIRE_TRUE( json.has_value() );

        JSONDocument document;
        SW_REQUIRE_TRUE( document.tryParse( *json ) );
        SW_EXPECT_TRUE_MSG( document.getRoot().get( "_path" ).isString(), json->c_str() );
        SW_EXPECT_TRUE_MSG( document.getRoot().get( "_count" ).isNumber(), json->c_str() );

        SerializerSample fromJSON;
        SW_REQUIRE_TRUE( JSONSerializer::deserialize( &fromJSON, getSampleType(), *json ).isRead() );
        SW_EXPECT_TRUE_MSG( fromJSON._path == pText, json->c_str() );
    }
}

#if defined( SW_DO_CHECKS )
/**
 * @brief [DataPathTest] 읽지 않은 칸의 경로를 쓰면 필수 조회 부재로 멈춘다(빈 글을 경로 대신 돌려주지 않는다)
 * @details 모든 구성에서 멈추므로 프로세스 안에서 볼 수 있는 것은 단언 가로채기가 있는 검사 구성뿐이다.
 */
SW_TEST_CASE( DataPathTest, GetOnUnsetFieldStops )
{
    SW_EXPECT_LOG( SW_ASSERT_LOG_ID );
    const SerializerSample    unset;
    test::ScopedAssertCapture assertCapture;
    (void)unset._path.get();
    SW_EXPECT_EQUAL( 1u, assertCapture.getCount() );
}
#endif

/**
 * @brief [ValueSerializerTest] 프로퍼티에 묶은 사실(`ReflectValueBinding`)은 이름으로 찾은 것과 같다 — 내장형은 색인, 열거형은 `EnumInfo`, 구조체는 `TypeInfo`
 * @details 직렬화기가 값마다 이름으로 처리기 · 열거형 · 구조체를 다시 찾던 길을 세대마다 한 번 찾는 묶음으로 바꿨다. 두 번째 조회는 캐시이고 답이 같다.
 */
SW_TEST_CASE( ValueSerializerTest, ValueBindingMatchesNameLookup )
{
    const TypeRegistry& registry = getContext().getTypeRegistry();
    const PropertyInfo& count    = getSampleProperty( "_count" );
    const PropertyInfo& mode     = getSampleProperty( "_mode" );
    SW_REQUIRE_TRUE( count.findValueBinding() != nullptr && mode.findValueBinding() != nullptr );

    const ReflectValueTypeInfo countFacts = count.findValueBinding()->resolve( count._typeName, registry );
    SW_EXPECT_TRUE( countFacts._builtinIndex == ReflectBuiltinOf<int32>::kIndex );
    SW_EXPECT_TRUE( countFacts._pEnum == nullptr );

    const ReflectValueTypeInfo modeFacts = mode.findValueBinding()->resolve( mode._typeName, registry );
    SW_EXPECT_TRUE( modeFacts._pEnum != nullptr && modeFacts._pEnum == registry.findEnum( mode._typeName ) );
    SW_EXPECT_TRUE( modeFacts._builtinIndex == ReflectBuiltinIndex::kNone );
    // 프로퍼티가 답하는 사실은 묶음의 것과 같고, 레지스트리를 따로 준 자리는 그 레지스트리에서 찾는다(묶음이 다른 레지스트리의 답을 담지 않는다).
    SW_EXPECT_TRUE( count.resolveValueTypes( registry )._builtinIndex == countFacts._builtinIndex );
    SW_EXPECT_TRUE( mode.resolveValueTypes( registry )._pEnum == modeFacts._pEnum );
    SW_EXPECT_TRUE( mode.resolveValueTypes( registry ).findStructType() == nullptr );
    const TypeRegistry emptyRegistry;
    SW_EXPECT_TRUE( mode.resolveValueTypes( emptyRegistry )._pEnum == nullptr );
    SW_EXPECT_TRUE( mode.resolveValueTypes( registry )._pEnum == modeFacts._pEnum );
    const ReflectValueTypeInfo modeAgain = mode.findValueBinding()->resolve( mode._typeName, registry );
    SW_EXPECT_TRUE( modeAgain._pEnum == modeFacts._pEnum );

    // 묶음으로 쓴 바이트와 이름으로 쓴 바이트가 같고, 묶음으로 다시 읽힌다.
    const SerializerSampleMode fast = SerializerSampleMode::Fast;
    vector<uint8>              byName;
    vector<uint8>              byBinding;
    SW_REQUIRE_TRUE( ValueSerializer::serializeValueBinary( ValueAddress{ &fast }, mode._typeName, byName, getContext() ) );
    SW_REQUIRE_TRUE( ValueSerializer::serializeValueBinary( ValueAddress{ &fast }, mode._typeName, byBinding, getContext(), mode.findValueBinding() ) );
    SW_EXPECT_TRUE( byName == byBinding );
    SerializerSampleMode read   = SerializerSampleMode::Off;
    size_t               offset = 0;
    SW_EXPECT_TRUE( ValueSerializer::deserializeValueBinary( MutableValueAddress{ &read }, mode._typeName, byBinding.data(), byBinding.size(), offset,
                                                             getContext(), kCurrentBinaryWireVersion, mode.findValueBinding() ) == FieldReadResult::Read );
    SW_EXPECT_TRUE( read == SerializerSampleMode::Fast );
}

/**
 * @brief [ValueSerializerTest] 값 형식의 갈래는 `ReflectValueTypeInfo::classify` 하나가 정한다 — 내장 · 열거 · 구조체 · 값 함수 표 · 상태 코덱 · 없음이 저마다의 답이다
 * @details 저장 · 상태 바이트 · 상태 해시가 이 답으로 싣는 길을 고른다. 이름만으로 찾은 사실에는 칸의 상태 코덱이 없어, 코덱만 가진 형식은 없음이다.
 */
SW_TEST_CASE( ValueSerializerTest, ValueTypeIsDecidedInOnePlace )
{
    const TypeRegistry& registry   = getContext().getTypeRegistry();
    const PropertyInfo& path       = getSampleProperty( "_path" );
    const auto          findByName = [&registry]( const hashed_string& typeName )
    { return ReflectValueTypeInfo::find( typeName, registry, nullptr ); };

    SW_EXPECT_TRUE( getSampleProperty( "_count" ).resolveValueTypes( registry ).classify() == ReflectValueType::Builtin );
    SW_EXPECT_TRUE( getSampleProperty( "_mode" ).resolveValueTypes( registry ).classify() == ReflectValueType::Enum );
    SW_EXPECT_TRUE( path.resolveValueTypes( registry ).classify() == ReflectValueType::StateCodec );
    SW_EXPECT_TRUE( path.resolveValueTypes( registry ).findStructType() == nullptr );
    SW_EXPECT_TRUE( path.resolveValueTypes( registry )._pStateValue == path.findStateValue() );

    const ReflectValueTypeInfo partFacts = findByName( hashed_string( "sw::SerializerSamplePart" ) );
    SW_EXPECT_TRUE( partFacts.classify() == ReflectValueType::Struct );
    SW_EXPECT_TRUE( partFacts.findStructType() != nullptr && partFacts.findStructType() == partFacts._pType );
    const ReflectValueTypeInfo valueFacts = findByName( ReflectBuiltinInfo::getReflectTypeName<ValueTypeSubject>() );
    SW_EXPECT_TRUE( valueFacts.classify() == ReflectValueType::ValueOps );
    SW_EXPECT_TRUE( valueFacts.findStructType() == nullptr );
    SW_EXPECT_TRUE( findByName( hashed_string( "int32" ) ).classify() == ReflectValueType::Builtin );
    SW_EXPECT_TRUE( findByName( path._typeName ).classify() == ReflectValueType::None );
    SW_EXPECT_TRUE( findByName( hashed_string( "sw::NoSuchValueType" ) ).classify() == ReflectValueType::None );
    SW_EXPECT_TRUE( findByName( hashed_string{} ).classify() == ReflectValueType::None );

    // 레지스트리를 따로 준 자리도 칸의 코덱은 그대로다(코덱은 레지스트리 사실이 아니다).
    const TypeRegistry emptyRegistry;
    SW_EXPECT_TRUE( path.resolveValueTypes( emptyRegistry ).classify() == ReflectValueType::StateCodec );
    SW_EXPECT_TRUE( getSampleProperty( "_mode" ).resolveValueTypes( emptyRegistry ).classify() == ReflectValueType::None );
}

/**
 * @brief [ValueSerializerTest] 갈래마다 저장 바이트가 적어 둔 기대값 그대로다 — 열거는 이름 해시, 구조체는 크기 블록, 글 처리기와 상태 코덱을 함께 가진 형식(`DataPath`)은 글 블록이다
 * @details 왕복만 보면 쓰기와 읽기의 갈래가 함께 바뀐 것을 못 잡는다. 값 함수 표는 `ReflectedValueTypeIsOneValue` · `ObjectHandleTest.WireIsPinned`, 상태 코덱만 가진 형식은
 *          `StateIOReflectedTest.SnapshotValueCodecBytesArePinned` 가 본다.
 */
SW_TEST_CASE( ValueSerializerTest, EveryValueTypeWireIsPinned )
{
    const PropertyInfo&        mode = getSampleProperty( "_mode" );
    const SerializerSampleMode fast = SerializerSampleMode::Fast;
    vector<uint8>              modeBytes;
    SW_REQUIRE_TRUE( ValueSerializer::serializeValueBinary( ValueAddress{ &fast }, mode._typeName, modeBytes, getContext(), mode.findValueBinding() ) );
    const vector<uint8> expectedMode{ 0xAF, 0x02, 0x94, 0x02 }; // "fast" 의 FNV-1a 32
    SW_EXPECT_TRUE( modeBytes == expectedMode );
    SW_EXPECT_EQUAL( string( "Fast" ), ValueSerializer::formatValueText( ValueAddress{ &fast }, mode._typeName, getContext(), mode.findValueBinding() ) );

    const SerializerSamplePart part;
    const hashed_string        partType( "sw::SerializerSamplePart" );
    vector<uint8>              partBody;
    SW_REQUIRE_TRUE( BinarySerializer::serialize( &part, *SerializerSamplePart::StaticType(), partBody ) );
    vector<uint8> expectedPart;
    ByteOrderCodec::appendUint32( expectedPart, static_cast<uint32>( partBody.size() ) );
    expectedPart.insert( expectedPart.end(), partBody.begin(), partBody.end() );
    vector<uint8> partBytes;
    SW_REQUIRE_TRUE( ValueSerializer::serializeValueBinary( ValueAddress{ &part }, partType, partBytes, getContext() ) );
    SW_EXPECT_TRUE( partBytes == expectedPart );

    const PropertyInfo& path = getSampleProperty( "_path" );
    SerializerSample    sample;
    SW_REQUIRE_TRUE( PropertySerializer::applyPropertyText( path, MutableObjectAddress{ &sample }, "common/materials/a.material", getContext() ) );
    vector<uint8> pathBytes;
    SW_REQUIRE_TRUE( ValueSerializer::serializeValueBinary( ValueAddress{ &sample._path }, path._typeName, pathBytes, getContext(), path.findValueBinding() ) );
    SW_EXPECT_TRUE( pathBytes == makeTextBlob( "common/materials/a.material" ) );
    SW_EXPECT_EQUAL( string( "common/materials/a.material" ), ValueSerializer::formatValueText( ValueAddress{ &sample._path }, path._typeName, getContext(), path.findValueBinding() ) );
    DataPath readPath;
    size_t   offset = 0;
    SW_EXPECT_TRUE( ValueSerializer::deserializeValueBinary( MutableValueAddress{ &readPath }, path._typeName, pathBytes.data(), pathBytes.size(), offset, getContext(),
                                                             kCurrentBinaryWireVersion, path.findValueBinding() ) == FieldReadResult::Read );
    SW_EXPECT_TRUE( readPath == "common/materials/a.material" );
}

/** @brief [ValueSerializerTest] 문맥이 등록한 처리기는 형식의 갈래보다 먼저다 — 열거 형식에 바이너리 처리기를 더한 문맥은 이름 해시가 아니라 그 처리기의 바이트를 쓴다 */
SW_TEST_CASE( ValueSerializerTest, ContextHandlerComesBeforeTheValueType )
{
    const PropertyInfo&        mode    = getSampleProperty( "_mode" );
    const SerializerSampleMode fast    = SerializerSampleMode::Fast;
    SerializeContext           derived = SerializeContext::deriveFromDefault( SerializePurpose::Authoring );
    derived.registerBinaryHandler(
        mode._typeName, []( const void*, vector<uint8>& outBuffer )
    { outBuffer.push_back( 0xAB ); },
        []( void*, const uint8*, size_t, size_t& )
    { return false; } );
    vector<uint8> custom;
    SW_REQUIRE_TRUE( ValueSerializer::serializeValueBinary( ValueAddress{ &fast }, mode._typeName, custom, derived, mode.findValueBinding() ) );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), custom.size() );
    SW_EXPECT_EQUAL( static_cast<uint8>( 0xAB ), custom[0] );
}

/**
 * @brief [ValueSerializerTest] 열거 바이너리 읽기는 끝 표식(`Count`) 이상인 값을 받지 않는다 — 이름 해시로 실렸든 이름 없는 값으로 실렸든 같고, 읽기 실패 되돌리기만 받는다
 * @details 변이: 거절을 빼면 바이트의 `Count` 가 열거 크기 표(`EnumArray`)를 한 줄 넘겨 읽는 색인이 된다. 되돌리기까지 막으면 읽기 전 값이 끝 표식인 칸의
 *          읽기 실패가 객체째 실패(`Serialization.RestoreFailed`)로 커진다.
 */
SW_TEST_CASE( ValueSerializerTest, EnumBinaryReadRejectsTheEndMarker )
{
    const hashed_string enumType( "sw::TestTrailingCountEnum" );
    const auto          readEnum = [&enumType]( const vector<uint8>& bytes, const SerializeContext& context, TestTrailingCountEnum& inoutValue )
    {
        size_t offset = 0;
        return ValueSerializer::deserializeValueBinary( MutableValueAddress{ &inoutValue }, enumType, bytes.data(), bytes.size(), offset, context );
    };

    // 쓰는 쪽은 칸에 든 값을 그대로 싣는다(끝 표식은 이름 해시로).
    const TestTrailingCountEnum endMarker = TestTrailingCountEnum::Count;
    vector<uint8>               named;
    SW_REQUIRE_TRUE( ValueSerializer::serializeValueBinary( ValueAddress{ &endMarker }, enumType, named, getContext() ) );
    TestTrailingCountEnum value = TestTrailingCountEnum::Beta;
    SW_EXPECT_TRUE( readEnum( named, getContext(), value ) == FieldReadResult::FieldFailed );
    SW_EXPECT_TRUE( value == TestTrailingCountEnum::Beta );

    // 이름 없이 값으로 실린 항목(해시 0 + int64)은 이름 표를 지나지 않는다. 끝 표식과 그 뒤 값 모두 표 밖이다.
    for ( const int64 rawValue : { static_cast<int64>( TestTrailingCountEnum::Count ), static_cast<int64>( TestTrailingCountEnum::Count ) + 1 } )
    {
        vector<uint8> unnamed;
        ByteOrderCodec::appendUint32( unnamed, 0 );
        ByteOrderCodec::appendInt64( unnamed, rawValue );
        SW_EXPECT_TRUE( readEnum( unnamed, getContext(), value ) == FieldReadResult::FieldFailed );
        SW_EXPECT_TRUE( value == TestTrailingCountEnum::Beta );
    }

    // 선언된 열거자는 그대로 읽힌다.
    const TestTrailingCountEnum gamma = TestTrailingCountEnum::Gamma;
    vector<uint8>               declared;
    SW_REQUIRE_TRUE( ValueSerializer::serializeValueBinary( ValueAddress{ &gamma }, enumType, declared, getContext() ) );
    SW_EXPECT_TRUE( readEnum( declared, getContext(), value ) == FieldReadResult::Read );
    SW_EXPECT_TRUE( value == TestTrailingCountEnum::Gamma );

    // 읽기 실패 되돌리기는 방금 쓴 읽기 전 값이라 끝 표식도 돌려놓는다.
    SerializeContext restoreContext = getContext();
    restoreContext.setRestoringValueBeforeRead();
    SW_EXPECT_TRUE( readEnum( named, restoreContext, value ) == FieldReadResult::Read );
    SW_EXPECT_TRUE( value == TestTrailingCountEnum::Count );
}

/** @brief [ValueSerializerTest] 내장형 처리기는 색인으로도 이름으로도 같은 것이 나오고, 빌린 문맥은 자기 등록이 빌린 표를 이긴다 */
SW_TEST_CASE( ValueSerializerTest, BuiltinHandlerIndexMatchesName )
{
    const ReflectBuiltinIndex int32Index = ReflectBuiltinOf<int32>::kIndex;
    SW_REQUIRE_TRUE( getContext().findBinaryWriter( int32Index ) != nullptr );
    SW_EXPECT_TRUE( getContext().findBinaryReader( int32Index ) != nullptr );
    SW_EXPECT_TRUE( getContext().findBinaryWriter( ReflectBuiltinIndex::kNone ) == nullptr );

    const int32   value = 0x01020304;
    vector<uint8> byIndex;
    vector<uint8> byName;
    ( *getContext().findBinaryWriter( int32Index ) )( &value, byIndex );
    ( *getContext().findBinaryWriter( hashed_string( "int32" ) ) )( &value, byName );
    SW_EXPECT_TRUE( byIndex == byName );

    SerializeContext derived = SerializeContext::deriveFromDefault( SerializePurpose::Authoring );
    derived.registerBinaryHandler(
        hashed_string( "int32" ), []( const void*, vector<uint8>& outBuffer )
    { outBuffer.push_back( 0xAB ); },
        []( void*, const uint8*, size_t, size_t& )
    { return false; } );
    vector<uint8> custom;
    ( *derived.findBinaryWriter( int32Index ) )( &value, custom );
    SW_EXPECT_EQUAL( static_cast<size_t>( 1 ), custom.size() );
    SW_EXPECT_TRUE( getContext().findBinaryWriter( int32Index ) != derived.findBinaryWriter( int32Index ) );
}

/**
 * @brief [ValueSerializerTest] `REFLECT( Value )` 로 등록한 형식은 이진 · 저장 글 · 사람용 글에서 값 하나로 실린다 — 생성기가 함수 표를 잇지 않으면 칸 0 개인 구조체로 실려 진다
 */
SW_TEST_CASE( ValueSerializerTest, ReflectedValueTypeIsOneValue )
{
    ValueTypeSubject value;
    value._number = 0x0102;
    test::PinnedValueTestUtil::expectValue( value, { 0x02, 0x01, 0x00, 0x00 }, "258", "#258" );
    test::PinnedValueTestUtil::expectReject( value, { "", "#258", "abc" } );
    SW_EXPECT_TRUE( ValueSerializer::hasBinaryValueCodec( ReflectBuiltinInfo::getReflectTypeName<ValueTypeSubject>(), getContext() ) );
}

/**
 * @brief [ValueSerializerTest] 빌린 문맥이 덮은 내장형 처리기는 그 종류 · 그 형식만 가리고, 나머지는 빌린 표로 간다 — 사본에 더한 등록은 원본에 새지 않는다
 * @details 문맥 표는 등록한 내장형만 칸을 둔다(오브젝트 문맥이 핸들 처리기 둘만 덮는다). 칸을 잘못 고르거나 빈 칸이 빌린 표를 가리면 이 케이스가 진다.
 */
SW_TEST_CASE( ValueSerializerTest, BuiltinOverrideShadowsOnlyItsSlot )
{
    const ReflectBuiltinIndex int32Index   = ReflectBuiltinOf<int32>::kIndex;
    const ReflectBuiltinIndex float32Index = ReflectBuiltinOf<float32>::kIndex;
    SerializeContext          derived      = SerializeContext::deriveFromDefault( SerializePurpose::Authoring );
    derived.registerBinaryHandler(
        hashed_string( "int32" ), []( const void*, vector<uint8>& outBuffer )
    { outBuffer.push_back( 0xAB ); },
        []( void*, const uint8*, size_t, size_t& )
    { return false; } );
    // 덮지 않은 종류(글)와 덮지 않은 형식(float32)은 빌린 표의 처리기다.
    SW_EXPECT_TRUE( derived.findTextWriter( int32Index ) == getContext().findTextWriter( int32Index ) );
    SW_EXPECT_TRUE( derived.findBinaryWriter( float32Index ) == getContext().findBinaryWriter( float32Index ) );

    // 같은 형식의 글 처리기를 더해도 이진 처리기는 그대로다(한 칸에 넷이 함께 산다).
    derived.registerTextHandler(
        hashed_string( "int32" ), []( const void* )
    { return string( "custom" ); },
        []( void*, string_view )
    { return false; } );
    const int32 value = 7;
    SW_EXPECT_TRUE( ( *derived.findTextWriter( int32Index ) )( &value ) == "custom" );
    vector<uint8> custom;
    ( *derived.findBinaryWriter( hashed_string( "int32" ) ) )( &value, custom );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), custom.size() );
    SW_EXPECT_EQUAL( static_cast<uint8>( 0xAB ), custom[0] );

    // 사본은 표를 나누다가 등록할 때 떼어 낸다.
    SerializeContext copy = derived;
    copy.registerBinaryHandler(
        hashed_string( "float32" ), []( const void*, vector<uint8>& outBuffer )
    { outBuffer.push_back( 0xCD ); },
        []( void*, const uint8*, size_t, size_t& )
    { return false; } );
    SW_EXPECT_TRUE( copy.findBinaryWriter( float32Index ) != getContext().findBinaryWriter( float32Index ) );
    SW_EXPECT_TRUE( derived.findBinaryWriter( float32Index ) == getContext().findBinaryWriter( float32Index ) );
    SW_EXPECT_TRUE( ( *copy.findTextWriter( int32Index ) )( &value ) == "custom" );
}

/**
 * @brief [ValueSerializerTest] 빌린 문맥에 내장형이 아닌 이름 둘의 처리기를 두고 찾는 데 할당이 없다(오브젝트 문맥은 오브젝트마다 선다) — 다시 등록하면 그 칸을 덮고, 사본은 원본과 따로다
 * @details 변이: 이름 표를 해시 맵으로 두면 문맥마다 노드 · 버킷을 잡아 할당 수가 0 이 아니다.
 */
SW_TEST_CASE( ValueSerializerTest, NamedHandlersOfBorrowedContextDoNotAllocate )
{
    const hashed_string firstName( "NamedHandlerTestFirst" );
    const hashed_string secondName( "NamedHandlerTestSecond" );
    const hashed_string thirdName( "NamedHandlerTestThird" );
    const auto          registerWriter = []( SerializeContext& context, const hashed_string& typeName, SerializeContext::BinaryWriteFunction writeFn )
    {
        context.registerBinaryHandler( typeName, std::move( writeFn ), []( void*, const uint8*, size_t, size_t& )
        { return false; } );
    };
    const auto writeByte = []( const SerializeContext& context, const hashed_string& typeName )
    {
        const SerializeContext::BinaryWriteFunction* const pWriter = context.findBinaryWriter( typeName );
        vector<uint8>                                      listByte;
        if ( pWriter != nullptr )
            ( *pWriter )( nullptr, listByte );
        return listByte.size() == 1 ? listByte[0] : uint8{ 0 };
    };
    (void)getContext(); // 빌릴 표를 먼저 세운다
    uint64 allocationCount = 0;
    bool   bBothFound      = false;
    {
        const test::ScopedAllocationCount allocations;
        SerializeContext                  context = SerializeContext::deriveFromDefault( SerializePurpose::Authoring );
        registerWriter( context, firstName, []( const void*, vector<uint8>& outListBuffer )
        { outListBuffer.push_back( 0x01 ); } );
        registerWriter( context, secondName, []( const void*, vector<uint8>& outListBuffer )
        { outListBuffer.push_back( 0x02 ); } );
        const SerializeContext copy = context; // 되돌리기 전용 문맥이 하는 복사(`setRestoringValueBeforeRead`)
        bBothFound                  = context.findBinaryWriter( firstName ) != nullptr && copy.findBinaryWriter( secondName ) != nullptr;
        allocationCount             = allocations.getCount();
    }
    SW_EXPECT_TRUE( bBothFound );
#if !defined( SW_ENABLE_STL_CONTAINER ) // std 구성의 small_vector 는 인라인 버퍼가 없다
    SW_EXPECT_EQUAL( uint64{ 0 }, allocationCount );
#endif

    SerializeContext context = SerializeContext::deriveFromDefault( SerializePurpose::Authoring );
    registerWriter( context, firstName, []( const void*, vector<uint8>& outListBuffer )
    { outListBuffer.push_back( 0x01 ); } );
    SerializeContext copy = context;
    registerWriter( copy, firstName, []( const void*, vector<uint8>& outListBuffer )
    { outListBuffer.push_back( 0x11 ); } );
    registerWriter( copy, secondName, []( const void*, vector<uint8>& outListBuffer )
    { outListBuffer.push_back( 0x12 ); } );
    registerWriter( copy, thirdName, []( const void*, vector<uint8>& outListBuffer )
    { outListBuffer.push_back( 0x13 ); } ); // 안에 두는 수를 넘어도 앞 칸은 그대로다
    SW_EXPECT_EQUAL( static_cast<uint8>( 0x01 ), writeByte( context, firstName ) );
    SW_EXPECT_TRUE( context.findBinaryWriter( secondName ) == nullptr );
    SW_EXPECT_EQUAL( static_cast<uint8>( 0x11 ), writeByte( copy, firstName ) );
    SW_EXPECT_EQUAL( static_cast<uint8>( 0x12 ), writeByte( copy, secondName ) );
    SW_EXPECT_EQUAL( static_cast<uint8>( 0x13 ), writeByte( copy, thirdName ) );
    SW_EXPECT_TRUE( copy.findTextWriter( firstName ) == nullptr ); // 이진만 등록한 이름의 글 칸은 비어 있다

    // 덮지 않은 이름은 빌린 표의 처리기다.
    const hashed_string anyName( "ReflectedAny" );
    SW_REQUIRE_TRUE( getContext().findBinaryWriter( anyName ) != nullptr );
    SW_EXPECT_TRUE( copy.findBinaryWriter( anyName ) == getContext().findBinaryWriter( anyName ) );
}

/** @brief [PropertyConstraintsTest] 이름 값 형식은 정규 이름으로 가른다 — 파서가 모은 `AssetRef` · `CatalogKey` 와 이름 · 경로 형식은 이름 값, 글(`string`)은 아니다 */
SW_TEST_CASE( PropertyConstraintsTest, NameValueTypeByCanonicalName )
{
    SW_EXPECT_TRUE( PropertyConstraints::isNameValueType( hashed_string( "hashed_string" ) ) );
    SW_EXPECT_TRUE( PropertyConstraints::isNameValueType( hashed_string( "AssetRef" ) ) );
    SW_EXPECT_TRUE( PropertyConstraints::isNameValueType( hashed_string( "CatalogKey" ) ) );
    SW_EXPECT_TRUE( PropertyConstraints::isNameValueType( hashed_string( "DataPath" ) ) );
    SW_EXPECT_FALSE( PropertyConstraints::isNameValueType( hashed_string( "string" ) ) );
    SW_EXPECT_FALSE( PropertyConstraints::isNameValueType( hashed_string( "int32" ) ) );
}

/** @brief [PropertySerializerTest] 태그 찾기는 기대 자리(직전 + 1)를 먼저 보고, 맞지 않으면 훑어 같은 답을 낸다 — 기대 자리가 범위 밖이어도 된다 */
SW_TEST_CASE( PropertySerializerTest, NameHashLookupTriesExpectedIndexFirst )
{
    const vector<PropertyInfo>& listProp  = getSampleType()._listProperty;
    const uint32                countHash = hashed_string( "_count" ).getHash();
    const optional<uint32>      scanned   = PropertySerializer::findPropertyIndexByNameHash( listProp, countHash );
    SW_REQUIRE_TRUE( scanned.has_value() );
    // 기대 자리가 맞을 때, 다른 자리일 때, 범위 밖일 때 모두 훑기와 같은 답이다.
    SW_EXPECT_TRUE( PropertySerializer::findPropertyIndexByNameHash( listProp, countHash, *scanned ) == scanned );
    SW_EXPECT_TRUE( PropertySerializer::findPropertyIndexByNameHash( listProp, countHash, *scanned + 1 ) == scanned );
    SW_EXPECT_TRUE( PropertySerializer::findPropertyIndexByNameHash( listProp, countHash, static_cast<uint32>( listProp.size() ) + 3 ) == scanned );
    const uint32 unknownHash = static_cast<uint32>( hashed_string::computeHash( string_view{ "_notAField" } ) );
    SW_EXPECT_FALSE( PropertySerializer::findPropertyIndexByNameHash( listProp, unknownHash, 0 ).has_value() );
}

/** @brief [ValueSerializerTest] 텍스트 길도 묶음을 쓴다 — 묶음으로 쓴 글이 이름으로 쓴 글과 같고, 묶음으로 다시 읽힌다(JSON · XML 이 같은 길을 탄다) */
SW_TEST_CASE( ValueSerializerTest, TextPathUsesValueBinding )
{
    const PropertyInfo& mode  = getSampleProperty( "_mode" );
    const PropertyInfo& count = getSampleProperty( "_count" );
    SW_REQUIRE_TRUE( mode.findValueBinding() != nullptr && count.findValueBinding() != nullptr );

    const SerializerSampleMode                fast = SerializerSampleMode::Fast;
    StringBuilder<constant::buffer::kMax8192> byName;
    StringBuilder<constant::buffer::kMax8192> byBinding;
    ValueSerializer::valueToText( byName, ValueAddress{ &fast }, mode._typeName, getContext() );
    ValueSerializer::valueToText( byBinding, ValueAddress{ &fast }, mode._typeName, getContext(), mode.findValueBinding() );
    SW_EXPECT_TRUE( byName.view() == byBinding.view() );

    SerializerSampleMode read = SerializerSampleMode::Off;
    SW_EXPECT_TRUE( ValueSerializer::parseTextValue( MutableValueAddress{ &read }, mode._typeName, byBinding.view(), getContext(), mode.findValueBinding() ) );
    SW_EXPECT_TRUE( read == SerializerSampleMode::Fast );

    int32 number = 0;
    SW_EXPECT_TRUE( ValueSerializer::parseTextValue( MutableValueAddress{ &number }, count._typeName, "42", getContext(), count.findValueBinding() ) );
    SW_EXPECT_EQUAL( 42, number );
}

/**
 * @brief [SchemaMigrateTest] JSON · XML 의 버전 쓰기는 판을 앞(JSON 첫 키 · XML 루트 속성)에 싣고 같은 판으로 왕복한다. 다른 판은 `VersionMismatch` 이고,
 *        텍스트 쓰기에 모르는 칸 다시 싣기를 주면 쓰지 않는다(바이너리만 싣는다)
 */
SW_TEST_CASE( SchemaMigrateTest, TextVersionedParamsRoundTripAndJudgeTheVersion )
{
    SerializerSample source;
    source._count = 12;

    const expected<string> json = JSONSerializer::serialize( &source, getSampleType(), SerializeWriteParams::versioned( 3 ) );
    SW_REQUIRE_TRUE( json.has_value() );
    SW_EXPECT_EQUAL( size_t{ 0 }, json->find( R"({"_schemaVersion":3,)" ) );
    const string xml = XMLSerializer::serialize( &source, getSampleType(), SerializeWriteParams::versioned( 3 ) );
    SW_EXPECT_TRUE( xml.find( R"(_schemaVersion="3")" ) != string::npos );

    SerializerSample    fromJSON;
    const SerializeRead jsonRead = JSONSerializer::deserialize( &fromJSON, getSampleType(), *json, SerializeReadParams::versioned( 3, ReadStrictness::Soft ) );
    SW_EXPECT_TRUE( jsonRead.isRead() );
    SW_EXPECT_EQUAL( 3u, jsonRead._readVersion );
    SW_EXPECT_EQUAL( 12, fromJSON._count );
    SerializerSample fromXML;
    SW_EXPECT_TRUE( XMLSerializer::deserialize( &fromXML, getSampleType(), xml, SerializeReadParams::versioned( 3, ReadStrictness::Strict ) ).isRead() );
    SW_EXPECT_EQUAL( 12, fromXML._count );

    SW_EXPECT_LOG( "Schema.VersionMismatch" ); // JSON · XML 하나씩
    SW_EXPECT_LOG( "Schema.VersionMismatch" );
    SerializerSample other;
    SW_EXPECT_TRUE( JSONSerializer::deserialize( &other, getSampleType(), *json, SerializeReadParams::versioned( 4, ReadStrictness::Soft ) )._result == SerializeReadResult::VersionMismatch );
    SW_EXPECT_TRUE( XMLSerializer::deserialize( &other, getSampleType(), xml, SerializeReadParams::versioned( 4, ReadStrictness::Soft ) )._result == SerializeReadResult::VersionMismatch );

    const vector<SchemaOrphanValue> listUnknown;
    SW_EXPECT_FALSE( JSONSerializer::serialize( &source, getSampleType(), SerializeWriteParams().withUnknown( listUnknown ) ).has_value() );
    SW_EXPECT_LOG( "XMLSerializer.KeptUnknownNotWritable" );
    SW_EXPECT_TRUE( XMLSerializer::serialize( &source, getSampleType(), SerializeWriteParams().withUnknown( listUnknown ) ).empty() );
}

/**
 * @brief [ValueSerializerTest] 시각 칸(`UnixMilliseconds` · `MonotonicNanoseconds`)은 바이너리 · JSON 으로 왕복하고, JSON 글은 같은 이름의 int64 칸과 같은 틱 수다.
 *        int64 칸으로 쓴 옛 바이너리도 시각 칸으로 읽힌다(값 바이트가 int64 틱 그대로라서)
 */
SW_TEST_CASE( ValueSerializerTest, TimePointRoundTripsAsTickCount )
{
    const TypeInfo&      timeType = *SerializerSampleTime::StaticType();
    SerializerSampleTime source;
    source._time      = UnixMilliseconds{ 1700000000123 };
    source._monotonic = MonotonicNanoseconds{ -42 };

    vector<uint8> bytes;
    SW_REQUIRE_TRUE( BinarySerializer::serialize( &source, timeType, bytes, {}, getContext() ) );
    SerializerSampleTime fromBinary;
    SW_REQUIRE_TRUE( BinarySerializer::deserialize( &fromBinary, timeType, bytes.data(), bytes.size() ).isRead() );
    SW_EXPECT_TRUE( fromBinary._time == source._time );
    SW_EXPECT_TRUE( fromBinary._monotonic == source._monotonic );

    const expected<string> json = JSONSerializer::serialize( &source, timeType );
    SW_REQUIRE_TRUE( json.has_value() );
    SerializerSampleTime fromJSON;
    SW_REQUIRE_TRUE( JSONSerializer::deserialize( &fromJSON, timeType, *json ).isRead() );
    SW_EXPECT_TRUE( fromJSON._time == source._time );
    SW_EXPECT_TRUE( fromJSON._monotonic == source._monotonic );

    // 옮기기 전 모양(int64 칸)과 JSON 글이 같다 — 키는 PROPERTY( Name ) 로 지킨 옛 이름, 값은 틱 수다.
    SerializerSampleTickCount legacy;
    legacy._timeMs                    = 1700000000123;
    legacy._monotonic                 = -42;
    const expected<string> legacyJSON = JSONSerializer::serialize( &legacy, *SerializerSampleTickCount::StaticType() );
    SW_REQUIRE_TRUE( legacyJSON.has_value() );
    SW_EXPECT_EQUAL( *legacyJSON, *json );

    vector<uint8> legacyBytes;
    SW_REQUIRE_TRUE( BinarySerializer::serialize( &legacy, *SerializerSampleTickCount::StaticType(), legacyBytes, {}, getContext() ) );
    SerializerSampleTime fromLegacy;
    SW_REQUIRE_TRUE( BinarySerializer::deserialize( &fromLegacy, timeType, legacyBytes.data(), legacyBytes.size() ).isRead() );
    SW_EXPECT_TRUE( fromLegacy._time == source._time );
    SW_EXPECT_TRUE( fromLegacy._monotonic == source._monotonic );
}

/**
 * @brief [ValueSerializerTest] 범위 검사는 시각 칸을 틱 수로, 벡터 칸을 성분마다 본다. 경계 안의 값은 지나가고(음성 대조), 한 틱 · 한 성분만 넘어도 거절한다.
 *        시각 · 벡터는 숫자 갈래가 아니라 예전에는 Min · Max 가 붙어도 범위 검사가 건너뛰었다.
 */
SW_TEST_CASE( ValueSerializerTest, RangeChecksTimePointTicksAndVectorComponents )
{
    const TypeInfo& rangedType = *SerializerSampleRanged::StaticType();

    SerializerSampleRanged inside;
    inside._openAt   = UnixMilliseconds{ 2000 };
    inside._deadline = MonotonicMilliseconds{ 10 };
    inside._offset   = float3( -1.0f, 0.0f, 1.0f );
    inside._listOpenAt.push_back( UnixMilliseconds{ 0 } );
    SW_EXPECT_TRUE( PropertyConstraints::isWithinDeclaredRanges( rangedType, ObjectAddress{ &inside } ) );

    SerializerSampleRanged lateOpen = inside;
    lateOpen._openAt                = UnixMilliseconds{ 2001 };
    vector<string> listError;
    PropertyConstraints::collectRangeErrors( rangedType, ObjectAddress{ &lateOpen }, string(), listError, nullptr );
    SW_REQUIRE_EQUAL( size_t( 1 ), listError.size() );
    SW_EXPECT_TRUE( listError[0].find( "_openAt = " ) != string::npos );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_FALSE( PropertyConstraints::isWithinDeclaredRanges( rangedType, ObjectAddress{ &lateOpen } ) );

    SerializerSampleRanged earlyDeadline = inside;
    earlyDeadline._deadline              = MonotonicMilliseconds{ 9 };
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_FALSE( PropertyConstraints::isWithinDeclaredRanges( rangedType, ObjectAddress{ &earlyDeadline } ) );

    SerializerSampleRanged negativeOpenAt = inside;
    negativeOpenAt._listOpenAt.push_back( UnixMilliseconds{ -1 } );
    listError.clear();
    PropertyConstraints::collectRangeErrors( rangedType, ObjectAddress{ &negativeOpenAt }, string(), listError, nullptr );
    SW_REQUIRE_EQUAL( size_t( 1 ), listError.size() );
    SW_EXPECT_TRUE( listError[0].find( "_listOpenAt[1] = " ) != string::npos );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_FALSE( PropertyConstraints::isWithinDeclaredRanges( rangedType, ObjectAddress{ &negativeOpenAt } ) );

    SerializerSampleRanged wideOffset = inside;
    wideOffset._offset                = float3( 0.0f, 1.5f, 0.0f );
    listError.clear();
    PropertyConstraints::collectRangeErrors( rangedType, ObjectAddress{ &wideOffset }, string(), listError, nullptr );
    SW_REQUIRE_EQUAL( size_t( 1 ), listError.size() );
    SW_EXPECT_TRUE( listError[0].find( "_offset.y = " ) != string::npos );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_FALSE( PropertyConstraints::isWithinDeclaredRanges( rangedType, ObjectAddress{ &wideOffset } ) );
}

/**
 * @brief [ValueSerializerTest] MaxCount 는 레이아웃 스키마 밖 읽기(JSON · 읽기 공통 끝)에서도 지켜진다. 상한과 같은 길이는 지나가고(음성 대조), 한 글자 · 한 원소만 넘어도 자르지 않고 거절한다.
 * @details 샘플은 상한 없는 목록 칸이 있어 레이아웃 스키마 적격이 아니다 — 스키마 길이 검사(`LayoutFieldCodec::readCount`)를 거치지 않는 칸이다.
 */
SW_TEST_CASE( ValueSerializerTest, MaxCountRejectsLongerValuesOnRead )
{
    const TypeInfo& countedType = *SerializerSampleCounted::StaticType();

    SerializerSampleCounted fits;
    SW_REQUIRE_TRUE( JSONSerializer::deserialize( &fits, countedType, R"({"_name":"abcd","_listValue":[1,2],"_listFree":[1,2,3,4,5]})" ).isRead() );
    SW_EXPECT_EQUAL( string( "abcd" ), fits._name );
    SW_EXPECT_TRUE( PropertyConstraints::isWithinDeclaredRanges( countedType, ObjectAddress{ &fits } ) );

    SerializerSampleCounted longName = fits;
    longName._name                   = "abcde";
    vector<string> listError;
    PropertyConstraints::collectRangeErrors( countedType, ObjectAddress{ &longName }, string(), listError, nullptr );
    SW_REQUIRE_EQUAL( size_t( 1 ), listError.size() );
    SW_EXPECT_TRUE( listError[0].find( "_name has 5 entries, more than MaxCount 4" ) != string::npos );

    SerializerSampleCounted longList = fits;
    longList._listValue.push_back( 3 );
    listError.clear();
    PropertyConstraints::collectRangeErrors( countedType, ObjectAddress{ &longList }, string(), listError, nullptr );
    SW_REQUIRE_EQUAL( size_t( 1 ), listError.size() );
    SW_EXPECT_TRUE( listError[0].find( "_listValue has 3 entries" ) != string::npos );

    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_FALSE( PropertyConstraints::isEveryValueWithinDeclaredRange( countedType, ObjectAddress{ &longList } ) );
    SerializerSampleCounted fromLongName;
    SW_EXPECT_FALSE( JSONSerializer::deserialize( &fromLongName, countedType, R"({"_name":"abcde"})" ).isRead() );
    SerializerSampleCounted fromLongList;
    SW_EXPECT_FALSE( JSONSerializer::deserialize( &fromLongList, countedType, R"({"_listValue":[1,2,3]})" ).isRead() );
}

SW_TEST_FILE_END()
