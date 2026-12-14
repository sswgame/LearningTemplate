#include "pch.h"

#include "Core/Base/Duration.h"
#include "Core/File/FileUtil.h"
#include "Core/Serialization/JSONWriter.h"
#include "Core/Serialization/ReadLimits.h"

#include "Engine/Serialization/JSON/JSONDocument.h"
#include "Engine/Serialization/Serializer/SecretText.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestJSONDocument )

// JSONDocumentTest — 네트워크 · 데이터 파일의 JSON 입구: 형 읽기(정수 범위 · 없는 멤버는 폴백 없이 오류), 키 순서 보존, 쓰기기와의 왕복,
// 깨진 글과 아주 깊은 중첩(믿을 수 없는 입력이 스택을 다 쓰는 모양), 잘못된 UTF-8 쓰기(예외 대신 오류 값)(nogpu).

/**
 * @brief [JSONDocumentTest] 비밀 읽기는 글 멤버를 지우는 형식으로 바로 옮기고, 글이 아니거나 비면 false 다. `secureZero` 뒤 문서는 비어 있다
 */
SW_TEST_CASE( JSONDocumentTest, SecretReadAndWipe )
{
    sw::JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( R"({"private_key": "-----BEGIN TEST-----", "empty": "", "count": 7, "nested": {"k": ["a", "b"]}})" ) );
    const sw::JSONValue root = document.getRoot();
    sw::SecretText      secret;
    SW_EXPECT_TRUE( root.readSecret( "private_key", secret ) );
    SW_EXPECT_TRUE( secret.reveal() == "-----BEGIN TEST-----" );
    SW_EXPECT_FALSE( root.readSecret( "empty", secret ) );
    SW_EXPECT_TRUE( secret.empty() ); // 실패한 읽기는 앞 값을 남기지 않는다
    SW_EXPECT_FALSE( root.readSecret( "count", secret ) );
    SW_EXPECT_FALSE( root.readSecret( "absent", secret ) );

    document.secureZero();
    SW_EXPECT_TRUE( document.getRoot().isNull() );
    SW_EXPECT_TRUE( document.parse( R"({"again": 1})" ) ); // 지운 뒤에도 다시 쓸 수 있다
    SW_EXPECT_EQUAL( 1, document.getRoot().get( "again" ).read<int32>().value_or( -1 ) );
}

/**
 * @brief [JSONDocumentTest] 키는 대소문자를 무시해 찾고 철자가 갈리면 경고한다. `set` 은 대소문자만 다른 키를 코드의 철자로 고친다.
 *        한 객체 안에 대소문자만 다른 두 키는 읽기 실패다(둘이 한 칸을 두고 다툰다)
 */
SW_TEST_CASE( JSONDocumentTest, KeysIgnoreCaseAndWarnOnMismatch )
{
    sw::JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( R"({"Child": "ok", "count": 7})" ) );
    const sw::JSONValue root = document.getRoot();
    SW_EXPECT_TRUE( root.get( "Child" ).isValid() );
    SW_EXPECT_LOG( "Serialization.NameCaseMismatch" );
    SW_EXPECT_EQUAL( sw::string( "ok" ), root.get( "child" ).asString() );
    SW_EXPECT_TRUE( root.has( "COUNT" ) );
    SW_EXPECT_EQUAL( sw::string( "ok" ), sw::JSONDocument::extractStringField( R"({"Title":"ok"})", "title" ) );

    root.set( "Count" ).setInt( 8 );
    const sw::vector<sw::string> listName = root.getMemberNames();
    SW_REQUIRE_EQUAL( size_t( 2 ), listName.size() );
    SW_EXPECT_TRUE( listName[0] == "Child" || listName[1] == "Child" );
    SW_EXPECT_TRUE( listName[0] == "Count" || listName[1] == "Count" );
    SW_EXPECT_EQUAL( 8, root.get( "Count" ).read<int32>().value_or( -1 ) );

    SW_EXPECT_LOG( "JSON.ParseError" );
    SW_EXPECT_FALSE( document.parse( R"({"outer": {"width": 1, "Width": 2}})", "case.json" ) );
    SW_EXPECT_TRUE( document.getLastError().find( "differ only in case" ) != sw::string::npos );
}

