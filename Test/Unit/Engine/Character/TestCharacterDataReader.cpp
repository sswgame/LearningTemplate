// CharacterDataReaderTest — 캐릭터 데이터 읽개의 필수 · 선택 필드 규칙, 오류 모으기, 쓰기 형식(nogpu).
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Character/CharacterDataReader.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestCharacterDataReader )

using namespace sw;

/** @brief [CharacterDataReaderTest] 루트: 찾으면 true 이고, 다른 루트는 오류로 모은 뒤 finish 가 id 로 낸다 */
SW_TEST_CASE( CharacterDataReaderTest, RootStatus )
{
    SW_EXPECT_LOG( "Character.RootMissing" );
    XMLDocument         document;
    XMLNode             root;
    CharacterDataReader reader( "test" );
    SW_EXPECT_TRUE( reader.parseRoot( document, "<Character/>", "Character", root ) );
    SW_EXPECT_FALSE( reader.hasError() );
    SW_EXPECT_TRUE( reader.finish() );

    XMLDocument         other;
    CharacterDataReader wrong( "test" );
    SW_EXPECT_FALSE( wrong.parseRoot( other, "<Other/>", "Character", root ) );
    SW_EXPECT_TRUE( wrong.hasError() );
    SW_EXPECT_FALSE( wrong.finish() );
}

/** @brief [CharacterDataReaderTest] 필수 필드: 읽히면 값이고 오류가 없다. 벡터는 공백이나 쉼표로 나눈다 */
SW_TEST_CASE( CharacterDataReaderTest, RequiredPropertiesRead )
{
    XMLDocument         document;
    XMLNode             root;
    CharacterDataReader reader( "test" );
    SW_REQUIRE_TRUE( reader.parseRoot( document, "<C f=\" 1.5 \" i=\"7\" b=\"true\" v=\"1, 2 3\" n=\"name\" list=\"a, b  c\"/>", "C", root ) );
    float32       number = 0.0f;
    int32         integer{ 0 };
    bool          bValue = false;
    float3        vector3{};
    hashed_string name;
    reader.readAttribute( root, "f", Requirement::Required, number );
    reader.readAttribute( root, "i", Requirement::Required, integer );
    reader.readAttribute( root, "b", Requirement::Required, bValue );
    reader.readAttribute( root, "v", Requirement::Required, vector3 );
    reader.readAttribute( root, "n", Requirement::Required, name );
    SW_EXPECT_NEAR( 1.5f, number, 1.0e-6f );
    SW_EXPECT_EQUAL( 7, integer );
    SW_EXPECT_TRUE( bValue );
    SW_EXPECT_NEAR( 3.0f, vector3._z, 1.0e-6f );
    SW_EXPECT_TRUE( name == hashed_string( "name" ) );
    vector<hashed_string> listName{ hashed_string( "stale" ) };
    reader.readAttribute( root, "list", Requirement::Required, listName );
    SW_REQUIRE_EQUAL( size_t( 3 ), listName.size() );
    SW_EXPECT_TRUE( listName[2] == hashed_string( "c" ) );
    SW_EXPECT_EQUAL( string( "a b c" ), CharacterDataReader::formatNameList( listName ) );
    SW_EXPECT_FALSE( reader.hasError() );
}

/** @brief [CharacterDataReaderTest] 필수 필드: 없거나 형식이 틀리면 종류마다 오류로 모은다 */
SW_TEST_CASE( CharacterDataReaderTest, BadPropertiesCollectErrors )
{
    SW_EXPECT_LOG( "Xml.MissingRequired" );
    SW_EXPECT_LOG( "Xml.AttributeTypeMismatch" );
    SW_EXPECT_LOG( "Xml.AttributeShapeMismatch" );
    SW_EXPECT_LOG( "Xml.EmptyNameSpelled" );
    SW_EXPECT_LOG( "Character.UnknownAttribute" );
    SW_EXPECT_LOG( "Character.ElementUnknown" );
    XMLDocument         document;
    XMLNode             root;
    CharacterDataReader reader( "test" );
    SW_REQUIRE_TRUE( reader.parseRoot( document, "<C f=\"x\" i=\"1.5\" b=\"maybe\" v=\"1 2\" list=\"a none\" known=\"1\"/>", "C", root ) );
    float32 number = 4.0f;
    int32   integer{ 0 };
    bool    bValue = false;
    float3  vector3{};
    reader.readAttribute( root, "missing", Requirement::Required, number );
    SW_EXPECT_NEAR( 4.0f, number, 1.0e-6f );
    reader.readAttribute( root, "f", Requirement::Required, number );
    reader.readAttribute( root, "i", Requirement::Required, integer );
    reader.readAttribute( root, "b", Requirement::Required, bValue );
    SW_EXPECT_FALSE( bValue );
    reader.readAttribute( root, "v", Requirement::Required, vector3 );
    hashed_string name;
    reader.readAttribute( root, "absent", Requirement::Required, name );
    SW_EXPECT_TRUE( name.empty() );
    // 빈 이름의 철자가 섞인 목록은 오류이고 목록은 그대로다.
    vector<hashed_string> listName;
    reader.readAttribute( root, "list", Requirement::Required, listName );
    SW_EXPECT_TRUE( listName.empty() );
    const utf8* const arrKnown[] = { "f", "i", "b", "v", "list" };
    reader.reportUnknownAttributes( root, arrKnown );
    reader.reportUnknownElement( root );
    SW_EXPECT_FALSE( reader.finish() );
}

