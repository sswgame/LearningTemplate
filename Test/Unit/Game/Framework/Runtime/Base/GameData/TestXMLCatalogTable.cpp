#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ValidationContextTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestXMLCatalogTable )

using namespace sw;

namespace
{
    /** @struct XMLElementReadResultTestAccess @brief `XMLElementReadResult` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct XMLElementReadResultTestAccess
    {
        static constexpr const utf8* kFailedCountField = "_failedCount";

        static constexpr uint32 getFailedCount( const XMLElementReadResult& self ) { return test::ReflectedFieldRead::read<uint32>( self, kFailedCountField ); }
    };

    /** @brief 손 읽기 줄만 가진 작은 카탈로그입니다. 읽은 차례를 남겨 순서를 봅니다. */
    struct XMLCatalogTableTestCatalog
    {
        vector<hashed_string> _listOrder{};

        bool readFirst( const XMLNode& node, ValidationContext& context )
        {
            (void)node;
            (void)context;
            _listOrder.push_back( hashed_string( "First" ) );
            return true;
        }
        bool readSecond( const XMLNode& node, ValidationContext& context )
        {
            (void)context;
            _listOrder.push_back( hashed_string( "Second" ) );
            return node.findAttribute( "bad" ) == nullptr;
        }
        bool readNote( const XMLNode& node, ValidationContext& context )
        {
            (void)node;
            (void)context;
            _listOrder.push_back( hashed_string( "Note" ) );
            return true;
        }
    };

    struct XMLCatalogTableTestUtil
    {
        using Catalog = XMLCatalogTableTestCatalog;
        using Element = XMLCatalogElement<Catalog>;

        static constexpr Element kArrElement[] = {
            Element::of<&Catalog::readFirst>( "First" ),
            Element::of<&Catalog::readSecond>( "Second" ),
            Element::of<&Catalog::readNote>( "Note" ).uncounted(),
        };
        static constexpr Element kArrUncounted[] = {
            Element::of<&Catalog::readNote>( "Note" ).uncounted(),
        };
        static constexpr Element kArrOnce[] = {
            Element::of<&Catalog::readFirst>( "First" ).once(),
            Element::of<&Catalog::readNote>( "Note" ),
        };

        /** @brief 읽은 원소 수를 세는 값입니다(제 읽기 `load` 를 가진 칸). */
        struct CountedValue
        {
            uint32 _loadCount{ 0 };

            bool load( const XMLNode& node, ValidationContext& context )
            {
                (void)node;
                (void)context;
                ++_loadCount;
                return true;
            }
        };

        /** @brief 칸 선언 옆에 원소 이름을 적은 읽는 형식입니다. 손 읽기는 그때까지 읽은 칸을 적어 둔다. */
        struct FieldReader
        {
            XMLCatalogFieldList<FieldReader> _elementRows{};
            CountedValue                  _unit{ _elementRows.add<&FieldReader::_unit>( "Unit" ) };
            CountedValue                  _note{ _elementRows.addUncounted<&FieldReader::_note>( "Note" ) };
            CountedValue                  _section{ _elementRows.addOnce<&FieldReader::_section>( "Section" ) };
            CountedValue                  _rules{ _elementRows.addRequired<&FieldReader::_rules>( "Rules" ) };
            uint32                        _unitCountAtHand{ 0 };

            bool readHand( const XMLNode& node, ValidationContext& context )
            {
                (void)node;
                (void)context;
                _unitCountAtHand = _unit._loadCount;
                return true;
            }
        };
        static constexpr XMLCatalogElement<FieldReader> kArrHand[] = {
            XMLCatalogElement<FieldReader>::of<&FieldReader::readHand>( "Hand" ).uncounted(),
        };

        static XMLNode parse( XMLDocument& outDocument, string_view xmlText )
        {
            SW_EXPECT_TRUE( outDocument.parse( xmlText ) );
            return outDocument.getRoot( "Root" );
        }
    };

    /** @brief 규칙 섹션이 필수이고 행을 세는 작은 카탈로그입니다. 루트 읽기는 표의 결과를 그대로 돌려준다(`XMLElementReadResult`). */
    class XMLCatalogLoadTestCatalog : public XMLCatalog<XMLCatalogLoadTestCatalog>
    {
    public:
        static constexpr const utf8* kXMLRootName = "TestCatalog";