/**
 * @brief [JSONDocumentTest] 외부 형식 문서(`TextCase::Exact`)는 키를 철자 그대로 찾는다. 대소문자만 다른 두 키는 서로 다른 키로 읽고 파싱 오류 · 경고가 없다.
 *        규칙은 자식 값 · `set` · `matchesKey` 와 이동한 문서에도 따라간다
 */
SW_TEST_CASE( JSONDocumentTest, ExternalKeysAreCaseSensitive )
{
    sw::JSONDocument document{ sw::TextCase::Exact };
    SW_REQUIRE_TRUE( document.parse( R"({"outer": {"width": 1, "Width": 2}, "Kid": "a"})", "external.json" ) );
    const sw::JSONValue outer = document.getRoot().get( "outer" );
    SW_EXPECT_EQUAL( 1, outer.get( "width" ).read<int32>().value_or( -1 ) );
    SW_EXPECT_EQUAL( 2, outer.get( "Width" ).read<int32>().value_or( -1 ) );
    SW_EXPECT_FALSE( outer.has( "WIDTH" ) );
    SW_EXPECT_FALSE( document.getRoot().has( "kid" ) );
    SW_EXPECT_TRUE( outer.matchesKey( "Width", "Width" ) );
    SW_EXPECT_FALSE( outer.matchesKey( "Width", "width" ) );

    // set 은 대소문자만 다른 기존 키를 고치지 않고 새 키를 더한다(외부 형식의 철자를 바꾸지 않는다).
    document.getRoot().set( "kid" ).setString( "b" );
    SW_EXPECT_EQUAL( size_t( 3 ), document.getRoot().size() );
    SW_EXPECT_EQUAL( sw::string( "a" ), document.getRoot().get( "Kid" ).asString() );

    sw::JSONDocument moved = std::move( document );
    SW_REQUIRE_TRUE( moved.tryParse( R"({"Alg": "x", "alg": "RS256"})" ) );
    SW_EXPECT_EQUAL( sw::string( "RS256" ), moved.getRoot().get( "alg" ).asString() );

    // 엔진 데이터 문서는 그대로다. 같은 글이 파싱 오류다.
    sw::JSONDocument engineData;
    SW_EXPECT_FALSE( engineData.tryParse( R"({"Alg": "x", "alg": "RS256"})" ) );
}

/**
 * @brief [JSONDocumentTest] 실패한 다시 읽기(빈 글 · 구문 오류 · 중복 키)는 까닭만 남기고 쓰던 문서를 그대로 둔다. `tryParse` 도 같다
 */
SW_TEST_CASE( JSONDocumentTest, FailedReparseKeepsThePreviousDocument )
{
    sw::JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( R"({"kept": 7})" ) );

    SW_EXPECT_FALSE( document.parse( "", "empty.json" ) );
    SW_EXPECT_TRUE( document.getLastError().find( "empty document" ) != sw::string::npos );
    SW_EXPECT_LOG( "JSON.ParseError" );
    SW_EXPECT_FALSE( document.parse( "{\"kept\": ", "broken.json" ) );
    SW_EXPECT_FALSE( document.parse( R"({"a":1,"a":2})", "dup.json" ) );
    SW_EXPECT_FALSE( document.tryParse( "[1, 2" ) );
    SW_EXPECT_EQUAL( 7, document.getRoot().get( "kept" ).read<int32>().value_or( -1 ) );

    SW_EXPECT_TRUE( document.parse( R"({"next": 1})" ) ); // 성공한 읽기만 바꿔 든다
    SW_EXPECT_TRUE( document.getLastError().empty() );
    SW_EXPECT_EQUAL( 1, document.getRoot().get( "next" ).read<int32>().value_or( -1 ) );
}

/**
 * @brief [JSONDocumentTest] 형 읽기는 맞는 칸만 읽고, 범위 밖 정수 · 다른 형 · 없는 필수 멤버는 오류와 함께 비운다
 */
