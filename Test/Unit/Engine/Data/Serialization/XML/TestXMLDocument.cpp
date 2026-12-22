#include "pch.h"

#include "Core/String/fixed_string.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"

SW_TEST_FILE_BEGIN( TestXMLDocument )

// XMLDocumentTest — 에셋 XML 의 저장 · 읽기: 긴 요소 줄을 속성 단위로 접어도(손으로 자르는 `wrapLongElementLines`) 다시 읽으면 같은 값이고,
// 값 안의 공백 · 따옴표 · `=` · `>` 에서 자르지 않는다. 실수 묶음 읽기 규칙도 본다(nogpu).

namespace
{
    constexpr const utf8* kTrickyValue = "a b=\"c\" > d' /> e";
} // namespace

/**
 * @brief [XMLDocumentTest] 속성이 많아 줄을 접은 글을 다시 읽으면 모든 속성 값이 같다 — 값 안의 공백 · 따옴표 · `=` · `>` 에서 자르지 않는다
 */
SW_TEST_CASE( XMLDocumentTest, WrappedLinesRoundTrip )
{
    sw::XMLDocument        document;
    const sw::XMLNode      root  = document.appendRoot( "Root" );
    const sw::XMLNode      child = root.appendChild( "Pass" );
    sw::vector<sw::string> listName;
    for ( int32 index = 0; index < 24; ++index )
    {
        sw::fixed_string<sw::constant::buffer::kMax32> text;
        formatstring( text, "_attribute%#", index );
        listName.push_back( sw::string( text.view() ) );
        formatstring( text, "value_number_%#", index );
        child.setAttribute( listName.back().c_str(), index == 7 ? sw::string_view( kTrickyValue ) : text.view() );
    }
    const sw::string text = document.saveToString();
    SW_EXPECT_TRUE( text.find( "\n" ) != sw::string::npos );

    sw::XMLDocument reread;
    SW_REQUIRE_TRUE( reread.parse( text ) );
    const sw::XMLNode readChild = reread.getRoot( "Root" ).findChild( "Pass" );
    SW_REQUIRE_TRUE( readChild.isValid() );
    for ( int32 index = 0; index < 24; ++index )
    {
        sw::fixed_string<sw::constant::buffer::kMax32> numbered;
        formatstring( numbered, "value_number_%#", index );
        const sw::string expected = index == 7 ? sw::string( kTrickyValue ) : sw::string( numbered.view() );
        SW_EXPECT_EQUAL( expected, sw::string( readChild.getAttributeText( listName[static_cast<size_t>( index )].c_str() ) ) );
    }
    SW_EXPECT_EQUAL( text, reread.saveToString() ); // 접은 글은 다시 저장해도 같다(diff 가 흔들리지 않는다)
}

/**
 * @brief [XMLDocumentTest] 원소 글의 양 끝 공백이 저장 · 읽기를 지나도 남고, 여러 줄 글 속의 `<` 줄은 접히지 않는다(결함: 읽기가 양 끝을 다듬어 글 목록의 공백이 사라졌다)
 */