        uint32 _rulesCount{ 0 };
        uint32 _unitCount{ 0 };

        XMLElementReadResult loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
        {
            using Element                          = XMLCatalogElement<XMLCatalogLoadTestCatalog>;
            static constexpr Element kArrElement[] = {
                Element::of<&XMLCatalogLoadTestCatalog::loadRules>( "Rules" ).uncounted().required(),
                Element::of<&XMLCatalogLoadTestCatalog::loadUnit>( "Unit" ),
            };
            return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
        }

    private:
        bool loadRules( const XMLNode& node, ValidationContext& context )
        {
            (void)node;
            (void)context;
            ++_rulesCount;
            return true;
        }
        bool loadUnit( const XMLNode& node, ValidationContext& context )
        {
            (void)context;
            if ( node.findAttribute( "bad" ) != nullptr )
                return false;
            ++_unitCount;
            return true;
        }
    };
} // namespace

/**
 * @brief [XMLCatalogLoadTest] 규칙과 행이 모두 맞으면 로드된다
 */
SW_TEST_CASE( XMLCatalogLoadTest, CleanFileLoads )
{
    XMLCatalogLoadTestCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<TestCatalog><Rules/><Unit/><Unit/></TestCatalog>)", "test" ) );
    SW_EXPECT_EQUAL( 1u, catalog._rulesCount );
    SW_EXPECT_EQUAL( 2u, catalog._unitCount );
}

/**
 * @brief [XMLCatalogLoadTest] 틀린 행이 하나라도 있으면 맞는 행이 있어도 파일째 로드 실패이고 카탈로그는 부르기 전 그대로다(언리얼 `UDataTable` 가져오기와 같은 판정)
 */
SW_TEST_CASE( XMLCatalogLoadTest, OneBadRowFailsTheLoad )
{
    XMLCatalogLoadTestCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<TestCatalog><Rules/><Unit/><Unit bad="1"/><Unit/></TestCatalog>)", "test" ) );
    SW_EXPECT_EQUAL( 0u, catalog._unitCount );
}

/**
 * @brief [XMLCatalogLoadTest] 필수 섹션(`<Rules>`)이 없으면 행이 맞아도 로드 실패다. 규칙이 C++ 기본값으로 열리지 않는다
 */
SW_TEST_CASE( XMLCatalogLoadTest, MissingRequiredSectionFailsTheLoad )
{
    SW_EXPECT_LOG( "Xml.RequiredElementMissing" );
    XMLCatalogLoadTestCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<TestCatalog><Unit/></TestCatalog>)", "test" ) );
    SW_EXPECT_EQUAL( 0u, catalog._unitCount );
}

/**
 * @brief [XMLCatalogLoadTest] 필수 섹션을 두 번 적으면 되풀이 오류다
 */
SW_TEST_CASE( XMLCatalogLoadTest, RequiredSectionIsWrittenOnce )
{
    SW_EXPECT_LOG( "Xml.RepeatedElement" );
    XMLCatalogLoadTestCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<TestCatalog><Rules/><Rules/><Unit/></TestCatalog>)", "test" ) );
}

/**
 * @brief [XMLCatalogTableTest] 문서 순서는 적힌 대로 읽고, 세지 않는 줄은 수에 들어가지 않는다
 */
SW_TEST_CASE( XMLCatalogTableTest, DocumentOrderFollowsTheFile )
{
    XMLDocument                document;
    const XMLNode              root = XMLCatalogTableTestUtil::parse( document, R"(<Root><Second/><Note/><First/></Root>)" );
    XMLCatalogTableTestCatalog catalog;

    sw::ValidationContext   context( "test" );
    const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( catalog, XMLCatalogRoot{ document, root }, context, XMLCatalogTableTestUtil::kArrElement );
    (void)context.report();

    SW_EXPECT_EQUAL( 2u, result.getLoadedCount() );
    SW_EXPECT_TRUE( result.isClean() );
    SW_REQUIRE_TRUE( catalog._listOrder.size() == 3 );
    SW_EXPECT_TRUE( catalog._listOrder[0] == hashed_string( "Second" ) );
    SW_EXPECT_TRUE( catalog._listOrder[1] == hashed_string( "Note" ) );
    SW_EXPECT_TRUE( catalog._listOrder[2] == hashed_string( "First" ) );
}