SW_TEST_CASE( JSONDocumentTest, TypedReadsRefuseWrongValues )
{
    sw::JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( R"({"count": 7, "big": 3000000000, "ratio": 0.5, "name": "x", "flag": true})" ) );
    const sw::JSONValue root = document.getRoot();
    SW_EXPECT_EQUAL( 7, root.get( "count" ).read<int32>().value_or( -1 ) );
    SW_EXPECT_EQUAL( int64( 3000000000ll ), root.get( "big" ).read<int64>().value_or( -1 ) );
    SW_EXPECT_EQUAL( sw::string( "x" ), root.get( "name" ).read<sw::string>().value_or( "" ) );
    SW_EXPECT_TRUE( root.get( "flag" ).read<bool>().value_or( false ) );

    int32      number = 5;
    sw::string text   = "kept";
    SW_EXPECT_LOG( "JSON.WrongType" );
    SW_EXPECT_FALSE( root.readMember( "big", sw::Requirement::Required, number ) );   // int32 범위 밖
    SW_EXPECT_FALSE( root.readMember( "ratio", sw::Requirement::Optional, number ) ); // 정수 칸의 실수는 선택이어도 오류다
    SW_EXPECT_FALSE( root.readMember( "count", sw::Requirement::Required, text ) );
    SW_EXPECT_LOG( "JSON.MissingRequired" );
    SW_EXPECT_FALSE( root.readMember( "absent", sw::Requirement::Required, number ) );

    SW_EXPECT_TRUE( root.readMember( "absent", sw::Requirement::Optional, number ) ); // 없으면 넣어 둔 값을 두고 true
    SW_EXPECT_EQUAL( 5, number );
    SW_EXPECT_EQUAL( sw::string( "kept" ), text ); // 읽지 못한 칸은 값을 바꾸지 않는다
}
/**
 * @brief [JSONDocumentTest] 시간 길이 멤버는 부르는 쪽이 준 단위로 읽고(키 이름은 단위를 정하지 않는다), int64 나노초를 넘으면 값을 감지 않고 오류로 거절한다
 */