SW_TEST_CASE( XMLDocumentTest, ElementTextKeepsEdgeSpaces )
{
    const sw::string longTagLine( 100, 'x' );
    sw::string       multiLine = "first\n<tag a=\"1\" b=\"";
    multiLine.append( longTagLine );
    multiLine.append( "\">\n" );
    // 결함: `\r` 은 어느 글에서도 읽을 때 `\n` 이 되고, 양 끝에 공백이 있고 `]]>` 가 든 글은 공백을 잃었다.
    const sw::string arrText[] = { "  lead", "tail \t", " ", "\n", "plain", "a <b> & \"c\" ", "ends ]]> here", multiLine, " both ]]> ends ", "]]>", "a\r\nb", "tail\r", "\r", " \r\n", " a]]\r>b " };

    sw::XMLDocument   document;
    const sw::XMLNode root = document.appendRoot( "Root" );
    for ( const sw::string& text : arrText )
    {
        root.appendChild( "item" ).setValue( sw::string_view( text ) );
    }
    const sw::string saved = document.saveToString();
    sw::XMLDocument  reread;
    SW_REQUIRE_TRUE( reread.parse( saved ) );
    sw::XMLNode item = reread.getRoot( "Root" ).findChild( "item" );
    for ( const sw::string& text : arrText )
    {
        SW_REQUIRE_TRUE( item.isValid() );
        SW_EXPECT_EQUAL( text, sw::string( item.getText() ) );
        item = item.findNextSibling( "item" );
    }
    SW_EXPECT_EQUAL( saved, reread.saveToString() ); // 다시 저장해도 같다

    const sw::XMLNode first = reread.getRoot( "Root" ).findChild( "item" );
    first.setValue( "short" ); // CDATA 였던 글을 바꿔도 하나다
    SW_EXPECT_EQUAL( sw::string( "short" ), sw::string( first.getText() ) );

    // 결함: CDATA 였던 원소에 `]]>` 가 든 글을 쓰면 CDATA 가 둘로 나뉘어 저장되고 읽기는 앞의 것만 돌려주었다.
    const sw::XMLNode second = first.findNextSibling( "item" );
    second.setValue( "was ]]> raw" );
    SW_EXPECT_EQUAL( sw::string( "was ]]> raw" ), sw::string( second.getText() ) );
    first.setValue( " raw" );
    first.setValue( first.getText() ); // 제 글을 다시 쓴다
    sw::XMLDocument rewritten;
    SW_REQUIRE_TRUE( rewritten.parse( reread.saveToString() ) );
    const sw::XMLNode rewrittenFirst = rewritten.getRoot( "Root" ).findChild( "item" );
    SW_EXPECT_EQUAL( sw::string( " raw" ), sw::string( rewrittenFirst.getText() ) );
    SW_EXPECT_EQUAL( sw::string( "was ]]> raw" ), sw::string( rewrittenFirst.findNextSibling( "item" ).getText() ) );
}

/**
 * @brief [XMLDocumentTest] 실수 묶음은 정확히 그 개수만 읽고, 쓴 글을 다시 읽으면 같은 값이다
 */
SW_TEST_CASE( XMLDocumentTest, FloatListRules )
{
    float32 arrValue[3]{};
    SW_EXPECT_TRUE( sw::XMLReadUtil::readFloatList( "1, 2.5  -3", arrValue, 3 ) );
    SW_EXPECT_EQUAL( -3.0f, arrValue[2] );
    SW_EXPECT_FALSE( sw::XMLReadUtil::readFloatList( "1,2", arrValue, 3 ) );
    SW_EXPECT_FALSE( sw::XMLReadUtil::readFloatList( "1,2,3,4", arrValue, 3 ) );
    SW_EXPECT_FALSE( sw::XMLReadUtil::readFloatList( "1,x,3", arrValue, 3 ) );

    const float32    arrOriginal[3] = { 0.1f, -1234.5f, 1.0e-7f };
    const sw::string written        = sw::XMLReadUtil::makeFloatListText( arrOriginal, 3 );
    SW_REQUIRE_TRUE( sw::XMLReadUtil::readFloatList( written, arrValue, 3 ) );
    for ( int32 index = 0; index < 3; ++index )
    {
        SW_EXPECT_EQUAL( arrOriginal[index], arrValue[index] );
    }
}

/**
 * @brief [XMLDocumentTest] 목록 읽기는 모두 한 구분자(`kListSeparators`)로 가른다 — 이름 목록 · "이름:숫자" 목록 · 실수 묶음이 같은 글을 같은 낱말로 나눈다
 * @details 변이: 어느 읽기든 제 구분자로 돌리면(예전 `", "` · `",; "`) 세미콜론 · 세로줄 · 줄바꿈 줄이 진다.
 */
