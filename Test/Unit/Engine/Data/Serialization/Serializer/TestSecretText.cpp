// SecretValueTest — 비밀 값 형식: 글(JSON · XML)에 값이 나가지 않고 가린 글은 값으로 읽히지 않으며, 바이너리 · 고정 배치로는 왕복한다. 지우기와 비교.
#include "pch.h"

#include "Core/Process/Process.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Data/Serialization/Format/SchemaOrphanValue.h"
#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/BinarySerializer.h"
#include "Engine/Data/Serialization/Serializer/JSONSerializer.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"

#include "Foundation/Compression/CompressionCodecType.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Format/SerializeWriteParamsTestAccess.h"
#include "Unit/Engine/Data/Serialization/Serializer/ArchiveTestAccess.h"
#include "Unit/Engine/Data/Serialization/Serializer/Secret32TestAccess.h"
#include "Unit/Engine/Data/Serialization/Serializer/SerializerSample.h"

#include <type_traits>

SW_TEST_FILE_BEGIN( TestSecretText )

using namespace sw;

// 글로 새는 변환이 없다 — 로그 서식 · 문자열 칸에 그대로 넘길 수 없다
static_assert( std::is_convertible_v<SecretText, string_view> == false );
static_assert( std::is_convertible_v<SecretText, string> == false );
static_assert( std::is_convertible_v<Secret32, const uint8*> == false );

namespace
{
    SecretValueSample makeSample()
    {
        SecretValueSample sample;
        sample._visible = 7;
        for ( int32 index = 0; index < Secret32::kSize; ++index )
        {
            sample._digest.reveal()[index] = static_cast<uint8>( 200 + index % 50 );
        }
        sample._password = "hunter2-plain";
        sample._ticket   = SecretBytes( "test-ticket", 11 );
        return sample;
    }
} // namespace

/** @brief [SecretValueTest] JSON · XML 글에는 비밀 값 대신 가린 글이 있고 다른 칸은 그대로다 */
SW_TEST_CASE( SecretValueTest, TextFormatsNeverCarryTheValue )
{
    const SecretValueSample sample = makeSample();
    const expected<string>  json   = JSONSerializer::serialize( &sample, *SecretValueSample::StaticType() );
    SW_REQUIRE_TRUE( json.has_value() );
    const string xml = XMLSerializer::serialize( &sample, *SecretValueSample::StaticType() );
    for ( const string& text : { *json, xml } )
    {
        SW_EXPECT_TRUE( text.find( "hunter2" ) == string::npos );
        SW_EXPECT_TRUE( text.find( "200" ) == string::npos ); // 다이제스트 첫 바이트
        SW_EXPECT_TRUE( text.find( kSecretRedactedText ) != string::npos );
        SW_EXPECT_TRUE( text.find( "7" ) != string::npos );
    }

    // 가린 글을 값으로 읽지 않는다
    SecretText restored;
    SW_EXPECT_FALSE( ValueSerializer::parseTextValue( MutableValueAddress{ &restored }, SecretText::StaticType()->_name, kSecretRedactedText,
                                                      SerializeContext::getDefault( SerializePurpose::Authoring ) ) );
    SW_EXPECT_TRUE( restored.empty() );
}

/**
 * @brief [SecretValueTest] 글에 비밀 원문이 적혀 있으면 읽지 못한 칸(orphan)이 되지만, orphan 글에는 원문 대신 가린 글이 남는다
 * @details 변이: orphan 이 원문을 그대로 들어 `Serialization.OrphanValue` 오류 로그 · 다시 쓰기로 비밀이 나갔다.
 */