/** @brief [CharacterDataReaderTest] 선택 필드: 없으면 넣어 둔 값이 남고, 깨졌으면 값은 그대로에 오류만 남는다. 필수가 아닌 이름은 비어도 된다 */
SW_TEST_CASE( CharacterDataReaderTest, OptionalPropertiesKeepValue )
{
    SW_EXPECT_LOG( "Xml.AttributeTypeMismatch" );
    XMLDocument         document;
    XMLNode             root;
    CharacterDataReader reader( "test" );
    SW_REQUIRE_TRUE( reader.parseRoot( document, "<C ok=\"2\" bad=\"x\" flag=\"false\" v=\"1 2 3\"/>", "C", root ) );
    float32 value = 9.0f;
    reader.readAttribute( root, "absent", Requirement::Optional, value );
    SW_EXPECT_NEAR( 9.0f, value, 1.0e-6f );
    hashed_string name;
    reader.readAttribute( root, "absent", Requirement::Optional, name );
    SW_EXPECT_TRUE( name.empty() );
    SW_EXPECT_FALSE( reader.hasError() );
    reader.readAttribute( root, "ok", Requirement::Optional, value );
    SW_EXPECT_NEAR( 2.0f, value, 1.0e-6f );
    bool bFlag = true;
    reader.readAttribute( root, "flag", Requirement::Optional, bFlag );
    SW_EXPECT_FALSE( bFlag );
    float3 vector3{};
    reader.readAttribute( root, "v", Requirement::Optional, vector3 );
    SW_EXPECT_NEAR( 2.0f, vector3._y, 1.0e-6f );
    SW_EXPECT_FALSE( reader.hasError() );
    reader.readAttribute( root, "bad", Requirement::Optional, value );
    SW_EXPECT_NEAR( 2.0f, value, 1.0e-6f );
    SW_EXPECT_TRUE( reader.hasError() );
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
    SW_REQUIRE_TRUE( reader.parseRoot( document, "<C r=\"10 20 30\"/>", "C", root ) );
    quaternion rotation{};
    reader.readAttribute( root, "r", Requirement::Required, rotation );

    XMLDocument                              written;
    XMLNode                                  writtenRoot;
    StringBuilder<constant::buffer::kMax256> xml;
    xml.appendFormat( "<C r=\"%#\"/>", CharacterDataReader::formatRotation( rotation ) );
    SW_REQUIRE_TRUE( reader.parseRoot( written, xml.view(), "C", writtenRoot ) );
    quaternion again{};
    reader.readAttribute( writtenRoot, "r", Requirement::Required, again );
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
    SW_REQUIRE_TRUE( reader.parseRoot( document, "<C/>", "C", root ) );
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
        reader.readAttribute( root, "value", Requirement::Required, staged._value );
        for ( XMLNode child = root.findChild(); child; child = child.findNextSibling() )
        {
            reader.reportUnknownElement( child );
        }
    };
    StagedLoadTarget target;
    SW_EXPECT_TRUE( CharacterDataReader::loadStaged( CharacterDataSource::fromDetachedText( "<T value=\"3\"/>", "test" ), "T", target, fnRead ) );
    SW_EXPECT_EQUAL( 3, target._value );
    SW_EXPECT_FALSE( CharacterDataReader::loadStaged( CharacterDataSource::fromDetachedText( "<T value=\"5\"><X/></T>", "test" ), "T", target, fnRead ) );
    SW_EXPECT_FALSE( CharacterDataReader::loadStaged( CharacterDataSource::fromDetachedText( "<Other value=\"5\"/>", "test" ), "T", target, fnRead ) );
    SW_EXPECT_EQUAL( 3, target._value );
}

SW_TEST_FILE_END()