SW_TEST_CASE( XMLDocumentTest, ListReadsShareOneSeparatorSet )
{
    sw::ValidationContext         context( "list.xml" );
    sw::vector<sw::hashed_string> listName;
    sw::XMLReadUtil::parseNameList( "a, b;c|d\te\r\nf", context, listName );
    SW_REQUIRE_EQUAL( 6u, static_cast<uint32>( listName.size() ) );
    SW_EXPECT_TRUE( listName[2] == sw::hashed_string( "c" ) );
    SW_EXPECT_TRUE( listName[5] == sw::hashed_string( "f" ) );
    sw::XMLReadUtil::appendNameList( " ;; g ", context, listName );
    SW_REQUIRE_EQUAL( 7u, static_cast<uint32>( listName.size() ) );
    sw::XMLReadUtil::parseNameList( "", context, listName );
    SW_EXPECT_TRUE( listName.empty() );
    SW_EXPECT_TRUE( context.getIssues().empty() );

    int32 sum   = 0;
    int32 count = 0;
    sw::XMLReadUtil::forEachNamedNumber( "x:1; y:2|z:3\nw:4", 0, sw::XMLReadUtil::MissingValue::Reject,
                                         [&]( sw::string_view, sw::string_view, int32 value, bool bValid )
    {
        sum += bValid ? value : 100;
        ++count;
    } );
    SW_EXPECT_EQUAL( 4, count );
    SW_EXPECT_EQUAL( 10, sum );

    float32 arrValue[3]{};
    SW_EXPECT_TRUE( sw::XMLReadUtil::readFloatList( "1;2|3", arrValue, 3 ) );
    SW_EXPECT_EQUAL( 3.0f, arrValue[2] );
}

/**
 * @brief [XMLDocumentTest] 한 요소의 중복 속성은 읽기 실패다 — 예전에는 pugixml 이 받아 이름으로 찾을 때 첫 값만 읽히고 둘째 값이 조용히 버려졌다
 */
SW_TEST_CASE( XMLDocumentTest, DuplicateAttributeIsAParseError )
{
    sw::XMLDocument document;
    SW_EXPECT_TRUE( document.parse( R"(<Root a="1"><Child a="2" b="3"/></Root>)" ) ); // 다른 요소의 같은 이름은 중복이 아니다
    SW_EXPECT_LOG( "Xml.ParseError" );
    SW_EXPECT_FALSE( document.parse( R"(<Root><Child a="1" a="2"/></Root>)", "dup.xml" ) );
    SW_EXPECT_TRUE( document.getLastError().find( "repeats the attribute 'a'" ) != sw::string::npos );
}

/**
 * @brief [XMLDocumentTest] 원소 · 속성 이름은 대소문자를 무시해 찾고, 코드와 철자가 갈린 이름은 경고한다. 쓰기는 코드의 철자로 고친다
 * @details 음성 대조: `isSameName` 이 철자 그대로면 `root` · `name` · `ITEM` 찾기가 지고, 경고를 빼면 `SW_EXPECT_LOG` 가 진다.
 */