SW_TEST_CASE( SecretValueTest, UnreadableSecretOrphanCarriesNoValue )
{
    const SecretValueSample sample = makeSample();
    const expected<string>  json   = JSONSerializer::serialize( &sample, *SecretValueSample::StaticType() );
    SW_REQUIRE_TRUE( json.has_value() );
    const string_view whole( *json );
    const size_t      redacted = whole.find( kSecretRedactedText );
    SW_REQUIRE_TRUE( redacted != string_view::npos );
    string text( whole.substr( 0, redacted ) );
    text += "hunter2-plain";
    text += whole.substr( redacted + string_view( kSecretRedactedText ).size() );

    SecretValueSample         read;
    vector<SchemaOrphanValue> listOrphan;
    (void)JSONSerializer::deserialize( &read, *SecretValueSample::StaticType(), text, SerializeReadParams::soft( listOrphan ) );
    SW_REQUIRE_TRUE( listOrphan.empty() == false );
    for ( const SchemaOrphanValue& orphan : listOrphan )
    {
        SW_EXPECT_TRUE( orphan._text.find( "hunter2" ) == string::npos );
    }
}

/**
 * @brief [SecretValueTest] 비밀을 품은 구조체 칸 · 구조체 원소가 칸째 orphan 이 되어도 orphan 글에는 그 안의 비밀 원문이 없다
 * @details 변이: 칸의 직접 형식만 비밀인지 보면 구조체 칸의 원문(안쪽 비밀번호 포함)이 그대로 orphan 에 남는다.
 */
SW_TEST_CASE( SecretValueTest, StructHoldingASecretOrphansWithoutTheValue )
{
    // `_digest` 는 글로 읽지 못해 안쪽 객체가 실패하고, 바깥 칸의 원문 전체가 orphan 으로 간다
    const string_view kInner = R"({"_visible":7,"_digest":"[redacted]","_password":"hunter2-plain"})";
    string            text   = "{\"_inner\":";
    text += kInner;
    text += ",\"_listInner\":[";
    text += kInner;
    text += "]}";

    SecretHolderSample        read;
    vector<SchemaOrphanValue> listOrphan;
    (void)JSONSerializer::deserialize( &read, *SecretHolderSample::StaticType(), text, SerializeReadParams::soft( listOrphan ) );
    SW_REQUIRE_TRUE( listOrphan.empty() == false );
    for ( const SchemaOrphanValue& orphan : listOrphan )
    {
        SW_EXPECT_TRUE( orphan._text.find( "hunter2" ) == string::npos );
    }
}

/**
 * @brief [SecretValueTest] JSON 의 `SecretText` 칸은 적힌 글을 값으로 읽고(설정 파일의 개발 계정 비밀번호), 가린 글은 값으로 받지 않는다
 * @details 변이: 가린 글을 받으면 글로 쓴 문서를 다시 읽을 때 "[redacted]" 가 비밀번호가 된다.
 */
SW_TEST_CASE( SecretValueTest, JSONReadsASecretTextFieldButNotTheRedactedText )
{
    SecretValueSample         read;
    vector<SchemaOrphanValue> listOrphan;
    (void)JSONSerializer::deserialize( &read, *SecretValueSample::StaticType(), R"({"_visible":7,"_password":"hunter2-plain"})", SerializeReadParams::soft( listOrphan ) );
    SW_EXPECT_TRUE( read._password.reveal() == "hunter2-plain" );
    SW_EXPECT_TRUE( listOrphan.empty() );

    SecretValueSample redacted;
    listOrphan.clear();
    (void)JSONSerializer::deserialize( &redacted, *SecretValueSample::StaticType(), R"({"_password":"[redacted]"})", SerializeReadParams::soft( listOrphan ) );
    SW_EXPECT_TRUE( redacted._password.empty() );
    SW_EXPECT_TRUE( listOrphan.size() == 1 );
}

/**
 * @brief [SecretValueTest] JSON 의 `Secret32` · `SecretBytes` 칸은 글을 받지 않는다 — 앞 값이 그대로이고 칸은 읽지 못한 칸(orphan)이 된다
 * @details 변이: 비밀 형식이면 모두 `SecretText` 로 읽으면 32 바이트 배열 · vector 의 메모리를 글 객체로 덮어쓴다.
 */