SW_TEST_CASE( JSONDocumentTest, DurationReadRefusesNanosecondOverflow )
{
    constexpr int64  kSecond      = sw::constant::time::kNanosecondsPerSecond;
    constexpr int64  kMillisecond = sw::constant::time::kNanosecondsPerMillisecond;
    sw::JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( R"({"poll": 3600, "half": 0.5, "negative": -2, "max": 9000000000, "huge": 9300000000, "hugeNegative": -9300000000, "text": "5"})" ) );
    const sw::JSONValue root = document.getRoot();
    sw::Duration        duration;
    SW_REQUIRE_TRUE( root.readMember( "poll", sw::Requirement::Required, kSecond, duration ) );
    SW_EXPECT_TRUE( duration == sw::Duration::fromSeconds( 3600 ) );
    SW_REQUIRE_TRUE( root.readMember( "poll", sw::Requirement::Required, kMillisecond, duration ) ); // 같은 수라도 단위가 다르면 다른 길이다
    SW_EXPECT_TRUE( duration == sw::Duration::fromMilliseconds( 3600 ) );
    SW_REQUIRE_TRUE( root.readMember( "half", sw::Requirement::Required, kMillisecond, duration ) );
    SW_EXPECT_EQUAL( int64( 500'000 ), duration.toNanoseconds() );
    SW_REQUIRE_TRUE( root.readMember( "negative", sw::Requirement::Required, kSecond, duration ) );
    SW_EXPECT_TRUE( duration == sw::Duration::fromSeconds( -2 ) );
    SW_REQUIRE_TRUE( root.readMember( "max", sw::Requirement::Required, kSecond, duration ) );
    SW_EXPECT_TRUE( duration == sw::Duration::fromSeconds( int64( 9'000'000'000 ) ) );
    SW_EXPECT_TRUE( root.readMember( "absent", sw::Requirement::Optional, kSecond, duration ) ); // 없으면 넣어 둔 값을 두고 true

    const sw::Duration before = duration;
    SW_EXPECT_LOG( "JSON.DurationOutOfRange" );
    SW_EXPECT_FALSE( root.readMember( "huge", sw::Requirement::Required, kSecond, duration ) );
    SW_EXPECT_FALSE( root.readMember( "hugeNegative", sw::Requirement::Optional, kSecond, duration ) );
    SW_EXPECT_LOG( "JSON.WrongType" );
    SW_EXPECT_FALSE( root.readMember( "text", sw::Requirement::Required, kSecond, duration ) );
    SW_EXPECT_LOG( "JSON.MissingRequired" );
    SW_EXPECT_FALSE( root.readMember( "absent", sw::Requirement::Required, kSecond, duration ) );
    SW_EXPECT_TRUE( duration == before );
}

/**
 * @brief [JSONDocumentTest] 키 순서를 지키고, 쓰기기로 쓴 글을 다시 읽으면 같은 값이다
 */
SW_TEST_CASE( JSONDocumentTest, KeepsOrderAndRoundTripsTheWriter )
{
    sw::JSONWriter writer;
    writer.beginObject();
    writer.key( "zeta" );
    writer.valueInt( -3 );
    writer.key( "alpha" );
    writer.valueString( "quote\" and \\ and \n" );
    writer.key( "list" );
    writer.beginArray();
    writer.valueFloat( 1.25 );
    writer.valueNull();
    writer.endArray();
    writer.endObject();
    const sw::optional<sw::JSONText> text = writer.finish();
    SW_REQUIRE_TRUE( text.has_value() );

    sw::JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( text->view() ) );
    const sw::vector<sw::string> listName = document.getRoot().getMemberNames();
    SW_REQUIRE_EQUAL( size_t( 3 ), listName.size() );
    SW_EXPECT_EQUAL( sw::string( "zeta" ), listName[0] );
    SW_EXPECT_EQUAL( sw::string( "quote\" and \\ and \n" ), document.getRoot().get( "alpha" ).asString() );
    SW_EXPECT_TRUE( document.getRoot().get( "list" ).at( 1 ).isNull() );
    SW_EXPECT_FALSE( document.getRoot().get( "list" ).at( 2 ).isValid() ); // 범위 밖은 무효 핸들
}

/**
 * @brief [JSONDocumentTest] 깨진 글은 거절하고, 아주 깊은 중첩(10 만 겹)도 프로세스를 죽이지 않는다
 */
SW_TEST_CASE( JSONDocumentTest, SurvivesMalformedAndDeepInput )
{
    sw::JSONDocument document;
    SW_EXPECT_FALSE( document.tryParse( "{\"a\": }" ) );
    SW_EXPECT_FALSE( document.tryParse( "[1, 2" ) );
    SW_EXPECT_FALSE( document.tryParse( "{\"a\": 1} trailing" ) );

    constexpr size_t kDepth = 100000;
    sw::string       deep( kDepth, '[' );
    deep.append( kDepth, ']' );
    (void)document.tryParse( deep ); // 받든 거절하든 — 스택을 다 써 죽지만 않으면 된다
    sw::JSONDocument after;
    SW_EXPECT_TRUE( after.parse( "{}" ) );
}

/**
 * @brief [JSONDocumentTest] 잘못된 UTF-8 이 든 문서는 dump 가 오류 값을 돌려주고(예외로 프로세스가 끝나지 않는다), 파일을 덮지 않으며, describe 는 U+FFFD 로 바꿔 쓴다
 */
SW_TEST_CASE( JSONDocumentTest, DumpSurvivesInvalidUTF8 )
{
    sw::JSONDocument    document;
    const sw::JSONValue root = document.makeObject();
    root.set( "ok" ).setString( "\xED\x95\x9C" ); // "한" - 올바른 3 바이트
    SW_EXPECT_TRUE( document.dump().has_value() );

    root.set( "name" ).setString( "cut\xED\x95" ); // 잘린 UTF-8 (setString 은 바이트를 검사하지 않는다)
    const sw::expected<sw::string> dumped = document.dump( 2 );
    SW_REQUIRE_FALSE( dumped.has_value() );
    SW_EXPECT_TRUE( dumped.error().kind() == sw::ErrorKind::InvalidArgument );
    SW_EXPECT_FALSE( root.get( "name" ).dump().has_value() ); // 서브트리도 같은 규칙

    const sw::string described = root.describe();
    SW_EXPECT_TRUE( described.find( "\xEF\xBF\xBD" ) != sw::string::npos ); // U+FFFD

    sw::JSONDocument    badKey;
    const sw::JSONValue badKeyRoot = badKey.makeObject();
    badKeyRoot.set( "\xFF" ).setInt( 1 ); // 키도 같은 규칙
    SW_EXPECT_FALSE( badKey.dump().has_value() );

    const sw::AbsolutePath path = sw::test::makeScratchPath( "InvalidUTF8.json" );
    SW_REQUIRE_TRUE( sw::FileUtil::writeFile( path, "{\"keep\":1}" ).has_value() );
    SW_EXPECT_LOG( "JSONDocument.DumpFailed" );
    SW_EXPECT_FALSE( document.saveToFile( path, 2 ) );
    sw::string kept;
    SW_REQUIRE_TRUE( sw::FileUtil::readTextFile( path, kept ).has_value() );
    SW_EXPECT_EQUAL( sw::string( "{\"keep\":1}" ), kept ); // 있던 파일을 덮지 않는다
}

/**
 * @brief [JSONDocumentTest] 같은 객체의 중복 키와 256 단계를 넘는 중첩은 읽기 실패다
 * @details 예전에는 중복 키를 받아 나중 값으로 덮었고(손으로 고친 데이터의 두 번째 칸이 조용히 이긴다), 중첩 깊이에 한도가 없었다.
 */
SW_TEST_CASE( JSONDocumentTest, StrictReadRejectsDuplicateKeysAndDeepNesting )
{
    sw::JSONDocument document;
    SW_EXPECT_TRUE( document.tryParse( R"({"a":1,"b":{"a":2}})" ) ); // 다른 객체의 같은 이름은 중복이 아니다
    SW_EXPECT_FALSE( document.tryParse( R"({"a":1,"a":2})" ) );
    SW_EXPECT_FALSE( document.tryParse( R"([{"x":{"k":1,"k":1}}])" ) );

    sw::string deep;
    for ( int32 level = 0; level < 300; ++level )
    {
        deep += '[';
    }
    for ( int32 level = 0; level < 300; ++level )
    {
        deep += ']';
    }
    SW_EXPECT_FALSE( document.tryParse( deep ) );
    {
        SW_EXPECT_LOG( "JSON.ParseError" );
        SW_EXPECT_FALSE( document.parse( R"({"a":1,"a":2})", "dup.json" ) );
    }
}

/**
 * @brief [JSONDocumentTest] 문서 입구는 상한 바이트 · 값 수까지 받고 하나라도 넘으면 거절한다(`parse` · `tryParse` 둘 다)
 */
SW_TEST_CASE( JSONDocumentTest, DocumentLimitsRefuseOversizedInput )
{
    const auto makeArray = []( uint64 valueCount ) // 배열 하나와 원소 `valueCount - 1` 개
    {
        sw::string text( "[" );
        for ( uint64 index = 1; index < valueCount; ++index )
        {
            text.append( index == 1 ? "0" : ",0" );
        }
        text.append( "]" );
        return text;
    };
    sw::JSONDocument document;
    SW_EXPECT_TRUE( document.tryParse( makeArray( sw::ReadLimits::kMaxDocumentNodeCount ) ) );
    SW_EXPECT_EQUAL( static_cast<size_t>( sw::ReadLimits::kMaxDocumentNodeCount - 1 ), document.getRoot().size() );
    SW_EXPECT_FALSE( document.tryParse( makeArray( sw::ReadLimits::kMaxDocumentNodeCount + 1 ) ) );

    sw::string padded( "[0]" );
    padded.append( static_cast<size_t>( sw::ReadLimits::kMaxDocumentByteCount ) - padded.size(), ' ' );
    SW_EXPECT_TRUE( document.tryParse( padded ) );
    padded.push_back( ' ' );
    SW_EXPECT_FALSE( document.tryParse( padded ) );
    SW_EXPECT_LOG( "JSON.ParseError" );
    SW_EXPECT_FALSE( document.parse( padded, "big.json" ) );
    SW_EXPECT_TRUE( document.getLastError().find( "big.json" ) != sw::string::npos );
}

/**
 * @brief [JSONDocumentTest] `setNull` 은 있던 값을 null 로 바꾼다 — 형이 바뀌고 이웃 멤버는 그대로다
 */
SW_TEST_CASE( JSONDocumentTest, SetNullReplacesTheValue )
{
    sw::JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( R"({"name": "x", "count": 7})" ) );
    const sw::JSONValue name = document.getRoot().get( "name" );
    SW_REQUIRE_TRUE( name.isString() );
    name.setNull();
    SW_EXPECT_TRUE( document.getRoot().get( "name" ).isNull() );
    SW_EXPECT_TRUE( document.getRoot().get( "count" ).isNumber() );
}

/**
 * @brief [JSONDocumentTest] `extractStringField` 는 최상위 객체의 스칼라 필드만 글로 낸다 — 글은 내용, 수는 적힌 값이고, 객체 · 배열 · 없는 필드 · 객체가 아닌 글은 빈 글이다
 */
SW_TEST_CASE( JSONDocumentTest, ExtractStringFieldReadsTopLevelScalars )
{
    constexpr const utf8* kText = R"({"name": "knight", "count": 7, "nested": {"name": "inner"}, "list": [1, 2]})";
    SW_EXPECT_EQUAL( sw::string( "knight" ), sw::JSONDocument::extractStringField( kText, "name" ) );
    SW_EXPECT_EQUAL( sw::string( "7" ), sw::JSONDocument::extractStringField( kText, "count" ) );
    SW_EXPECT_TRUE( sw::JSONDocument::extractStringField( kText, "nested" ).empty() );
    SW_EXPECT_TRUE( sw::JSONDocument::extractStringField( kText, "list" ).empty() );
    SW_EXPECT_TRUE( sw::JSONDocument::extractStringField( kText, "absent" ).empty() );
    SW_EXPECT_TRUE( sw::JSONDocument::extractStringField( "[1, 2]", "name" ).empty() ); // 최상위가 객체가 아니다
}

/**
 * @brief [JSONDocumentTest] `JSONValue::forEachObjectInArray` 는 이름 붙은 배열의 객체 원소만 원래 순번과 함께 넘긴다 — 객체가 아닌 원소는 건너뛰고, 배열이 없거나 배열이 아니면 부르지 않는다
 * @details 순번은 건너뛴 원소도 센 배열 안 자리다(id 가 없는 원소에 순번을 기본값으로 쓰는 에셋이 있다).
 */
SW_TEST_CASE( JSONDocumentTest, ForEachObjectInArraySkipsNonObjects )
{
    sw::JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( R"({"nodes": [{"id": 1}, 5, "text", {"id": 2}], "scalar": 3})" ) );
    const sw::JSONValue root = document.getRoot();

    sw::vector<size_t> listIndex;
    sw::vector<int32>  listID;
    root.forEachObjectInArray( "nodes", [&]( const sw::JSONValue& element, size_t index )
    {
        listIndex.push_back( index );
        listID.push_back( element.get( "id" ).read<int32>().value_or( -1 ) );
    } );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listIndex.size() );
    SW_EXPECT_EQUAL( size_t{ 0 }, listIndex[0] );
    SW_EXPECT_EQUAL( size_t{ 3 }, listIndex[1] );
    SW_EXPECT_EQUAL( 1, listID[0] );
    SW_EXPECT_EQUAL( 2, listID[1] );

    uint32 callCount = 0;
    root.forEachObjectInArray( "scalar", [&]( const sw::JSONValue&, size_t )
    {
        ++callCount;
    } );
    root.forEachObjectInArray( "absent", [&]( const sw::JSONValue&, size_t )
    {
        ++callCount;
    } );
    SW_EXPECT_EQUAL( 0u, callCount );
}

SW_TEST_FILE_END()