SW_TEST_CASE( XMLDocumentTest, NamesIgnoreCaseAndWarnOnMismatch )
{
    sw::XMLDocument document;
    SW_REQUIRE_TRUE( document.parse( R"(<Root Name="Demo"><_score>12</_score><item id="1"/><item id="2"/></Root>)" ) );
    SW_EXPECT_LOG( "Serialization.NameCaseMismatch" );
    const sw::XMLNode root = document.getRoot( "root" );
    SW_REQUIRE_TRUE( root.isValid() );
    SW_EXPECT_EQUAL( sw::string( "Demo" ), sw::string( root.getAttributeText( "name" ) ) );
    SW_EXPECT_EQUAL( sw::string( "Demo" ), sw::string( root.getAttributeText( "Name" ) ) );
    SW_EXPECT_TRUE( root.findChild( "_SCORE" ).isValid() );
    SW_EXPECT_EQUAL( sw::string( "12" ), sw::string( root.findChild( "_SCORE" ).getText() ) );
    const sw::XMLNode firstItem = root.findChild( "ITEM" );
    SW_REQUIRE_TRUE( firstItem.isValid() );
    SW_EXPECT_EQUAL( sw::string( "1" ), sw::string( firstItem.getAttributeText( "ID" ) ) );
    SW_EXPECT_EQUAL( sw::string( "2" ), sw::string( firstItem.findNextSibling( "Item" ).getAttributeText( "id" ) ) );
    SW_EXPECT_TRUE( root.isNamed( "ROOT" ) );
    SW_EXPECT_FALSE( root.isNamed( "Rooted" ) );

    root.setAttribute( "NAME", "Renamed" );
    SW_EXPECT_EQUAL( sw::string( "NAME" ), sw::string( root.getFirstAttribute().getName() ) );
    SW_EXPECT_EQUAL( sw::string( "Renamed" ), sw::string( root.getAttributeText( "NAME" ) ) );
}

/**
 * @brief [XMLDocumentTest] 디스크 파일을 못 읽은 실패는 "없음" 이 아니다. 앞서 `loadAsset` 이 "없음" 으로 진 문서를 다시 써도 여부가 남지 않는다
 * @details 음성 대조: `loadFromFile` 이 글만 바꾸고 여부를 두면 마지막 `SW_EXPECT_FALSE` 가 진다.
 */
SW_TEST_CASE( XMLDocumentTest, DiskReadFailureClearsNotFound )
{
    const sw::test::ScopedScratchDomain domain;
    sw::XMLDocument                     document;
    SW_REQUIRE_FALSE( document.loadAsset( sw::test::ScopedScratchDomain::makeID( "data/missing.xml" ) ) );
    SW_REQUIRE_TRUE( document.isLastErrorNotFound() );
    SW_EXPECT_LOG( "File.NotFound" ); // 디스크 경로 읽기는 없는 파일도 읽기 오류로 남긴다
    SW_REQUIRE_FALSE( document.loadFromFile( domain.makeDiskPath( "data/missing.xml" ) ) );
    SW_EXPECT_TRUE( document.getLastError().find( "cannot read" ) != sw::string::npos );
    SW_EXPECT_FALSE( document.isLastErrorNotFound() );
}

/**
 * @brief [XMLDocumentTest] 한 원소 안에 대소문자만 다른 두 이름(속성끼리 · 자식 원소끼리)은 읽기 실패다 — 둘이 한 칸을 두고 다툰다. 철자까지 같은 자식은 되풀이 원소다
 */
SW_TEST_CASE( XMLDocumentTest, CaseVariantNamesInOneElementAreAParseError )
{
    sw::XMLDocument document;
    SW_EXPECT_TRUE( document.parse( R"(<Root><Item/><Item/><Other/></Root>)" ) );
    SW_EXPECT_LOG( "Xml.ParseError" );
    SW_EXPECT_FALSE( document.parse( R"(<Root><Child width="1" Width="2"/></Root>)", "attr.xml" ) );
    SW_EXPECT_TRUE( document.getLastError().find( "attributes 'width' and 'Width' that differ only in case" ) != sw::string::npos );
    SW_EXPECT_FALSE( document.parse( R"(<Root><Item/><Other/><item/></Root>)", "child.xml" ) );
    SW_EXPECT_TRUE( document.getLastError().find( "child elements" ) != sw::string::npos );
}

/**
 * @brief [XMLDocumentTest] 실패한 다시 읽기(빈 글 · 구문 오류 · 중복 속성)는 까닭만 남기고 쓰던 문서와 그 노드 핸들을 그대로 둔다
 */
