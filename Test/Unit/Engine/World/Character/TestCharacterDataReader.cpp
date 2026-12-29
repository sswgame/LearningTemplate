// CharacterDataReaderTest — 캐릭터 데이터 읽개의 루트 찾기, 오류 모으기, 한 길 로드, 쓰기 형식(nogpu).
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/World/Character/CharacterDataReader.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestCharacterDataReader )

using namespace sw;

namespace
{
    /** @struct CharacterDataReaderTestAccess @brief `CharacterDataReader` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CharacterDataReaderTestAccess
    {
        static constexpr const utf8* kParseRoot = "parseRoot";

        static bool parseRoot( CharacterDataReader& self, XMLDocument& outDocument, string_view xmlText, const utf8* pRootName, XMLNode& outRoot ) { return test::ReflectedMethod<bool( XMLDocument&, string_view, const utf8*, XMLNode& )>::call( self, kParseRoot, outDocument, xmlText, pRootName, outRoot ); }
    };
} // namespace

/** @brief [CharacterDataReaderTest] 루트: 찾으면 true 이고, 다른 루트는 오류로 모은 뒤 finish 가 id 로 낸다 */
SW_TEST_CASE( CharacterDataReaderTest, RootStatus )
{
    SW_EXPECT_LOG( "Character.RootMissing" );
    XMLDocument         document;
    XMLNode             root;
    CharacterDataReader reader( "test" );
    SW_EXPECT_TRUE( CharacterDataReaderTestAccess::parseRoot( reader, document, "<Character/>", "Character", root ) );
    SW_EXPECT_FALSE( reader.hasError() );
    SW_EXPECT_TRUE( reader.finish() );

    XMLDocument         other;
    CharacterDataReader wrong( "test" );
    SW_EXPECT_FALSE( CharacterDataReaderTestAccess::parseRoot( wrong, other, "<Other/>", "Character", root ) );
    SW_EXPECT_TRUE( wrong.hasError() );
    SW_EXPECT_FALSE( wrong.finish() );
}

/** @brief [CharacterDataReaderTest] 모르는 속성 · 모르는 원소는 종류마다 오류로 모은다(값은 리플렉션 칸으로만 읽으므로 속성 손 읽기 입구는 없다) */
SW_TEST_CASE( CharacterDataReaderTest, UnknownNamesCollectErrors )
{
    SW_EXPECT_LOG( "Character.UnknownAttribute" );
    SW_EXPECT_LOG( "Character.ElementUnknown" );
    XMLDocument         document;
    XMLNode             root;
    CharacterDataReader reader( "test" );
    SW_REQUIRE_TRUE( CharacterDataReaderTestAccess::parseRoot( reader, document, "<C known=\"1\"/>", "C", root ) );
    reader.reportUnexpectedAttributes( root );
    reader.reportUnknownElement( root );
    SW_EXPECT_EQUAL( size_t( 2 ), reader.getIssues().getIssues().size() );
    SW_EXPECT_FALSE( reader.finish() );
}

/** @brief [CharacterDataReaderTest] 쓰기 형식: 음의 0 을 쓰지 않고, 회전은 도 단위로 쓴 글을 다시 읽으면 같은 회전이다 */
SW_TEST_CASE( CharacterDataReaderTest, FormatsRoundTrip )
{
    SW_EXPECT_EQUAL( string( "0" ), CharacterDataReader::formatFloat( -0.0f ) );
    SW_EXPECT_EQUAL( string( "1.5" ), CharacterDataReader::formatFloat( 1.5f ) );
    SW_EXPECT_EQUAL( string( "1 0 -2.5" ), CharacterDataReader::formatFloat3( float3{ 1.0f, 0.0f, -2.5f } ) );

    XMLDocument         document;
    XMLNode             root;
    CharacterDataReader reader( "test" );
    SW_REQUIRE_TRUE( CharacterDataReaderTestAccess::parseRoot( reader, document, "<C r=\"10 20 30\"/>", "C", root ) );
    quaternion rotation{};
    SW_REQUIRE_TRUE( XMLReadUtil::readAttribute( root, "r", Requirement::Required, reader.getIssues(), rotation ) );

    XMLDocument                              written;
    XMLNode                                  writtenRoot;
    StringBuilder<constant::buffer::kMax256> xml;
    xml.appendFormat( "<C r=\"%#\"/>", CharacterDataReader::formatRotation( rotation ) );
    SW_REQUIRE_TRUE( CharacterDataReaderTestAccess::parseRoot( reader, written, xml.view(), "C", writtenRoot ) );
    quaternion again{};
    SW_REQUIRE_TRUE( XMLReadUtil::readAttribute( writtenRoot, "r", Requirement::Required, reader.getIssues(), again ) );
    const float32 dot = rotation._x * again._x + rotation._y * again._y + rotation._z * again._z + rotation._w * again._w;
    SW_EXPECT_NEAR( 1.0f, MathUtil::abs( dot ), 1.0e-4f );
    SW_EXPECT_FALSE( reader.hasError() );
}

/** @brief [CharacterDataReaderTest] 원소 오류: 글 앞에 원소 이름이 붙고(무효 노드는 `?`), 출처 이름은 문맥이 따로 든다 */
SW_TEST_CASE( CharacterDataReaderTest, ElementErrorNamesElement )
{
    XMLDocument         document;
    XMLNode             root;
    CharacterDataReader reader( "test" );
    SW_REQUIRE_TRUE( CharacterDataReaderTestAccess::parseRoot( reader, document, "<C/>", "C", root ) );
    reader.addError( "Character.TestElementError", root, "is wrong" );
    reader.addError( "Character.TestElementError", XMLNode{}, "is wrong" );
    const vector<ValidationIssue>& listIssue = reader.getIssues().getIssues();
    SW_REQUIRE_EQUAL( size_t( 2 ), listIssue.size() );
    SW_EXPECT_EQUAL( string( "<C> is wrong" ), listIssue[0]._message );
    SW_EXPECT_EQUAL( string( "<?> is wrong" ), listIssue[1]._message );
    SW_EXPECT_EQUAL( string( "test" ), listIssue[0]._sourceLabel );
}

namespace
{
    /** @brief `loadStaged` 테스트가 읽는 값입니다. */
    struct StagedLoadTarget
    {
        int32 _value{ 0 };
    };
} // namespace

/** @brief [CharacterDataReaderTest] 한 길 로드: 읽으면 옮기고, 읽기 오류나 다른 루트면 앞 값 그대로다 */
SW_TEST_CASE( CharacterDataReaderTest, StagedLoadKeepsValueOnError )
{
    SW_EXPECT_LOG( "Character.ElementUnknown" );
    SW_EXPECT_LOG( "Character.RootMissing" );
    const auto fnRead = []( StagedLoadTarget& staged, const XMLNode& root, CharacterDataReader& reader )
    {
        (void)XMLReadUtil::readAttribute( root, "value", Requirement::Required, reader.getIssues(), staged._value ); // 오류는 읽개의 문맥에 쌓인다
        for ( const XMLNode child : root.children() )
        {
            reader.reportUnknownElement( child );
        }
    };
    StagedLoadTarget target;
    SW_EXPECT_TRUE( CharacterDataReader::loadStaged( CharacterDataSource::loadFromDetachedText( "<T value=\"3\"/>", "test" ), "T", target, fnRead ) );
    SW_EXPECT_EQUAL( 3, target._value );
    SW_EXPECT_FALSE( CharacterDataReader::loadStaged( CharacterDataSource::loadFromDetachedText( "<T value=\"5\"><X/></T>", "test" ), "T", target, fnRead ) );
    SW_EXPECT_FALSE( CharacterDataReader::loadStaged( CharacterDataSource::loadFromDetachedText( "<Other value=\"5\"/>", "test" ), "T", target, fnRead ) );
    SW_EXPECT_EQUAL( 3, target._value );
}

SW_TEST_FILE_END()