/**
 * @brief [XMLCatalogTableTest] 표 순서는 파일 안의 순서와 상관없이 앞 줄을 먼저 다 읽는다
 */
SW_TEST_CASE( XMLCatalogTableTest, TableOrderReadsEarlierRowsFirst )
{
    XMLDocument                document;
    const XMLNode              root = XMLCatalogTableTestUtil::parse( document, R"(<Root><Second/><First/><Second/></Root>)" );
    XMLCatalogTableTestCatalog catalog;

    sw::ValidationContext   context( "test" );
    const XMLElementReadResult result = XMLCatalogLoader::readInTableOrder( catalog, XMLCatalogRoot{ document, root }, context, XMLCatalogTableTestUtil::kArrElement );
    (void)context.report();

    SW_EXPECT_EQUAL( 3u, result.getLoadedCount() );
    SW_REQUIRE_TRUE( catalog._listOrder.size() == 3 );
    SW_EXPECT_TRUE( catalog._listOrder[0] == hashed_string( "First" ) );
    SW_EXPECT_TRUE( catalog._listOrder[1] == hashed_string( "Second" ) );
    SW_EXPECT_TRUE( catalog._listOrder[2] == hashed_string( "Second" ) );
}

/**
 * @brief [XMLCatalogTableTest] 표에 없는 이름은 두 순서 모두 오류이고 실패로 센다. 대소문자만 다른 이름은 그 원소로 읽고 경고한다
 */
SW_TEST_CASE( XMLCatalogTableTest, UnknownElementIsAnError )
{
    SW_EXPECT_LOG( "Xml.UnknownElement" );
    SW_EXPECT_LOG( "Serialization.NameCaseMismatch" );
    XMLDocument                document;
    const XMLNode              root = XMLCatalogTableTestUtil::parse( document, R"(<Root><first/><Mystery/></Root>)" );
    XMLCatalogTableTestCatalog catalog;

    sw::ValidationContext   context( "test" );
    const XMLElementReadResult documentResult = XMLCatalogLoader::readInDocumentOrder( catalog, XMLCatalogRoot{ document, root }, context, XMLCatalogTableTestUtil::kArrElement );
    const XMLElementReadResult tableResult    = XMLCatalogLoader::readInTableOrder( catalog, XMLCatalogRoot{ document, root }, context, XMLCatalogTableTestUtil::kArrElement );
    (void)context.report();

    SW_EXPECT_EQUAL( 1u, documentResult.getLoadedCount() );
    SW_EXPECT_EQUAL( 1u, XMLElementReadResultTestAccess::getFailedCount( documentResult ) );
    SW_EXPECT_EQUAL( 1u, tableResult.getLoadedCount() );
    SW_EXPECT_EQUAL( 1u, XMLElementReadResultTestAccess::getFailedCount( tableResult ) );
    SW_EXPECT_FALSE( documentResult.isClean() );
}

/**
 * @brief [XMLCatalogTableTest] 한 원소 안에 대소문자만 다른 자식 이름이 함께 있으면 문서가 읽히지 않는다(두 철자가 한 칸을 두고 다툰다)
 */
SW_TEST_CASE( XMLCatalogTableTest, CaseVariantSiblingsFailToParse )
{
    SW_EXPECT_LOG( "Xml.ParseError" );
    XMLDocument document;
    SW_EXPECT_FALSE( document.parse( R"(<Root><First/><first/></Root>)" ) );
    SW_EXPECT_TRUE( document.parse( R"(<Root><First/><First/></Root>)" ) ); // 철자까지 같으면 되풀이 원소다
}

/**
 * @brief [XMLCatalogTableTest] 읽지 못한 원소는 세지 않고 실패로 센다. 까닭은 읽는 쪽이 남기므로 빈 파일 경고를 더하지 않는다
 */
SW_TEST_CASE( XMLCatalogTableTest, FailedElementIsCountedAsFailed )
{
    XMLDocument                document;
    const XMLNode              root = XMLCatalogTableTestUtil::parse( document, R"(<Root><Second bad="1"/></Root>)" );
    XMLCatalogTableTestCatalog catalog;

    sw::ValidationContext   context( "test" );
    const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( catalog, XMLCatalogRoot{ document, root }, context, XMLCatalogTableTestUtil::kArrElement );
    (void)context.report();

    SW_EXPECT_EQUAL( 0u, result.getLoadedCount() );
    SW_EXPECT_EQUAL( 1u, XMLElementReadResultTestAccess::getFailedCount( result ) );
}