SW_TEST_CASE( XMLDocumentTest, FailedReparseKeepsThePreviousDocument )
{
    sw::XMLDocument document;
    SW_REQUIRE_TRUE( document.parse( R"(<Root><Child a="1"/></Root>)" ) );
    const sw::XMLNode child = document.getRoot( "Root" ).findChild( "Child" );
    SW_REQUIRE_TRUE( child.isValid() );

    SW_EXPECT_FALSE( document.parse( "", "empty.xml" ) );
    SW_EXPECT_TRUE( document.getLastError().find( "empty document" ) != sw::string::npos );
    SW_EXPECT_LOG( "Xml.ParseError" );
    SW_EXPECT_FALSE( document.parse( "<Root><Child>", "broken.xml" ) );
    SW_EXPECT_FALSE( document.parse( R"(<Root><Child a="1" a="2"/></Root>)", "dup.xml" ) );

    SW_EXPECT_TRUE( child.isValid() );
    SW_EXPECT_TRUE( document.getRoot( "Root" ).findChild( "Child" ).isValid() );
    SW_EXPECT_TRUE( document.parse( "<Other/>" ) ); // 성공한 읽기만 바꿔 든다
    SW_EXPECT_FALSE( document.getRoot( "Root" ).isValid() );
    SW_EXPECT_TRUE( document.getLastError().empty() );
}

/**
 * @brief [XMLDocumentTest] 필수 실수 셋 속성은 정확히 세 실수일 때만 읽힌다 — 없거나 모양이 다르면 원소 · 속성 이름을 문맥에 적고 false 이며 값은 그대로다
 */
SW_TEST_CASE( XMLDocumentTest, RequiredFloat3NeedsTheAttribute )
{
    sw::XMLDocument document;
    SW_REQUIRE_TRUE( document.parse( R"(<Root><Point offset="1 2.5 -3" pair="1 2"/></Root>)" ) );
    const sw::XMLNode point = document.getRoot( "Root" ).findChild( "Point" );

    sw::ValidationContext context( "test.xml" );
    sw::float3            value{ 9.0f, 9.0f, 9.0f };
    SW_REQUIRE_TRUE( sw::XMLReadUtil::readAttribute( point, "offset", sw::Requirement::Required, context, value ) );
    SW_EXPECT_EQUAL( 1.0f, value._x );
    SW_EXPECT_EQUAL( 2.5f, value._y );
    SW_EXPECT_EQUAL( -3.0f, value._z );

    SW_EXPECT_TRUE( sw::XMLReadUtil::readAttribute( point, "absent", sw::Requirement::Optional, context, value ) ); // 선택은 없어도 된다
    SW_EXPECT_FALSE( sw::XMLReadUtil::readAttribute( point, "absent", sw::Requirement::Required, context, value ) );
    SW_EXPECT_FALSE( sw::XMLReadUtil::readAttribute( point, "pair", sw::Requirement::Optional, context, value ) );
    SW_EXPECT_EQUAL( 2.5f, value._y ); // 실패한 읽기는 값을 바꾸지 않는다
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( context.getIssues().size() ) );
    SW_EXPECT_EQUAL( sw::string( "Xml.MissingRequired" ), sw::string( context.getIssues()[0]._pLogID ) );
    SW_EXPECT_EQUAL( sw::string( "Xml.AttributeShapeMismatch" ), sw::string( context.getIssues()[1]._pLogID ) );
    SW_EXPECT_EQUAL( sw::string( "test.xml" ), context.getIssues()[0]._sourceLabel ); // 출처 이름은 report 가 머리에 단다
}

/**
 * @brief [XMLDocumentTest] 이름 · 이름 목록 속성은 빈 이름의 철자(`none`)를 오류로 막고 값을 그대로 둔다. 빈 글은 적지 않은 것이다
 * @details 결함: 리그 · 캐릭터 · 공용 읽기가 따로 있을 때 한 곳은 목록에 맞는 이름만 남기고, 한 곳은 빈 글을 이름 오류로 보았다.
 */
