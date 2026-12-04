#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Serialization/XML/XMLDocument.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalogReadResult.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Framework/TestCaseRegistration.h"

using namespace sw;

namespace
{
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

        static XMLNode parse( XMLDocument& outDocument, string_view xmlText )
        {
            SW_EXPECT_TRUE( outDocument.parse( xmlText ) );
            return outDocument.getRoot( "Root" );
        }
    };
} // namespace

/**
 * @brief [XMLCatalogTableTest] 문서 순서는 적힌 대로 읽고, 세지 않는 줄은 수에 들어가지 않는다
 */
SW_TEST_CASE( XMLCatalogTableTest, DocumentOrderFollowsTheFile )
{
    XMLDocument                document;
    const XMLNode              root = XMLCatalogTableTestUtil::parse( document, R"(<Root><Second/><Note/><First/></Root>)" );
    XMLCatalogTableTestCatalog catalog;

    sw::ValidationContext      context( "test" );
    const XMLCatalogReadResult result = XMLCatalogReadResult::readInDocumentOrder( catalog, XMLCatalogRoot{ root }, context, XMLCatalogTableTestUtil::kArrElement );
    (void)context.report();

    SW_EXPECT_EQUAL( 2u, result._loadedCount );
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

    sw::ValidationContext      context( "test" );
    const XMLCatalogReadResult result = XMLCatalogReadResult::readInTableOrder( catalog, XMLCatalogRoot{ root }, context, XMLCatalogTableTestUtil::kArrElement );
    (void)context.report();

    SW_EXPECT_EQUAL( 3u, result._loadedCount );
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

    sw::ValidationContext      context( "test" );
    const XMLCatalogReadResult documentResult = XMLCatalogReadResult::readInDocumentOrder( catalog, XMLCatalogRoot{ root }, context, XMLCatalogTableTestUtil::kArrElement );
    const XMLCatalogReadResult tableResult    = XMLCatalogReadResult::readInTableOrder( catalog, XMLCatalogRoot{ root }, context, XMLCatalogTableTestUtil::kArrElement );
    (void)context.report();

    SW_EXPECT_EQUAL( 1u, documentResult._loadedCount );
    SW_EXPECT_EQUAL( 1u, documentResult._failedCount );
    SW_EXPECT_EQUAL( 1u, tableResult._loadedCount );
    SW_EXPECT_EQUAL( 1u, tableResult._failedCount );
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

    sw::ValidationContext      context( "test" );
    const XMLCatalogReadResult result = XMLCatalogReadResult::readInDocumentOrder( catalog, XMLCatalogRoot{ root }, context, XMLCatalogTableTestUtil::kArrElement );
    (void)context.report();

    SW_EXPECT_EQUAL( 0u, result._loadedCount );
    SW_EXPECT_EQUAL( 1u, result._failedCount );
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

    sw::ValidationContext      context( "test" );
    const XMLCatalogReadResult result = XMLCatalogReadResult::readInDocumentOrder( catalog, XMLCatalogRoot{ root }, context, XMLCatalogTableTestUtil::kArrElement );
    SW_EXPECT_EQUAL( 0u, result._loadedCount );
    SW_EXPECT_TRUE( result.isClean() );

    const XMLCatalogReadResult uncounted = XMLCatalogReadResult::readInDocumentOrder( catalog, XMLCatalogRoot{ root }, context, XMLCatalogTableTestUtil::kArrUncounted );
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
    const XMLCatalogReadResult result = XMLCatalogReadResult::readChildren( catalog, root.findChild( "Def" ), context, XMLCatalogTableTestUtil::kArrOnce );
    const XMLCatalogReadResult empty  = XMLCatalogReadResult::readChildren( catalog, root.findChild( "Empty" ), context, XMLCatalogTableTestUtil::kArrOnce );
    SW_EXPECT_EQUAL( 1u, context.countWithLogID( "Xml.RepeatedElement" ) );
    SW_EXPECT_EQUAL( 0u, context.countWithLogID( "XMLCatalog.NoEntries" ) );
    (void)context.report();

    SW_EXPECT_EQUAL( 2u, result._failedCount );
    SW_EXPECT_EQUAL( 4u, result._loadedCount );
    SW_EXPECT_TRUE( empty.isClean() );
}

/**
 * @brief [XMLCatalogTableTest] 원소 하나 읽기는 이름이 같은 줄 하나만 부르고, 표에 없는 이름은 오류로 실패를 센다
 */
SW_TEST_CASE( XMLCatalogTableTest, SingleElementPicksTheRowByName )
{
    SW_EXPECT_LOG( "Xml.UnknownElement" );
    XMLDocument                document;
    const XMLNode              root = XMLCatalogTableTestUtil::parse( document, R"(<Root><Second/><Mystery/></Root>)" );
    XMLCatalogTableTestCatalog catalog;

    sw::ValidationContext      context( "test" );
    const XMLCatalogReadResult known   = XMLCatalogReadResult::readElement( catalog, root.findChild( "Second" ), context, XMLCatalogTableTestUtil::kArrElement );
    const XMLCatalogReadResult unknown = XMLCatalogReadResult::readElement( catalog, root.findChild( "Mystery" ), context, XMLCatalogTableTestUtil::kArrElement, "data.xml" );
    SW_EXPECT_EQUAL( 1u, context.countWithLogID( "Xml.UnknownElement" ) );
    (void)context.report();

    SW_EXPECT_EQUAL( 1u, known._loadedCount );
    SW_EXPECT_TRUE( known.isClean() );
    SW_EXPECT_EQUAL( 1u, unknown._failedCount );
    SW_REQUIRE_TRUE( catalog._listOrder.size() == 1 );
    SW_EXPECT_TRUE( catalog._listOrder[0] == hashed_string( "Second" ) );
}