/**
 * @brief [XMLCatalogTableTest] 세는 줄이 있는데 적은 것이 없으면 경고하고, 세는 줄이 없는 표는 경고하지 않는다
 */
SW_TEST_CASE( XMLCatalogTableTest, EmptyFileWarnsOnlyWhenRowsCount )
{
    SW_EXPECT_LOG( "XMLCatalog.NoEntries" );
    XMLDocument                document;
    const XMLNode              root = XMLCatalogTableTestUtil::parse( document, R"(<Root><Note/></Root>)" );
    XMLCatalogTableTestCatalog catalog;

    sw::ValidationContext   context( "test" );
    const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( catalog, XMLCatalogRoot{ document, root }, context, XMLCatalogTableTestUtil::kArrElement );
    SW_EXPECT_EQUAL( 0u, result.getLoadedCount() );
    SW_EXPECT_TRUE( result.isClean() );

    const XMLElementReadResult uncounted = XMLCatalogLoader::readInDocumentOrder( catalog, XMLCatalogRoot{ document, root }, context, XMLCatalogTableTestUtil::kArrUncounted );
    (void)context.report();
    SW_EXPECT_TRUE( uncounted.isClean() );
}

/**
 * @brief [XMLCatalogTableTest] 자식 읽기는 같은 표로 모르는 원소와 두 번 적은 `once` 원소를 실패로 세고, 되풀이 줄은 그대로 읽는다. 빈 경고는 없다
 */
SW_TEST_CASE( XMLCatalogTableTest, ChildrenReportUnknownAndRepeatedElements )
{
    SW_EXPECT_LOG( "Xml.UnknownElement" );
    SW_EXPECT_LOG( "Xml.RepeatedElement" );
    XMLDocument                document;
    const XMLNode              root = XMLCatalogTableTestUtil::parse( document, R"(<Root><Def><First/><Note/><Note/><First/><Mystery/></Def><Empty/></Root>)" );
    XMLCatalogTableTestCatalog catalog;

    sw::ValidationContext      context( "test" );
    const XMLElementReadResult result = XMLElementReadResult::readChildren( catalog, root.findChild( "Def" ), context, XMLCatalogTableTestUtil::kArrOnce, XMLSourceText{} );
    const XMLElementReadResult empty  = XMLElementReadResult::readChildren( catalog, root.findChild( "Empty" ), context, XMLCatalogTableTestUtil::kArrOnce, XMLSourceText{} );
    SW_EXPECT_EQUAL( 1u, ValidationContextTestAccess::countWithLogID( context, "Xml.RepeatedElement" ) );
    SW_EXPECT_EQUAL( 0u, ValidationContextTestAccess::countWithLogID( context, "XMLCatalog.NoEntries" ) );
    (void)context.report();

    SW_EXPECT_EQUAL( 2u, XMLElementReadResultTestAccess::getFailedCount( result ) );
    SW_EXPECT_EQUAL( 4u, result.getLoadedCount() );
    SW_EXPECT_TRUE( empty.isClean() );
}

/**
 * @brief [XMLCatalogTableTest] 원소 하나 읽기는 이름이 같은 줄 하나만 부르고, 표에 없는 이름은 그 원소의 줄을 단 오류로 실패를 센다
 */
SW_TEST_CASE( XMLCatalogTableTest, SingleElementPicksTheRowByName )
{
    constexpr string_view      kText = "<Root>\n<Second/>\n<Mystery/>\n</Root>";
    XMLDocument                document;
    const XMLNode              root = XMLCatalogTableTestUtil::parse( document, kText );
    XMLCatalogTableTestCatalog catalog;

    sw::ValidationContext          context;
    const XMLSourceText            source{ "data.xml", kText };
    const XMLElementReadResult     known     = XMLElementReadResult::readElement( catalog, root.findChild( "Second" ), context, XMLCatalogTableTestUtil::kArrElement, source );
    const XMLElementReadResult     unknown   = XMLElementReadResult::readElement( catalog, root.findChild( "Mystery" ), context, XMLCatalogTableTestUtil::kArrElement, source );
    const vector<ValidationIssue>& listIssue = context.getIssues();
    SW_REQUIRE_EQUAL( size_t( 1 ), listIssue.size() );
    SW_EXPECT_EQUAL( string( "data.xml:3: unknown element <Mystery>" ), listIssue[0]._message );

    SW_EXPECT_EQUAL( 1u, known.getLoadedCount() );
    SW_EXPECT_TRUE( known.isClean() );
    SW_EXPECT_EQUAL( 1u, XMLElementReadResultTestAccess::getFailedCount( unknown ) );
    SW_REQUIRE_TRUE( catalog._listOrder.size() == 1 );
    SW_EXPECT_TRUE( catalog._listOrder[0] == hashed_string( "Second" ) );
}