SW_TEST_CASE( SecretValueTest, JSONLeavesByteSecretsUntouched )
{
    const SecretValueSample   sample = makeSample();
    SecretValueSample         read   = sample;
    vector<SchemaOrphanValue> listOrphan;
    (void)JSONSerializer::deserialize( &read, *SecretValueSample::StaticType(), R"({"_digest":"plain-digest-text-longer-than-a-small-buffer","_ticket":"plain-ticket"})",
                                       SerializeReadParams::soft( listOrphan ) );
    SW_EXPECT_TRUE( Secret32TestAccess::isEqual( read._digest, sample._digest ) );
    SW_EXPECT_TRUE( read._ticket.isEqual( sample._ticket ) );
    SW_EXPECT_TRUE( listOrphan.size() == 2 );
}

/** @brief [SecretValueTest] 바이너리와 고정 배치는 값을 그대로 왕복한다 */
SW_TEST_CASE( SecretValueTest, BinaryFormatsRoundTrip )
{
    const SecretValueSample sample = makeSample();
    vector<uint8>           bytes;
    SW_REQUIRE_TRUE( BinarySerializer::serialize( &sample, *SecretValueSample::StaticType(), bytes ) );
    SecretValueSample fromBinary;
    SW_REQUIRE_TRUE( BinarySerializer::deserialize( &fromBinary, *SecretValueSample::StaticType(), bytes.data(), bytes.size() ).isRead() );
    SW_EXPECT_TRUE( Secret32TestAccess::isEqual( fromBinary._digest, sample._digest ) );
    SW_EXPECT_TRUE( fromBinary._password.reveal() == "hunter2-plain" );
    SW_EXPECT_TRUE( fromBinary._ticket.reveal() == sample._ticket.reveal() );

    BitWriter writer;
    SW_REQUIRE_TRUE( LayoutSerializer::write( sample, writer ) );
    const vector<uint8>& fixedBytes = writer.getBytes();
    BitReader            reader( fixedBytes.data(), static_cast<int32>( fixedBytes.size() ) );
    SecretValueSample    fromFixed;
    SW_REQUIRE_TRUE( LayoutSerializer::read( reader, fromFixed ) == LayoutReadResult::Ok );
    SW_EXPECT_TRUE( Secret32TestAccess::isEqual( fromFixed._digest, sample._digest ) );
    SW_EXPECT_TRUE( fromFixed._password.reveal() == "hunter2-plain" );
    SW_EXPECT_TRUE( fromFixed._ticket.reveal() == sample._ticket.reveal() );
}

/**
 * @brief [SecretValueTest] 비밀 아카이브(판 올림 단계의 새 본문)의 객체 쓰기는 값을 그대로 싣고 되읽으며, 압축은 거절한다
 * @details 변이: 비밀 아카이브도 압축 섹션을 받으면 지우지 않는 압축 버퍼에 비밀이 남는다.
 */
SW_TEST_CASE( SecretValueTest, SecretArchiveWritesObjectsUncompressed )
{
    const SecretValueSample sample  = makeSample();
    const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
    Archive                 archive = Archive::makeSecret();
    SW_REQUIRE_TRUE( ArchiveTestAccess::serializeObject( archive, sample, SerializeFormat::Binary, SerializeWriteParams{}, context ) );
    Archive           reader( archive.getData(), archive.getSize() );
    SecretValueSample read;
    SW_REQUIRE_TRUE( ArchiveTestAccess::deserializeObject( reader, read, SerializeFormat::Binary, SerializeReadParams{}, context ) );
    SW_EXPECT_TRUE( read._password.reveal() == "hunter2-plain" );
    SW_EXPECT_TRUE( Secret32TestAccess::isEqual( read._digest, sample._digest ) );

    Archive compressed = Archive::makeSecret();
    SW_EXPECT_LOG( "Archive.SecretCompression" );
    SW_EXPECT_FALSE( ArchiveTestAccess::serializeObject( compressed, sample, SerializeFormat::Binary, SerializeWriteParamsTestAccess::withCompression( SerializeWriteParams{}, CompressionCodecType::LZ4 ), context ) );
}