SW_TEST_CASE( XMLDocumentTest, NameAttributesRejectTheEmptyNameSpelling )
{
    sw::XMLDocument document;
    SW_REQUIRE_TRUE( document.parse( R"(<Root><Bone name=" spine " blank="  " empty="None" list="a, b" bad="a none"/></Root>)" ) );
    const sw::XMLNode bone = document.getRoot( "Root" ).findChild( "Bone" );

    sw::ValidationContext context( "names.xml" );
    sw::hashed_string     name;
    SW_REQUIRE_TRUE( sw::XMLReadUtil::readAttribute( bone, "name", sw::Requirement::Required, context, name ) );
    SW_EXPECT_TRUE( name == sw::hashed_string( "spine" ) );
    SW_EXPECT_TRUE( sw::XMLReadUtil::readAttribute( bone, "blank", sw::Requirement::Optional, context, name ) );
    SW_EXPECT_FALSE( sw::XMLReadUtil::readAttribute( bone, "empty", sw::Requirement::Optional, context, name ) );
    SW_EXPECT_TRUE( name == sw::hashed_string( "spine" ) );

    sw::vector<sw::hashed_string> listName;
    SW_REQUIRE_TRUE( sw::XMLReadUtil::readAttribute( bone, "list", sw::Requirement::Required, context, listName ) );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( listName.size() ) );
    SW_EXPECT_FALSE( sw::XMLReadUtil::readAttribute( bone, "bad", sw::Requirement::Required, context, listName ) );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( listName.size() ) );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( context.getIssues().size() ) );
    SW_EXPECT_EQUAL( sw::string( "Xml.EmptyNameSpelled" ), sw::string( context.getIssues()[0]._pLogID ) );
    SW_EXPECT_EQUAL( sw::string( "Xml.EmptyNameSpelled" ), sw::string( context.getIssues()[1]._pLogID ) );
}

/**
 * @brief [XMLDocumentTest] 태그 끝 찾기는 두 따옴표 안의 `>` 를 건너뛰고, 값을 연 따옴표만 값을 닫으며, 닫히지 않은 태그는 npos 다
 * @details 사본 셋(줄 접기 · 루트 태그 읽기 · 참조 뽑기)을 합친 정본이다. 줄 접기 사본은 `"` 만 보았다(pugixml 출력만 받아 차이가 드러나지 않았다).
 */
SW_TEST_CASE( XMLDocumentTest, FindTagEndSkipsQuotedCloseBrackets )
{
    const sw::string_view text = R"(<a x="1>2" y='3>4' z="Bob's">tail)";
    SW_EXPECT_EQUAL( text.find( ">tail" ), sw::XMLDocument::findTagEnd( text, 0 ) );

    const sw::string_view nested = "pre <b/>";
    SW_EXPECT_EQUAL( nested.size() - 1, sw::XMLDocument::findTagEnd( nested, nested.find( '<' ) ) );

    SW_EXPECT_EQUAL( sw::string_view::npos, sw::XMLDocument::findTagEnd( R"(<a x="1>)", 0 ) );
}

SW_TEST_CASE( XMLDocumentTest, FindMarkupEndClosesEachMarkupByItsOwnTerminator )
{
    const sw::string_view declaration = "<?x a > b?><r/>";
    SW_EXPECT_EQUAL( declaration.find( "<r/>" ), sw::XMLDocument::findMarkupEnd( declaration, 0 ) );

    const sw::string_view comment = "<!-- a > b --><r/>";
    SW_EXPECT_EQUAL( comment.find( "<r/>" ), sw::XMLDocument::findMarkupEnd( comment, 0 ) );

    const sw::string_view documentType = "<!DOCTYPE r><r/>";
    SW_EXPECT_EQUAL( documentType.find( "<r/>" ), sw::XMLDocument::findMarkupEnd( documentType, 0 ) );

    SW_EXPECT_EQUAL( sw::string_view::npos, sw::XMLDocument::findMarkupEnd( "<?x >", 0 ) );
    SW_EXPECT_EQUAL( sw::string_view::npos, sw::XMLDocument::findMarkupEnd( "<!-->", 0 ) );
}

SW_TEST_FILE_END()