/**
 * @brief [XMLCatalogTableTest] 원문을 주면 모르는 원소 · 되풀이 원소 오류에 경로와 그 원소의 줄이 붙고, 원문이 없으면(펼친 글) 경로만 붙는다
 */
SW_TEST_CASE( XMLCatalogTableTest, NameErrorsCarryTheElementLine )
{
    constexpr string_view      kText = "<Root>\n<First/>\n<First/>\n<Mystery/>\n</Root>";
    XMLDocument                document;
    const XMLNode              root = XMLCatalogTableTestUtil::parse( document, kText );
    XMLCatalogTableTestCatalog catalog;

    sw::ValidationContext context;
    // 이름 오류가 이미 문맥에 있으므로 `relayTo` 는 오류를 더하지 않는다 — 아래가 넷뿐임을 본다
    XMLElementReadResult::readChildren( catalog, root, context, XMLCatalogTableTestUtil::kArrOnce, XMLSourceText{ "a.xml", kText } ).relayTo( context );
    XMLElementReadResult::readChildren( catalog, root, context, XMLCatalogTableTestUtil::kArrOnce, XMLSourceText{ "a.xml", {} } ).relayTo( context );
    const vector<ValidationIssue>& listIssue = context.getIssues();
    SW_REQUIRE_EQUAL( size_t( 4 ), listIssue.size() );
    SW_EXPECT_EQUAL( string( "a.xml:4: <Root> has unknown element <Mystery>" ), listIssue[0]._message );
    SW_EXPECT_EQUAL( string( "a.xml:3: <Root> has <First> more than once" ), listIssue[1]._message );
    SW_EXPECT_EQUAL( string( "a.xml: <Root> has unknown element <Mystery>" ), listIssue[2]._message );
    SW_EXPECT_EQUAL( string( "a.xml: <Root> has <First> more than once" ), listIssue[3]._message );
}

/**
 * @brief [XMLCatalogTableTest] 문서로 만든 루트는 이름 오류의 줄을 결과 칸에 적는다. 경로는 문맥의 출처 이름이라 글에 다시 붙이지 않는다(`report` 가 `출처:줄:` 로 낸다)
 */
SW_TEST_CASE( XMLCatalogTableTest, RootReadCarriesTheDocumentLine )
{
    XMLDocument                document;
    const XMLNode              root = XMLCatalogTableTestUtil::parse( document, "<Root>\n<First/>\n<Mystery/>\n</Root>" );
    XMLCatalogTableTestCatalog catalog;

    sw::ValidationContext context( "a.xml" );
    XMLCatalogLoader::readInDocumentOrder( catalog, XMLCatalogRoot{ document, root }, context, XMLCatalogTableTestUtil::kArrElement ).relayTo( context );
    const vector<ValidationIssue>& listIssue = context.getIssues();
    SW_REQUIRE_EQUAL( size_t( 1 ), listIssue.size() );
    SW_EXPECT_EQUAL( 3u, listIssue[0]._line );
    SW_EXPECT_EQUAL( string( "<Root> has unknown element <Mystery>" ), listIssue[0]._message );
}

/**
 * @brief [XMLCatalogTableTest] 문맥의 오류로 판정하는 읽기는, 줄 읽기가 까닭 없이 false 를 돌려줘 문맥에 오류가 없으면 `relayTo` 가 오류를 하나 적는다. 틀린 원소가 없으면 적지 않는다
 */