/** @brief [SecretValueTest] 지우면 값이 없고, 짧은 글로 덮어도 앞 글을 잇지 않으며, 한 바이트만 달라도 같지 않다 */
SW_TEST_CASE( SecretValueTest, WipeAndCompare )
{
    SecretValueSample left  = makeSample();
    SecretValueSample right = left;
    SW_EXPECT_TRUE( Secret32TestAccess::isEqual( left._digest, right._digest ) );
    right._digest.reveal()[31] ^= 1;
    SW_EXPECT_FALSE( Secret32TestAccess::isEqual( left._digest, right._digest ) );

    left._password = "x";
    SW_EXPECT_TRUE( left._password.reveal() == "x" );
    left._password.secureZero();
    left._digest.secureZero();
    SW_EXPECT_TRUE( left._password.empty() );
    SW_EXPECT_TRUE( Secret32TestAccess::isEqual( left._digest, Secret32{} ) );

    // 바이트 비밀을 글로 보는 길은 사본 없이 같은 바이트를 가리킨다(외부 로그인 제공자가 티켓 글을 읽는다)
    SW_EXPECT_TRUE( right._ticket.revealText() == "test-ticket" );
    SW_EXPECT_TRUE( reinterpret_cast<const uint8*>( right._ticket.revealText().data() ) == right._ticket.reveal().data() );
    right._ticket.secureZero();
    SW_EXPECT_TRUE( right._ticket.revealText().empty() );
}

/**
 * @brief [SecretValueTest] 글 비밀 대조(OAuth state): 앞부분만 맞거나 길이가 다른 값은 같지 않고, 빈 비밀은 빈 글과만 같다
 * @details 변이: 짧은 쪽 길이까지만 비교하면 위조한 state 의 앞부분("abc")이 통과한다.
 */
SW_TEST_CASE( SecretValueTest, TextCompareRefusesPrefixesAndOtherLengths )
{
    const SecretText state( "abcdef0123" );
    SW_EXPECT_TRUE( state.isEqual( "abcdef0123" ) );
    SW_EXPECT_FALSE( state.isEqual( "abc" ) );
    SW_EXPECT_FALSE( state.isEqual( "abcdef01234" ) );
    SW_EXPECT_FALSE( state.isEqual( "abcdef0124" ) );
    SW_EXPECT_FALSE( state.isEqual( "" ) );
    SW_EXPECT_TRUE( SecretText{}.isEqual( "" ) );
}

/** @brief [SecretValueTest] 켜고 끄는 키 · 토큰: 변수가 있으면 `SecretText` 에 담고, 없으면 앞 값을 지운 채 false 이며 로그를 남기지 않는다(서버 운영 토큰 · 클라이언트 텔레메트리 키) */
SW_TEST_CASE( SecretValueTest, OptionalEnvironmentTokenIsReadIntoASecretText )
{
    constexpr const utf8* kName = "SW_TEST_SECRET_TOKEN_VALUE_7F3C";
    SW_REQUIRE_TRUE( Process::trySetEnvironment( kName, "ops-token-abc" ) );
    SecretText token;
    SW_EXPECT_TRUE( SecretText::tryReadEnvironmentNonEmpty( kName, token ) );
    SW_EXPECT_TRUE( token.reveal() == "ops-token-abc" );

    SW_EXPECT_TRUE( Process::tryUnsetEnvironment( kName ) );
    SW_EXPECT_FALSE( SecretText::tryReadEnvironmentNonEmpty( kName, token ) );
    SW_EXPECT_TRUE( token.empty() );
    SW_EXPECT_FALSE( SecretText::tryReadEnvironmentNonEmpty( "", token ) );
}

SW_TEST_FILE_END()