SW_TEST_CASE( XMLCatalogTableTest, RelayReportsAFailureTheRowLeftUnreported )
{
    XMLDocument                document;
    const XMLNode              root = XMLCatalogTableTestUtil::parse( document, R"(<Root><Clean><Second/></Clean><Silent><Second bad="1"/></Silent></Root>)" );
    XMLCatalogTableTestCatalog catalog;

    sw::ValidationContext context( "test" );
    XMLElementReadResult::readChildren( catalog, root.findChild( "Clean" ), context, XMLCatalogTableTestUtil::kArrElement, XMLSourceText{} ).relayTo( context );
    SW_EXPECT_FALSE( context.hasError() );

    XMLElementReadResult::readChildren( catalog, root.findChild( "Silent" ), context, XMLCatalogTableTestUtil::kArrElement, XMLSourceText{} ).relayTo( context );
    SW_EXPECT_TRUE( context.hasError() );
    SW_EXPECT_EQUAL( 1u, ValidationContextTestAccess::countWithLogID( context, "Xml.ElementReadFailed" ) );

    // 문맥에 앞 읽기의 오류가 있어도 다음 읽기의 말없는 실패는 묻히지 않는다(읽기 앞의 오류 수와 견준다)
    XMLElementReadResult::readChildren( catalog, root.findChild( "Silent" ), context, XMLCatalogTableTestUtil::kArrElement, XMLSourceText{} ).relayTo( context );
    SW_EXPECT_EQUAL( 2u, ValidationContextTestAccess::countWithLogID( context, "Xml.ElementReadFailed" ) );
}

/**
 * @brief [XMLCatalogTableTest] 칸 선언 옆에 이름을 적은 칸은 표 없이 읽히고, 표 순서에서 손 읽기보다 먼저다. `add` 줄만 센다
 */
SW_TEST_CASE( XMLCatalogTableTest, FieldRowsAreReadBeforeHandRows )
{
    XMLDocument                          document;
    const XMLNode                        root = XMLCatalogTableTestUtil::parse( document, R"(<Root><Hand/><Unit/><Note/><Rules/><Section/><Unit/></Root>)" );
    XMLCatalogTableTestUtil::FieldReader reader;

    sw::ValidationContext      context( "test" );
    const XMLElementReadResult result = XMLCatalogLoader::readInTableOrder( reader, XMLCatalogRoot{ document, root }, context, reader._elementRows.with( XMLCatalogTableTestUtil::kArrHand ) );
    SW_EXPECT_FALSE( context.hasError() );
    SW_EXPECT_TRUE( result.isClean() );
    SW_EXPECT_EQUAL( 2u, result.getLoadedCount() );
    SW_EXPECT_EQUAL( 2u, reader._unit._loadCount );
    SW_EXPECT_EQUAL( 1u, reader._note._loadCount );
    SW_EXPECT_EQUAL( 1u, reader._section._loadCount );
    SW_EXPECT_EQUAL( 1u, reader._rules._loadCount );
    SW_EXPECT_EQUAL( 2u, reader._unitCountAtHand );
}

/**
 * @brief [XMLCatalogTableTest] 칸 목록의 `addOnce` 는 되풀이를, `addRequired` 는 빠짐을, 목록에 없는 이름은 모르는 원소를 오류로 센다
 */
SW_TEST_CASE( XMLCatalogTableTest, FieldRowsKeepTheRowRules )
{
    XMLDocument                          document;
    const XMLNode                        root = XMLCatalogTableTestUtil::parse( document, R"(<Root><Unit/><Section/><Section/><Hand/></Root>)" );
    XMLCatalogTableTestUtil::FieldReader reader;

    sw::ValidationContext      context;
    const XMLElementReadResult result = XMLElementReadResult::readChildren( reader, root, context, reader._elementRows, XMLSourceText{} );
    SW_EXPECT_EQUAL( 3u, XMLElementReadResultTestAccess::getFailedCount( result ) );
    SW_EXPECT_EQUAL( 1u, ValidationContextTestAccess::countWithLogID( context, "Xml.RepeatedElement" ) );
    SW_EXPECT_EQUAL( 1u, ValidationContextTestAccess::countWithLogID( context, "Xml.RequiredElementMissing" ) );
    SW_EXPECT_EQUAL( 1u, ValidationContextTestAccess::countWithLogID( context, "Xml.UnknownElement" ) );
}

SW_TEST_FILE_END()
