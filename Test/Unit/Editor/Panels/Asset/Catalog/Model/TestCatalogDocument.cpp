#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Asset/XMLWriter.h"

#include "Editor/Base/Workspace/Asset/CatalogXMLText.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Base/Workspace/Undo/EditInteraction.h"
#include "Editor/Base/Workspace/Undo/EditorUndoHistorySubsystem.h"
#include "Editor/Panels/Asset/Catalog/Model/CatalogCurve.h"
#include "Editor/Panels/Asset/Catalog/Model/CatalogDocument.h"
#include "Editor/Panels/Asset/Catalog/Model/CatalogFileSession.h"
#include "Editor/Panels/Asset/Catalog/Model/CatalogTableEditModel.h"

#include "Engine/Data/Serialization/Inherit/DataInheritance.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Editor/Panels/Asset/Catalog/Model/CatalogFileSessionTestAccess.h"
#include "Unit/Engine/Data/Serialization/Inherit/MapDataInheritanceSource.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestCatalogDocument )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct CatalogCurveTestAccess @brief `CatalogCurve` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CatalogCurveTestAccess
    {
        static constexpr const utf8* kTrySample      = "trySample";
        static constexpr const utf8* kComputeEndTime = "computeEndTime";

        static bool    trySample( const CatalogCurve& curve, float32 endTime, uint32 sampleCount, vector<float32>& outListValue ) { return test::ReflectedMethod<bool( const CatalogCurve&, float32, uint32, vector<float32>& )>::callStatic<CatalogCurve>( kTrySample, curve, endTime, sampleCount, outListValue ); }
        static float32 computeEndTime( const CatalogCurve& curve ) { return test::ReflectedMethod<float32( const CatalogCurve& )>::callStatic<CatalogCurve>( kComputeEndTime, curve ); }
    };

    /** @struct CatalogFileListTestAccess @brief `CatalogFileList` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CatalogFileListTestAccess
    {
        static constexpr const utf8* kGroupRebuildCountField = "_groupRebuildCount";

        static uint32 getGroupRebuildCount( const CatalogFileList& self ) { return test::ReflectedFieldRead::read<uint32>( self, kGroupRebuildCountField ); }
    };

    /** @struct CatalogDocumentTestAccess @brief `CatalogDocument` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CatalogDocumentTestAccess
    {
        static constexpr const utf8* kGetRootName = "getRootName";

        static string getRootName( const CatalogDocument& self ) { return test::ReflectedMethod<string()>::call( self, kGetRootName ); }
    };

    constexpr UndoBufferLimit kTestLimit{ 64, 1u << 20 }; ///< 테스트마다 새로 만드는 되돌리기 스택의 한도

    /** @brief 상속 · 자식 구역 테스트가 함께 쓰는 행 찾기입니다. */
    struct CatalogRowTestUtil
    {
        /** @brief 표에서 id 가 @p id 인 행의 번호입니다. 없으면 비어 있습니다. */
        static optional<int32> findRow( const CatalogDocument& document, string_view id )
        {
            for ( const int32 rowIndex : document.getParsed().getRowIndices() )
            {
                const string* pID = document.findCellValue( rowIndex, "id" );
                if ( pID != nullptr && string_view( *pID ) == id )
                    return rowIndex;
            }
            return nullopt;
        }
    };

    struct CatalogTestUtil
    {
        /** @brief 규칙 표(`data_catalog_inheritance.xml`)가 `Item` 의 열쇠를 `id` 로 선언한 카탈로그입니다. `Other` 는 선언이 없다. */
        static constexpr const utf8* kItems = "<?xml version=\"1.0\"?>\n"
                                              "<!-- 머리 <주석> -->\n"
                                              "<ItemCatalog version=\"2\">\n"
                                              "\t<Item id=\"a\" cost=\"1\"/>\n"
                                              "\t<Item id=\"b\" name=\"x &amp; y\">\n"
                                              "\t\t<Tag value='q'/>\n"
                                              "\t</Item>\n"
                                              "\t<Other id=\"c\"></Other>\n"
                                              "</ItemCatalog>\n";

        /** @brief 반사 형식(`VFXEffectDef`)의 효과 파일입니다. `_colorOverLife` 는 `ColorGradient` 형식이라 키 없는 채널도 곡선이다. */
        static constexpr const utf8* kCurves = "<VFXEffectDef>\n"
                                               "\t<_listEmitter>\n"
                                               "\t\t<VFXEmitterDef _name=\"Smoke\">\n"
                                               "\t\t\t<_sizeOverLife>\n"
                                               "\t\t\t\t<_listKey>\n"
                                               "\t\t\t\t\t<FloatCurveKey _time=\"0\" _value=\"1\" _interpolation=\"Linear\"/>\n"
                                               "\t\t\t\t\t<FloatCurveKey _time=\"2\" _value=\"3\" _interpolation=\"Linear\"/>\n"
                                               "\t\t\t\t\t<FloatCurveKey _time=\"oops\" _value=\"9\"/>\n"
                                               "\t\t\t\t</_listKey>\n"
                                               "\t\t\t</_sizeOverLife>\n"
                                               "\t\t\t<_colorOverLife>\n"
                                               "\t\t\t\t<_red><_listKey><FloatCurveKey _time=\"0\" _value=\"1\"/></_listKey></_red>\n"
                                               "\t\t\t\t<_green/>\n"
                                               "\t\t\t\t<_blue/>\n"
                                               "\t\t\t\t<_alpha/>\n"
                                               "\t\t\t</_colorOverLife>\n"
                                               "\t\t</VFXEmitterDef>\n"
                                               "\t</_listEmitter>\n"
                                               "</VFXEffectDef>\n";

        /** @brief 파싱에 실패하는지 봅니다. 실패하면 표가 비어야 합니다("깨진 문서는 테이블이 없다"). */
        static void expectParseFails( string_view text, const utf8* pExpectedError )
        {
            CatalogXMLText       parsed;
            const expected<void> result = parsed.parse( text );
            SW_REQUIRE_FALSE( result.has_value() );
            SW_EXPECT_FALSE( parsed.isParsed() );
            SW_EXPECT_TRUE( parsed.getElements().empty() );
            const string reason = StringUtil::toString( result.error() );
            SW_EXPECT_TRUE_MSG( reason.find( pExpectedError ) != string::npos, reason.c_str() );
        }

        /** @brief 편집 함수의 결과를 @p outEdited 에 받고 성공이면 true 입니다. */
        static bool take( const expected<string>& result, string& outEdited )
        {
            if ( result.has_value() )
                outEdited = *result;
            return result.has_value();
        }

        /** @brief 첫 @p name 원소의 번호입니다. 없으면 비어 있습니다. */
        static optional<int32> findElement( const CatalogXMLText& parsed, string_view name )
        {
            for ( size_t index = 0; index < parsed.getElements().size(); ++index )
            {
                if ( string_view( parsed.getElements()[index]._name ) == name )
                    return static_cast<int32>( index );
            }
            return nullopt;
        }
    };
    using Util = CatalogTestUtil;

    struct CatalogInheritanceTestUtil : CatalogRowTestUtil
    {
        static constexpr const utf8* kItems = "<ItemCatalog>\n"
                                              "\t<Item id=\"a\" name=\"A\" category=\"Armor\"/>\n"
                                              "\t<Item id=\"b\" _base=\"a\" name=\"B\"/>\n"
                                              "\t<Item id=\"c\" _base=\"common/definitions/catalogs/common.items.xml#far\"/>\n"
                                              "</ItemCatalog>\n";

        /** @brief 항목 상속의 다른 파일 부모(`common/definitions/catalogs/common.items.xml` 의 `far`)를 @p source 에 올립니다. */
        static void addFarCatalog( test::MapDataInheritanceSource& source )
        {
            source.add( "common/definitions/catalogs/common.items.xml", R"(<ItemCatalog><Item id="far" category="Armor" slot="Head" /></ItemCatalog>)" );
        }
    };

    struct CatalogChildTestUtil : CatalogRowTestUtil
    {
        static constexpr const utf8* kVisuals = "<ItemVisualCatalog>\n"
                                                "\t<ItemVisual id=\"a\">\n"
                                                "\t\t<Part name=\"Shell\" mesh=\"m\" material=\"x\">\n"
                                                "\t\t\t<Variant name=\"v1\" mesh=\"n\"/>\n"
                                                "\t\t</Part>\n"
                                                "\t\t<Part name=\"Trim\" mesh=\"t\"/>\n"
                                                "\t</ItemVisual>\n"
                                                "\t<ItemVisual id=\"b\" _base=\"a\"/>\n"
                                                "</ItemVisualCatalog>\n";
        static constexpr const utf8* kItems   = "<ItemCatalog>\n"
                                                "\t<Item id=\"a\" name=\"A\">\n"
                                                "\t\t<Stats armor=\"3\"/>\n"
                                                "\t\t<Requires tag=\"x\"/>\n"
                                                "\t\t<Requires tag=\"y\"/>\n"
                                                "\t</Item>\n"
                                                "\t<Item id=\"b\" _base=\"a\"/>\n"
                                                "</ItemCatalog>\n";

        static const CatalogChildSection* findSection( const vector<CatalogChildSection>& listSection, string_view title )
        {
            return VectorUtil::findIf( listSection, [title]( const CatalogChildSection& section )
            { return string_view( section._title ) == title; } );
        }

        static const CatalogChildNode::Cell* findCell( const CatalogChildNode& node, string_view column )
        {
            return VectorUtil::findIf( node._listCell, [column]( const CatalogChildNode::Cell& cell )
            { return string_view( cell._column ) == column; } );
        }

        static CatalogChildPath part( string_view name )
        {
            return CatalogChildPath{
                CatalogChildStep{ "Part", "name", string( name ), 0 }
            };
        }

        static bool contains( const CatalogDocument& document, string_view text ) { return string_view( document.getText() ).find( text ) != string_view::npos; }

        /** @brief 표 @p title 의 열쇠를 합친 순서로 잇습니다(뺀 원소 제외). */
        static string joinKeys( const CatalogDocument& document, int32 row, string_view title )
        {
            vector<CatalogChildSection> listSection;
            document.collectChildSections( row, listSection );
            const CatalogChildSection*               pSection = findSection( listSection, title );
            StringBuilder<constant::buffer::kMax256> keys;
            if ( pSection == nullptr )
                return string{};
            for ( const CatalogChildNode& node : pSection->_listNode )
            {
                if ( node._bRemoved == false )
                    keys.appendFormat( "%#,", node._path.back()._key );
            }
            return keys.toString();
        }
    };
} // namespace

// ---------------------------------------------------------------------- 파싱

SW_TEST_CASE( CatalogXMLTextTest, ParsesElementsAttributesAndNesting )
{
    CatalogXMLText parsed;
    SW_REQUIRE_TRUE( parsed.parse( Util::kItems ).has_value() );
    SW_REQUIRE_EQUAL( size_t{ 5 }, parsed.getElements().size() );
    const CatalogXMLElement& root = parsed.getElement( parsed.getRootIndex() );
    SW_EXPECT_TRUE( root._name == "ItemCatalog" );
    SW_EXPECT_EQUAL( size_t{ 3 }, parsed.getRowIndices().size() );

    const CatalogXMLElement& second = parsed.getElement( parsed.getRowIndices()[1] );
    SW_EXPECT_TRUE( second._listAttribute[1]._value == "x & y" ); // 씬 오브젝트를 풀었다
    SW_REQUIRE_EQUAL( size_t{ 1 }, second._listChild.size() );
    const CatalogXMLElement& tag = parsed.getElement( second._listChild[0] );
    SW_EXPECT_TRUE( tag._bSelfClosing );
    SW_EXPECT_TRUE( tag._listAttribute[0]._value == "q" ); // 작은따옴표
    SW_EXPECT_FALSE( second.findAttribute( "nope" ).has_value() );
}

SW_TEST_CASE( CatalogXMLTextTest, BrokenDocumentsAreRefusedWithAReason )
{
    Util::expectParseFails( "", "no root element" );
    Util::expectParseFails( "<!-- only a comment -->", "no root element" );
    Util::expectParseFails( "<a><b></a>", "does not match" );
    Util::expectParseFails( "<a></a><b/>", "more than one root" );
    Util::expectParseFails( "<a>", "never closed" );
    Util::expectParseFails( "</a>", "without an opening tag" );
    Util::expectParseFails( "<a x=1/>", "must be quoted" );
    Util::expectParseFails( "<a x/>", "without a value" );
    Util::expectParseFails( "<a x=\"1/>", "unterminated attribute" );
    Util::expectParseFails( "<a / >", "stray" );
    Util::expectParseFails( "<>", "without a name" );
    Util::expectParseFails( "<a", "unterminated start tag" );
    Util::expectParseFails( "<!-- open", "unterminated comment" );
    Util::expectParseFails( "<a>\n\n</b>", "line 3" ); // 줄 번호를 알려 준다
}

SW_TEST_CASE( CatalogXMLTextTest, MarkupInsideCommentsAndValuesIsNotAnElement )
{
    CatalogXMLText parsed;
    SW_REQUIRE_TRUE( parsed.parse( "<a v=\"&lt;x&gt; > /\"><!-- <b> --><![CDATA[<c>]]><?pi <d>?></a>" ).has_value() );
    SW_EXPECT_EQUAL( size_t{ 1 }, parsed.getElements().size() );
    SW_EXPECT_TRUE( parsed.getElement( 0 )._listAttribute[0]._value == "<x> > /" );
}

// 고치기나 훑기가 진 글은 받지 않아 글과 위치가 늘 짝이 맞는다. 글 상자의 글(`assign`)만 깨진 채로 든다.
SW_TEST_CASE( CatalogXMLSourceTest, RefusedEditKeepsTextAndPositionsTogether )
{
    CatalogXMLSource source;
    SW_REQUIRE_TRUE( source.assign( "<a><b x=\"1\"/></a>" ).has_value() );
    SW_EXPECT_FALSE( source.accept( string( "<a><b></a>" ) ).has_value() );
    SW_EXPECT_FALSE( source.accept( CatalogXMLText::removeAttribute( source.getText(), source.getParsed().getElement( 1 ), "none" ) ).has_value() );
    SW_EXPECT_TRUE( source.getText() == "<a><b x=\"1\"/></a>" );
    SW_EXPECT_TRUE( source.getElementText( source.getParsed().getElement( 1 ) ) == "<b x=\"1\"/>" );

    SW_REQUIRE_TRUE( source.accept( CatalogXMLText::setAttributeValue( source.getText(), source.getParsed().getElement( 1 ), "x", "1000" ) ).has_value() );
    SW_EXPECT_TRUE( source.getElementText( source.getParsed().getElement( 1 ) ) == "<b x=\"1000\"/>" );

    SW_EXPECT_FALSE( source.assign( "<a" ).has_value() );
    SW_EXPECT_TRUE( source.getText() == "<a" );
    SW_EXPECT_FALSE( source.getParsed().isParsed() );
}

// ---------------------------------------------------------------------- 원문 편집: 건드린 곳 말고는 한 글자도 바뀌지 않는다

SW_TEST_CASE( CatalogXMLTextTest, SetAttributeKeepsEverythingElse )
{
    const string   text = "<a  x = \"1\"   y='2'/>";
    CatalogXMLText parsed;
    SW_REQUIRE_TRUE( parsed.parse( text ).has_value() );
    string edited;
    SW_REQUIRE_TRUE( Util::take( CatalogXMLText::setAttributeValue( text, parsed.getElement( 0 ), "x", "5" ), edited ) );
    SW_EXPECT_TRUE( edited == "<a  x = \"5\"   y='2'/>" );

    SW_REQUIRE_TRUE( Util::take( CatalogXMLText::setAttributeValue( text, parsed.getElement( 0 ), "z", "<&>" ), edited ) );
    SW_REQUIRE_TRUE( parsed.parse( edited ).has_value() ); // 새 속성은 끝에 붙고 값은 이스케이프한다
    SW_EXPECT_TRUE( parsed.getElement( 0 )._listAttribute[2]._value == "<&>" );
    SW_EXPECT_TRUE( edited.find( "y='2'" ) != string::npos );

    SW_REQUIRE_TRUE( parsed.parse( text ).has_value() );
    SW_EXPECT_FALSE( Util::take( CatalogXMLText::setAttributeValue( text, parsed.getElement( 0 ), "", "1" ), edited ) );
}

SW_TEST_CASE( CatalogXMLTextTest, FirstAttributeOfABareElementGoesAfterTheName )
{
    const string   text = "<a/>";
    CatalogXMLText parsed;
    SW_REQUIRE_TRUE( parsed.parse( text ).has_value() );
    string edited;
    SW_REQUIRE_TRUE( Util::take( CatalogXMLText::setAttributeValue( text, parsed.getElement( 0 ), "x", "1" ), edited ) );
    SW_EXPECT_TRUE( edited == "<a x=\"1\"/>" );
}

SW_TEST_CASE( CatalogXMLTextTest, RemoveAttributeTakesItsLeadingSpace )
{
    const string   text = "<a x=\"1\" y=\"2\"/>";
    CatalogXMLText parsed;
    SW_REQUIRE_TRUE( parsed.parse( text ).has_value() );
    string edited;
    SW_REQUIRE_TRUE( Util::take( CatalogXMLText::removeAttribute( text, parsed.getElement( 0 ), "x" ), edited ) );
    SW_EXPECT_TRUE( edited == "<a y=\"2\"/>" );
    const expected<string> missing = CatalogXMLText::removeAttribute( text, parsed.getElement( 0 ), "z" );
    SW_REQUIRE_FALSE( missing.has_value() );
    SW_EXPECT_TRUE( missing.error().detail() == "z" );
}

SW_TEST_CASE( CatalogXMLTextTest, AppendingOpensASelfClosedParent )
{
    const string   text = "<r>\n\t<a/>\n</r>\n";
    CatalogXMLText parsed;
    SW_REQUIRE_TRUE( parsed.parse( text ).has_value() );
    string edited;
    SW_REQUIRE_TRUE( Util::take( CatalogXMLText::appendChildElement( text, parsed.getElement( 1 ), parsed.getElements(), "c", {
                                                                                                                                  { "k", "v" }
    } ),
                                 edited ) );
    SW_EXPECT_TRUE( edited == "<r>\n\t<a>\n\t\t<c k=\"v\" />\n\t</a>\n</r>\n" );
}

SW_TEST_CASE( CatalogXMLTextTest, AppendingFollowsTheSiblingIndentAndNewlineStyle )
{
    const string   text = "<r>\r\n    <a/>\r\n</r>\r\n";
    CatalogXMLText parsed;
    SW_REQUIRE_TRUE( parsed.parse( text ).has_value() );
    string edited;
    SW_REQUIRE_TRUE( Util::take( CatalogXMLText::appendChildElement( text, parsed.getElement( 0 ), parsed.getElements(), "b", {} ), edited ) );
    SW_EXPECT_TRUE( edited == "<r>\r\n    <a/>\r\n    <b />\r\n</r>\r\n" );
    SW_EXPECT_FALSE( Util::take( CatalogXMLText::appendChildElement( text, parsed.getElement( 0 ), parsed.getElements(), "", {} ), edited ) );
}

SW_TEST_CASE( CatalogXMLTextTest, AppendingIntoAnOneLineElementBreaksTheLine )
{
    const string   text = "<r></r>";
    CatalogXMLText parsed;
    SW_REQUIRE_TRUE( parsed.parse( text ).has_value() );
    string edited;
    SW_REQUIRE_TRUE( Util::take( CatalogXMLText::appendChildElement( text, parsed.getElement( 0 ), parsed.getElements(), "b", {} ), edited ) );
    SW_EXPECT_TRUE( edited == "<r>\n\t<b />\n</r>" );
}

SW_TEST_CASE( CatalogXMLTextTest, RemovingAnElementTakesItsLineOnlyWhenItOwnsIt )
{
    const string   text = "<r>\n\t<a/>\n\t<b/><c/>\n</r>";
    CatalogXMLText parsed;
    SW_REQUIRE_TRUE( parsed.parse( text ).has_value() );
    string edited;
    SW_REQUIRE_TRUE( Util::take( CatalogXMLText::removeElement( text, parsed.getElement( 1 ) ), edited ) );
    SW_EXPECT_TRUE( edited == "<r>\n\t<b/><c/>\n</r>" );
    SW_REQUIRE_TRUE( Util::take( CatalogXMLText::removeElement( text, parsed.getElement( 2 ) ), edited ) );
    SW_EXPECT_TRUE( edited == "<r>\n\t<a/>\n\t<c/>\n</r>" );
    SW_EXPECT_FALSE( Util::take( CatalogXMLText::removeElement( text, parsed.getElement( 0 ) ), edited ) ); // 루트
}

// ---------------------------------------------------------------------- 문서

SW_TEST_CASE( CatalogDocumentTest, GroupsCollectRowsAndColumnsInOrder )
{
    CommandStack    documentStack{ kTestLimit };
    CatalogDocument document{ documentStack };
    SW_REQUIRE_TRUE( document.load( Util::kItems ) );
    SW_EXPECT_TRUE( CatalogDocumentTestAccess::getRootName( document ) == "ItemCatalog" );
    SW_EXPECT_FALSE( document.isUnsaved() );
    SW_REQUIRE_EQUAL( size_t{ 2 }, document.getGroups().size() );
    const CatalogDocument::Group& items = document.getGroups()[0];
    SW_EXPECT_TRUE( items._name == "Item" );
    SW_EXPECT_EQUAL( size_t{ 2 }, items._listRow.size() );
    SW_REQUIRE_EQUAL( size_t{ 3 }, items._listColumn.size() );
    SW_EXPECT_TRUE( items._listColumn[0] == "id" );
    SW_EXPECT_TRUE( items._listColumn[1] == "cost" );
    SW_EXPECT_TRUE( items._listColumn[2] == "name" );

    const string* pCost = document.findCellValue( items._listRow[0], "cost" );
    SW_REQUIRE_NOT_NULL( pCost );
    SW_EXPECT_TRUE( *pCost == "1" );
    SW_EXPECT_TRUE( document.findCellValue( items._listRow[1], "cost" ) == nullptr );
    SW_EXPECT_TRUE( document.findCellValue( 999, "cost" ) == nullptr );
}

SW_TEST_CASE( CatalogDocumentTest, EditsUndoRedoAndDirtyTrackTheText )
{
    CommandStack    documentStack{ kTestLimit };
    CatalogDocument document{ documentStack };
    SW_REQUIRE_TRUE( document.load( Util::kItems ) );
    const int32 row = document.getGroups()[0]._listRow[0];
    SW_EXPECT_FALSE( documentStack.canUndo() );

    SW_REQUIRE_TRUE( document.setCell( row, "cost", "7" ) );
    SW_EXPECT_TRUE( document.isUnsaved() );
    SW_EXPECT_TRUE( *document.findCellValue( row, "cost" ) == "7" );

    documentStack.undo();
    SW_EXPECT_FALSE( document.isUnsaved() );
    SW_EXPECT_TRUE( *document.findCellValue( row, "cost" ) == "1" );
    SW_EXPECT_TRUE( documentStack.canRedo() );

    documentStack.redo();
    SW_EXPECT_TRUE( *document.findCellValue( row, "cost" ) == "7" );
    document.markSaved();
    SW_EXPECT_FALSE( document.isUnsaved() );
    SW_EXPECT_TRUE( documentStack.canUndo() ); // 저장해도 되돌릴 수 있다

    SW_REQUIRE_TRUE( document.unsetCell( row, "cost" ) );
    SW_EXPECT_TRUE( document.findCellValue( row, "cost" ) == nullptr );
    SW_EXPECT_FALSE( documentStack.canRedo() ); // 새 편집이 다시 하기를 지운다
    document.revert();
    SW_EXPECT_TRUE( *document.findCellValue( row, "cost" ) == "7" );
    SW_EXPECT_FALSE( document.isUnsaved() );

    documentStack.undo(); // 되돌리기(Revert)로 버린 편집도 돌아온다
    SW_EXPECT_TRUE( document.isUnsaved() );
    SW_EXPECT_TRUE( document.findCellValue( row, "cost" ) == nullptr );
}

SW_TEST_CASE( CatalogDocumentTest, UndoHistoryIsBounded )
{
    CommandStack    documentStack{ kTestLimit };
    CatalogDocument document{ documentStack };
    SW_REQUIRE_TRUE( document.load( "<r x=\"0\"/>" ) );
    for ( size_t index = 0; index < static_cast<size_t>( kTestLimit._maxCommandCount ) + 5; ++index )
    {
        SW_REQUIRE_TRUE( document.setCell( 0, "x", to_string( static_cast<uint64>( index + 1 ) ) ) );
    }
    uint32 undoCount = 0;
    while ( documentStack.canUndo() )
    {
        documentStack.undo();
        ++undoCount;
    }
    SW_EXPECT_EQUAL( kTestLimit._maxCommandCount, undoCount ); // 스택이 받은 한도다(설정 값은 `EditorUndoHistorySubsystem` 이 넘긴다)
}

// 빈 값을 적으면 로더가 읽지 못하고, 같은 id 를 적으면 로더가 거절한다 — 새 행은 바로 검증을 통과하는 모양이어야 한다.
SW_TEST_CASE( CatalogDocumentTest, AddedRowFollowsTheLastRowWithUniqueNames )
{
    CommandStack    documentStack{ kTestLimit };
    CatalogDocument document{ documentStack };
    SW_REQUIRE_TRUE( document.load( "<ItemCatalog>\n\t<Item id=\"a\" cost=\"1\"/>\n\t<Item id=\"b\" cost=\"5\"/>\n\t<Note id=\"n\" text=\"hi\"/>\n\t<Note id=\"m\"/>\n</ItemCatalog>\n" ) );
    SW_REQUIRE_TRUE( document.addRow( "Item" ) );
    const CatalogDocument::Group* pItems = &document.getGroups()[0];
    SW_REQUIRE_EQUAL( size_t{ 3 }, pItems->_listRow.size() );
    SW_EXPECT_TRUE( *document.findCellValue( pItems->_listRow[2], "id" ) == "new" );
    SW_EXPECT_TRUE( *document.findCellValue( pItems->_listRow[2], "cost" ) == "5" );

    SW_REQUIRE_TRUE( document.addRow( "Item" ) );
    pItems = &document.getGroups()[0];
    SW_EXPECT_TRUE( *document.findCellValue( pItems->_listRow[3], "id" ) == "new_2" );
    SW_EXPECT_TRUE( pItems->_duplicateID.empty() );

    SW_REQUIRE_TRUE( document.addRow( "Note" ) ); // 마지막 행에 없는 칸은 빈 값으로 적지 않는다
    const CatalogDocument::Group& notes = document.getGroups()[1];
    SW_EXPECT_TRUE( document.findCellValue( notes._listRow.back(), "text" ) == nullptr );
    SW_EXPECT_TRUE( *document.findCellValue( notes._listRow.back(), "id" ) == "m" ); // 열쇠를 선언하지 않은 종류는 `id` 칸도 마지막 행을 따른다

    SW_REQUIRE_TRUE( document.addRow( "Brand" ) ); // 열쇠를 선언하지 않은 새 묶음은 칸 없이 시작한다
    SW_REQUIRE_EQUAL( size_t{ 3 }, document.getGroups().size() );
    SW_EXPECT_TRUE( document.findCellValue( document.getGroups()[2]._listRow[0], "id" ) == nullptr );
}

// 열쇠 칸은 규칙 표의 선언에서 온다. 칸 이름이 `id` 가 아니어도(소켓 표의 `name`) 새 행은 겹치지 않는 열쇠를 받는다.
SW_TEST_CASE( CatalogDocumentTest, AddedRowFillsTheDeclaredKeyNotAGuessedOne )
{
    CommandStack    documentStack{ kTestLimit };
    CatalogDocument document{ documentStack };
    SW_REQUIRE_TRUE( document.load( "<SocketSet>\n\t<Socket name=\"hand\" id=\"1\"/>\n</SocketSet>\n" ) );
    SW_REQUIRE_TRUE( document.addRow( "Socket" ) );
    const CatalogDocument::Group& sockets = document.getGroups()[0];
    SW_REQUIRE_EQUAL( size_t{ 2 }, sockets._listRow.size() );
    SW_EXPECT_TRUE( *document.findCellValue( sockets._listRow[1], "name" ) == "new" );
    SW_EXPECT_TRUE( *document.findCellValue( sockets._listRow[1], "id" ) == "1" ); // 선언하지 않은 `id` 칸은 열쇠가 아니다
    SW_REQUIRE_TRUE( document.addRow( "VirtualBone" ) );                           // 선언한 종류의 첫 행은 열쇠 하나로 시작한다
    SW_EXPECT_TRUE( *document.findCellValue( document.getGroups()[1]._listRow[0], "name" ) == "new" );
}

SW_TEST_CASE( CatalogDocumentTest, DuplicatedRowKeepsChildrenAndGetsANewName )
{
    CommandStack    documentStack{ kTestLimit };
    CatalogDocument document{ documentStack };
    SW_REQUIRE_TRUE( document.load( Util::kItems ) );
    const int32 row = document.getGroups()[0]._listRow[1]; // 자식 Tag 가 있는 b
    SW_REQUIRE_TRUE( document.duplicateRow( row ) );
    const CatalogDocument::Group& items = document.getGroups()[0];
    SW_REQUIRE_EQUAL( size_t{ 3 }, items._listRow.size() );
    const int32 copy = items._listRow[2];
    SW_EXPECT_TRUE( *document.findCellValue( copy, "id" ) == "b_copy" );
    SW_EXPECT_TRUE( *document.findCellValue( copy, "name" ) == "x & y" ); // 이름은 열쇠가 아니라 겹쳐도 된다
    SW_EXPECT_EQUAL( size_t{ 1 }, document.getParsed().getElement( copy )._listChild.size() );
    SW_EXPECT_TRUE( document.getText().find( "<!-- 머리 <주석> -->" ) != string::npos );

    SW_REQUIRE_TRUE( document.duplicateRow( items._listRow[1] ) ); // 또 복사해도 겹치지 않는다
    SW_EXPECT_TRUE( *document.findCellValue( document.getGroups()[0]._listRow[2], "id" ) == "b_copy_2" );

    documentStack.undo();
    documentStack.undo(); // 복사 한 번이 되돌리기 한 번이다
    SW_EXPECT_FALSE( document.isUnsaved() );

    SW_EXPECT_FALSE( document.duplicateRow( document.getParsed().getRootIndex() ) ); // 루트는 행이 아니다
    SW_EXPECT_FALSE( document.getError().empty() );
    SW_EXPECT_FALSE( document.duplicateRow( 999 ) );
    SW_EXPECT_FALSE( document.isUnsaved() );
}

SW_TEST_CASE( CatalogXMLTextTest, DuplicatingAnElementCopiesItsTextOntoANewLine )
{
    const string   text = "<r>\r\n  <a x=\"1\"><!-- c --></a>\r\n</r>\r\n";
    CatalogXMLText parsed;
    SW_REQUIRE_TRUE( parsed.parse( text ).has_value() );
    string edited;
    SW_REQUIRE_TRUE( Util::take( CatalogXMLText::duplicateElement( text, parsed.getElement( 1 ) ), edited ) );
    SW_EXPECT_TRUE( edited == "<r>\r\n  <a x=\"1\"><!-- c --></a>\r\n  <a x=\"1\"><!-- c --></a>\r\n</r>\r\n" );
    SW_EXPECT_FALSE( Util::take( CatalogXMLText::duplicateElement( text, parsed.getElement( 0 ) ), edited ) );
}

// 로더가 겹친 id 를 거절하므로 저장하기 전에 표가 알린다. 이름은 겹쳐도 되고, 열쇠는 규칙 표가 선언한 칸뿐이다.
SW_TEST_CASE( CatalogDocumentTest, GroupsReportASharedID )
{
    CommandStack    documentStack{ kTestLimit };
    CatalogDocument document{ documentStack };
    SW_REQUIRE_TRUE( document.load( "<ItemCatalog><Item id=\"x\" name=\"same\"/><Item id=\"y\" name=\"same\"/><Item id=\"x\"/><Note id=\"k\"/><Note id=\"k\"/></ItemCatalog>" ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, document.getGroups().size() );
    SW_EXPECT_TRUE( document.getGroups()[0]._duplicateID == "x" );
    SW_EXPECT_TRUE( document.getGroups()[1]._duplicateID.empty() ); // `Note` 는 열쇠를 선언하지 않았다 — 칸 이름으로 짐작하지 않는다
    SW_EXPECT_EQUAL( 5u, document.countRows() );
    SW_REQUIRE_TRUE( document.setCell( document.getGroups()[0]._listRow[2], "id", "z" ) );
    SW_EXPECT_TRUE( document.getGroups()[0]._duplicateID.empty() );
}

SW_TEST_CASE( CatalogDocumentTest, RowFilterMatchesCellValues )
{
    CommandStack    documentStack{ kTestLimit };
    CatalogDocument document{ documentStack };
    SW_REQUIRE_TRUE( document.load( Util::kItems ) );
    const CatalogDocument::Group& items = document.getGroups()[0];
    vector<int32>                 listRow;
    document.collectVisibleRows( items, "", listRow );
    SW_EXPECT_EQUAL( size_t{ 2 }, listRow.size() );
    document.collectVisibleRows( items, "  X & ", listRow ); // 앞뒤 공백 · 대소문자 무시
    SW_REQUIRE_EQUAL( size_t{ 1 }, listRow.size() );
    SW_EXPECT_EQUAL( items._listRow[1], listRow[0] );
    document.collectVisibleRows( items, "nothing", listRow );
    SW_EXPECT_TRUE( listRow.empty() );
}

// 창이 프레임마다 모든 표를 거르지 않게 거른 행을 들고, 문서 세대나 거르개 글이 바뀔 때만 다시 거른다.
SW_TEST_CASE( CatalogDocumentTest, VisibleRowsFollowTheDocumentAndTheFilter )
{
    CommandStack    documentStack{ kTestLimit };
    CatalogDocument document{ documentStack };
    SW_REQUIRE_TRUE( document.load( Util::kItems ) );
    CatalogVisibleRows visibleRows;
    visibleRows.sync( document, "" );
    SW_EXPECT_EQUAL( size_t{ 2 }, visibleRows.get( 0 ).size() );

    visibleRows.sync( document, "  X & " );
    SW_REQUIRE_EQUAL( size_t{ 1 }, visibleRows.get( 0 ).size() );
    const int32 firstShown = visibleRows.get( 0 )[0];

    visibleRows.sync( document, "  X & " ); // 같은 입력은 그대로다
    SW_REQUIRE_EQUAL( size_t{ 1 }, visibleRows.get( 0 ).size() );
    SW_EXPECT_EQUAL( firstShown, visibleRows.get( 0 )[0] );

    SW_REQUIRE_TRUE( document.removeRow( firstShown ) ); // 문서가 바뀌면(세대) 다시 거른다
    visibleRows.sync( document, "  X & " );
    SW_EXPECT_TRUE( visibleRows.get( 0 ).empty() );
}

// 자동 저장 사본 · 옮긴 문서의 편집은 되돌리기 단계 없이 얹는다. 저장한 글과 다르면 미저장이고, 되돌리기로 온 글이 저장한 글이 아니면 깨끗하다고 하지 않는다.
SW_TEST_CASE( CatalogDocumentTest, AppliedTextIsUnsavedUnlessItIsTheSavedText )
{
    CommandStack    documentStack{ kTestLimit };
    CatalogDocument document{ documentStack };
    uint32          appliedCount = 0;
    document.setUndoAppliedDelegate( SW_DELEGATE_LAMBDA( Delegate<void()>, [&appliedCount]()
    { ++appliedCount; } ) );
    SW_REQUIRE_TRUE( document.load( "<a/>" ) );

    document.applyText( "<a/>" ); // 되돌리기 왕복 점검 — 같은 글은 저장 지점을 건드리지 않는다
    SW_EXPECT_FALSE( document.isUnsaved() );
    document.applyText( "<a x=\"1\"/>" );
    SW_EXPECT_TRUE( document.isUnsaved() );
    SW_EXPECT_TRUE( document.getParsed().getElement( 0 )._listAttribute.size() == 1 );
    SW_EXPECT_EQUAL( 2u, appliedCount ); // 표 · 도메인 모델이 새 글로 다시 짓는다
    SW_EXPECT_FALSE( documentStack.canUndo() );
    document.applyText( "<a/>" );
    SW_EXPECT_FALSE( document.isUnsaved() );

    SW_REQUIRE_TRUE( document.replaceTextChecked( "<a x=\"2\"/>" ) );
    document.applyText( "<a x=\"2\"/>" ); // 미저장 문서의 왕복 점검도 저장 지점을 잃지 않는다
    documentStack.undo();
    SW_EXPECT_TRUE( document.getText() == "<a/>" );
    SW_EXPECT_FALSE( document.isUnsaved() );

    documentStack.redo();
    document.applyText( "<a/>" ); // 저장한 글이라 깨끗하다
    SW_EXPECT_FALSE( document.isUnsaved() );
    documentStack.undo();
    documentStack.redo(); // 저장한 글이 아닌 단계로 다시 왔다
    SW_EXPECT_TRUE( document.isUnsaved() );
}

// 글 상자 입력은 칸을 떠날 때까지(위젯이 활성인 끄는 구간) 되돌리기 한 단계다 — 칸을 떠난 뒤 `flushEdit` 가 올린다.
SW_TEST_CASE( CatalogDocumentTest, TextBoxEditsAreOneUndoStepPerVisit )
{
    EditInteraction interaction = EditInteraction::Commit; // 창의 `EditorWidgets::getEditInteraction` 자리
    CommandStack    documentStack{ kTestLimit };
    CatalogDocument document{ documentStack, SW_DELEGATE_LAMBDA( CatalogDocument::InteractionDelegate, [&interaction]()
    { return interaction; } ) };
    SW_REQUIRE_TRUE( document.load( "<a/>" ) );
    document.replaceText( "<a/>" ); // 같은 글은 편집이 아니다
    SW_EXPECT_FALSE( documentStack.canUndo() );
    interaction = EditInteraction::Continuous; // 글 상자를 치는 중
    document.replaceText( "<a x=\"1\"/>" );
    document.replaceText( "<a x=\"12\"/>" );
    SW_EXPECT_FALSE( documentStack.canUndo() ); // 구간을 쥐었다
    interaction = EditInteraction::Commit;      // 칸을 떠났다
    document.flushEdit();
    document.replaceText( "<a x=\"123\"/>" );
    documentStack.undo();
    SW_EXPECT_TRUE( document.getText() == "<a x=\"12\"/>" );
    documentStack.undo();
    SW_EXPECT_TRUE( document.getText() == "<a/>" );
    SW_EXPECT_FALSE( documentStack.canUndo() );
    documentStack.redo();
    SW_EXPECT_TRUE( document.getText() == "<a x=\"12\"/>" );
}

SW_TEST_CASE( CatalogDocumentTest, RemovedRowAndRefusedRoot )
{
    CommandStack    documentStack{ kTestLimit };
    CatalogDocument document{ documentStack };
    SW_REQUIRE_TRUE( document.load( Util::kItems ) );
    SW_REQUIRE_TRUE( document.removeRow( document.getGroups()[1]._listRow[0] ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, document.getGroups().size() );
    SW_EXPECT_FALSE( document.removeRow( document.getParsed().getRootIndex() ) );
    SW_EXPECT_FALSE( document.getError().empty() );
}

// 깨진 원문은 글 상자로 고치게 열리지만 표 편집은 거절한다.
SW_TEST_CASE( CatalogDocumentTest, BrokenTextOpensButRefusesTableEdits )
{
    CommandStack    documentStack{ kTestLimit };
    CatalogDocument document{ documentStack };
    SW_EXPECT_FALSE( document.load( "<a><b></a>" ) );
    SW_EXPECT_FALSE( document.isParsed() );
    SW_EXPECT_FALSE( document.getError().empty() );
    SW_EXPECT_TRUE( CatalogDocumentTestAccess::getRootName( document ).empty() );
    SW_EXPECT_TRUE( document.getText() == "<a><b></a>" );
    SW_EXPECT_FALSE( document.setCell( 0, "x", "1" ) );
    SW_EXPECT_FALSE( document.unsetCell( 0, "x" ) );
    SW_EXPECT_FALSE( document.addRow( "Item" ) );
    SW_EXPECT_FALSE( document.removeRow( 0 ) );
    SW_EXPECT_FALSE( document.addChild( 0, "c", {} ) );

    document.replaceText( "<a/>" );
    SW_EXPECT_TRUE( document.isParsed() );
    SW_EXPECT_TRUE( document.getError().empty() );
    documentStack.undo();
    SW_EXPECT_FALSE( document.isParsed() );
}

// ---------------------------------------------------------------------- 곡선

SW_TEST_CASE( CatalogCurveModelTest, FindsCurvesWithLabelsAndKeys )
{
    CatalogXMLText parsed;
    SW_REQUIRE_TRUE( parsed.parse( Util::kCurves ).has_value() );
    vector<CatalogCurve> listCurve;
    CatalogCurve::collectCurves( parsed, parsed.getRootIndex(), listCurve );
    SW_REQUIRE_EQUAL( size_t{ 5 }, listCurve.size() );
    SW_EXPECT_TRUE( listCurve[0]._label == "_listEmitter/VFXEmitterDef(Smoke)/_sizeOverLife" );
    SW_EXPECT_FALSE( listCurve[0]._gradientChannel.has_value() ); // 그래디언트 형식의 칸이 아니다
    SW_REQUIRE_EQUAL( size_t{ 3 }, listCurve[0]._listKey.size() );
    SW_EXPECT_TRUE( listCurve[0]._listKey[0]._bValid );
    SW_EXPECT_NEAR( 2.0f, listCurve[0]._listKey[1]._time, 1e-5f );
    SW_EXPECT_FALSE( listCurve[0]._listKey[2]._bValid ); // 숫자가 아닌 시각
    SW_EXPECT_TRUE( listCurve[1]._label == "_listEmitter/VFXEmitterDef(Smoke)/_colorOverLife/_red" );
    SW_EXPECT_TRUE( listCurve[2]._listKey.empty() );                                                     // 키 없는 채널도 곡선이다(형식이 선언한 칸)
    SW_EXPECT_TRUE( listCurve[4]._gradientChannel.has_value() && *listCurve[4]._gradientChannel == 3u ); // 선언 차례의 넷째 칸이 알파다

    vector<CatalogCurve> listNone;
    CatalogCurve::collectCurves( parsed, 999, listNone );
    SW_EXPECT_TRUE( listNone.empty() );
}

SW_TEST_CASE( CatalogCurveModelTest, GradientNeedsAllFourChannels )
{
    CatalogXMLText parsed;
    SW_REQUIRE_TRUE( parsed.parse( Util::kCurves ).has_value() );
    vector<CatalogCurve> listCurve;
    CatalogCurve::collectCurves( parsed, parsed.getRootIndex(), listCurve );
    vector<CatalogGradient> listGradient;
    CatalogCurve::collectGradients( listCurve, listGradient );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listGradient.size() );
    SW_EXPECT_TRUE( listGradient[0]._label == "_listEmitter/VFXEmitterDef(Smoke)/_colorOverLife" );
    SW_EXPECT_EQUAL( 4, listGradient[0]._alpha );

    listCurve.pop_back(); // 알파가 없다
    CatalogCurve::collectGradients( listCurve, listGradient );
    SW_EXPECT_TRUE( listGradient.empty() );
}

// 채널 이름만 같고 그래디언트 형식이 아닌 곳(반사 형식이 없는 파일)은 그래디언트도, 키 없는 빈 곡선도 아니다.
SW_TEST_CASE( CatalogCurveModelTest, GradientComesFromTheTypeNotTheChannelNames )
{
    CatalogXMLText parsed;
    SW_REQUIRE_TRUE( parsed.parse( "<Unreflected><_tint><_red><_listKey><FloatCurveKey _time=\"0\" _value=\"1\"/></_listKey></_red><_green/><_blue/><_alpha/></_tint></Unreflected>" ).has_value() );
    vector<CatalogCurve> listCurve;
    CatalogCurve::collectCurves( parsed, parsed.getRootIndex(), listCurve );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listCurve.size() ); // 키가 있는 `_red` 만 모양으로 곡선이다
    SW_EXPECT_FALSE( listCurve[0]._gradientChannel.has_value() );
    vector<CatalogGradient> listGradient;
    CatalogCurve::collectGradients( listCurve, listGradient );
    SW_EXPECT_TRUE( listGradient.empty() );
}

SW_TEST_CASE( CatalogCurveModelTest, SamplingUsesOnlyValidKeys )
{
    CatalogXMLText parsed;
    SW_REQUIRE_TRUE( parsed.parse( Util::kCurves ).has_value() );
    vector<CatalogCurve> listCurve;
    CatalogCurve::collectCurves( parsed, parsed.getRootIndex(), listCurve );
    const CatalogCurve& size = listCurve[0];
    SW_EXPECT_EQUAL( size_t{ 2 }, CatalogCurve::makeFloatCurve( size )._listKey.size() );
    SW_EXPECT_NEAR( 2.0f, CatalogCurveTestAccess::computeEndTime( size ), 1e-5f );

    vector<float32> listValue;
    SW_REQUIRE_TRUE( CatalogCurveTestAccess::trySample( size, 2.0f, 3, listValue ) );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listValue.size() );
    SW_EXPECT_NEAR( 1.0f, listValue[0], 1e-4f );
    SW_EXPECT_NEAR( 2.0f, listValue[1], 1e-4f );
    SW_EXPECT_NEAR( 3.0f, listValue[2], 1e-4f );

    SW_EXPECT_FALSE( CatalogCurveTestAccess::trySample( size, 2.0f, 1, listValue ) );
    SW_EXPECT_FALSE( CatalogCurveTestAccess::trySample( listCurve[2], 2.0f, 3, listValue ) ); // 키가 없다
    SW_EXPECT_NEAR( 1.0f, CatalogCurveTestAccess::computeEndTime( listCurve[2] ), 1e-5f );    // 빈 곡선은 1 초 창이다
}

// 빈 채널에 처음 더하면 시각 0 값 1, 그다음은 마지막 키 뒤 한 걸음에 같은 값이다.
SW_TEST_CASE( CatalogCurveModelTest, AddKeyContinuesAfterTheLastKey )
{
    CommandStack    documentStack{ kTestLimit };
    CatalogDocument document{ documentStack };
    SW_REQUIRE_TRUE( document.load( Util::kCurves ) );
    const int32 green = Util::findElement( document.getParsed(), "_green" ).value();
    SW_REQUIRE_TRUE( green >= 0 );
    SW_REQUIRE_TRUE( CatalogCurve::addKey( document, green ) );
    SW_REQUIRE_TRUE( CatalogCurve::addKey( document, green ) );

    vector<CatalogCurve> listCurve;
    CatalogCurve::collectCurves( document.getParsed(), document.getParsed().getRootIndex(), listCurve );
    const CatalogCurve* pGreen = nullptr;
    for ( const CatalogCurve& curve : listCurve )
    {
        if ( curve._channel == "_green" )
            pGreen = &curve;
    }
    SW_REQUIRE_NOT_NULL( pGreen );
    SW_REQUIRE_EQUAL( size_t{ 2 }, pGreen->_listKey.size() );
    SW_EXPECT_NEAR( 0.0f, pGreen->_listKey[0]._time, 1e-5f );
    SW_EXPECT_NEAR( 1.0f, pGreen->_listKey[0]._value, 1e-5f );
    SW_EXPECT_NEAR( 0.1f, pGreen->_listKey[1]._time, 1e-5f );
    SW_EXPECT_NEAR( 1.0f, pGreen->_listKey[1]._value, 1e-5f );
    SW_EXPECT_FALSE( CatalogCurve::addKey( document, -1 ) );
    SW_EXPECT_FALSE( document.getError().empty() );
}

// 그래프에서 끈 곡선을 적는다: 읽은 키를 시각 순으로 짝지어 고치고, 모자란 키는 더하고 남는 키는 지운다. 읽지 못한 키는 그대로 두고, 한 번이 되돌리기 한 단계다.
SW_TEST_CASE( CatalogCurveModelTest, ApplyEditedCurveMatchesTheGraph )
{
    CommandStack    documentStack{ kTestLimit };
    CatalogDocument document{ documentStack };
    SW_REQUIRE_TRUE( document.load( Util::kCurves ) );
    const int32 size = Util::findElement( document.getParsed(), "_sizeOverLife" ).value();
    SW_REQUIRE_TRUE( size >= 0 );

    FloatCurve edited;
    (void)edited.addKey( 0.5f, 2.0f, CurveInterpolation::Linear );
    (void)edited.addKey( 2.0f, 3.0f, CurveInterpolation::Linear );
    (void)edited.addKey( 4.0f, 5.0f, CurveInterpolation::Constant );
    SW_REQUIRE_TRUE( CatalogCurve::applyEditedCurve( document, size, edited ) );

    const auto findSize = [&document]()
    {
        vector<CatalogCurve> listCurve;
        CatalogCurve::collectCurves( document.getParsed(), document.getParsed().getRootIndex(), listCurve );
        for ( const CatalogCurve& curve : listCurve )
        {
            if ( curve._channel == "_sizeOverLife" )
                return curve;
        }
        return CatalogCurve{};
    };
    CatalogCurve written = findSize();
    SW_REQUIRE_EQUAL( size_t{ 4 }, written._listKey.size() ); // 읽지 못한 키(oops)도 남는다
    const FloatCurve readBack = CatalogCurve::makeFloatCurve( written );
    SW_REQUIRE_EQUAL( size_t{ 3 }, readBack._listKey.size() );
    SW_EXPECT_NEAR( 0.5f, readBack._listKey[0]._time, 1e-5f );
    SW_EXPECT_NEAR( 2.0f, readBack._listKey[0]._value, 1e-5f );
    SW_EXPECT_NEAR( 4.0f, readBack._listKey[2]._time, 1e-5f );
    SW_EXPECT_TRUE( readBack._listKey[2]._interpolation == CurveInterpolation::Constant );
    SW_EXPECT_FALSE( CatalogCurve::applyEditedCurve( document, size, readBack ) ); // 같은 곡선 — 바뀌지 않는다

    FloatCurve shorter;
    (void)shorter.addKey( 1.0f, 7.0f, CurveInterpolation::Linear );
    SW_REQUIRE_TRUE( CatalogCurve::applyEditedCurve( document, size, shorter ) );
    written = findSize();
    SW_EXPECT_EQUAL( size_t{ 2 }, written._listKey.size() ); // 읽은 키 하나 + 읽지 못한 키
    SW_EXPECT_NEAR( 7.0f, CatalogCurve::makeFloatCurve( written )._listKey[0]._value, 1e-5f );

    documentStack.undo();
    SW_EXPECT_EQUAL( size_t{ 4 }, findSize()._listKey.size() );
    SW_EXPECT_FALSE( CatalogCurve::applyEditedCurve( document, Util::findElement( document.getParsed(), "VFXEmitterDef" ).value(), shorter ) ); // 곡선이 아니다
    SW_EXPECT_FALSE( document.getError().empty() );
}

// 적은 보간은 모든 열거자가 그대로 읽힌다. 읽기가 `Constant` · `Linear` 만 알면 `Cubic` · `Eased` 를 적은 키가 기본 보간으로 읽힌다.
SW_TEST_CASE( CatalogCurveModelTest, EveryInterpolationRoundTrips )
{
    CommandStack    documentStack{ kTestLimit };
    CatalogDocument document{ documentStack };
    SW_REQUIRE_TRUE( document.load( Util::kCurves ) );
    const int32 size = Util::findElement( document.getParsed(), "_sizeOverLife" ).value();

    FloatCurve edited;
    (void)edited.addKey( 0.0f, 1.0f, CurveInterpolation::Eased );
    (void)edited.addKey( 1.0f, 2.0f, CurveInterpolation::Linear );
    (void)edited.addKey( 2.0f, 3.0f, CurveInterpolation::Constant );
    SW_REQUIRE_TRUE( CatalogCurve::applyEditedCurve( document, size, edited ) );

    vector<CatalogCurve> listCurve;
    CatalogCurve::collectCurves( document.getParsed(), document.getParsed().getRootIndex(), listCurve );
    const CatalogCurve* pSize = nullptr;
    for ( const CatalogCurve& curve : listCurve )
    {
        if ( curve._channel == "_sizeOverLife" )
            pSize = &curve;
    }
    SW_REQUIRE_NOT_NULL( pSize );
    const FloatCurve readBack = CatalogCurve::makeFloatCurve( *pSize );
    SW_REQUIRE_EQUAL( size_t{ 3 }, readBack._listKey.size() );
    SW_EXPECT_TRUE( readBack._listKey[0]._interpolation == CurveInterpolation::Eased );
    SW_EXPECT_TRUE( readBack._listKey[1]._interpolation == CurveInterpolation::Linear );
    SW_EXPECT_TRUE( readBack._listKey[2]._interpolation == CurveInterpolation::Constant );
}

// 앞 곡선에 키를 더하면 뒤 곡선의 원소 번호가 밀린다. 창이 고른 곡선은 경로로 다시 찾아야 같은 곡선이다(번호로 들면 그래프가 다른 원소를 고쳤다).
SW_TEST_CASE( CatalogCurveModelTest, PickedCurveIsFoundByLabelAfterKeysShift )
{
    CommandStack    documentStack{ kTestLimit };
    CatalogDocument document{ documentStack };
    SW_REQUIRE_TRUE( document.load( Util::kCurves ) );
    vector<CatalogCurve> listCurve;
    CatalogCurve::collectCurves( document.getParsed(), document.getParsed().getRootIndex(), listCurve );
    SW_REQUIRE_TRUE( listCurve.size() >= 2 );
    const string label        = listCurve[1]._label;
    const string channel      = listCurve[1]._channel;
    const int32  elementIndex = listCurve[1]._elementIndex;
    const size_t keyCount     = listCurve[1]._listKey.size();

    SW_REQUIRE_TRUE( CatalogCurve::addKey( document, listCurve[0]._elementIndex ) ); // 앞 곡선에 키 하나
    CatalogCurve::collectCurves( document.getParsed(), document.getParsed().getRootIndex(), listCurve );
    const CatalogCurve* pPicked = CatalogCurve::findByLabel( listCurve, label );
    SW_REQUIRE_NOT_NULL( pPicked );
    SW_EXPECT_TRUE( pPicked->_channel == channel );
    SW_EXPECT_EQUAL( keyCount, pPicked->_listKey.size() );
    SW_EXPECT_TRUE( pPicked->_elementIndex != elementIndex ); // 번호는 밀렸다
    SW_EXPECT_NULL( CatalogCurve::findByLabel( listCurve, "no/such/curve" ) );
}

// `_name` 없는 같은 이름 형제는 경로에 차례가 붙는다. 경로가 같으면 둘째 곡선을 고르고도 첫째를 다시 찾아 고쳤다.
SW_TEST_CASE( CatalogCurveModelTest, UnnamedSiblingsGetDistinctLabels )
{
    CatalogXMLText parsed;
    SW_REQUIRE_TRUE( parsed.parse( "<Unreflected><_listPart>"
                                   "<Part><_scale><_listKey><FloatCurveKey _time=\"0\" _value=\"1\"/></_listKey></_scale></Part>"
                                   "<Part><_scale><_listKey><FloatCurveKey _time=\"0\" _value=\"2\"/></_listKey></_scale></Part>"
                                   "<Part _name=\"Tip\"><_scale><_listKey><FloatCurveKey _time=\"0\" _value=\"3\"/></_listKey></_scale></Part>"
                                   "</_listPart></Unreflected>" )
                         .has_value() );
    vector<CatalogCurve> listCurve;
    CatalogCurve::collectCurves( parsed, parsed.getRootIndex(), listCurve );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listCurve.size() );
    SW_EXPECT_TRUE( listCurve[0]._label == "_listPart/Part[0]/_scale" );
    SW_EXPECT_TRUE( listCurve[1]._label == "_listPart/Part[1]/_scale" );
    SW_EXPECT_TRUE( listCurve[2]._label == "_listPart/Part(Tip)/_scale" ); // 이름이 있으면 겹치지 않아 차례가 없다
    const CatalogCurve* pSecond = CatalogCurve::findByLabel( listCurve, listCurve[1]._label );
    SW_REQUIRE_NOT_NULL( pSecond );
    SW_EXPECT_EQUAL( listCurve[1]._elementIndex, pSecond->_elementIndex );
}

// 빈 채널에 키를 더하면 `_listKey` 와 키 두 원소가 생기지만 되돌리기는 한 번이다 — 빈 목록이 남지 않는다.
SW_TEST_CASE( CatalogCurveModelTest, AddKeyIsOneUndoStep )
{
    CommandStack    documentStack{ kTestLimit };
    CatalogDocument document{ documentStack };
    SW_REQUIRE_TRUE( document.load( Util::kCurves ) );
    SW_REQUIRE_TRUE( CatalogCurve::addKey( document, Util::findElement( document.getParsed(), "_green" ).value() ) );
    documentStack.undo();
    SW_EXPECT_FALSE( document.isUnsaved() );
    SW_EXPECT_FALSE( documentStack.canUndo() );
}

SW_TEST_CASE( CatalogCurveModelTest, GradientSamplesNeedEveryChannelAndAreClamped )
{
    CommandStack    documentStack{ kTestLimit };
    CatalogDocument document{ documentStack };
    SW_REQUIRE_TRUE( document.load( Util::kCurves ) );
    vector<CatalogCurve>    listCurve;
    vector<CatalogGradient> listGradient;
    vector<float4>          listColor;
    CatalogCurve::collectCurves( document.getParsed(), document.getParsed().getRootIndex(), listCurve );
    CatalogCurve::collectGradients( listCurve, listGradient );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listGradient.size() );
    SW_EXPECT_FALSE( CatalogCurve::trySampleGradient( listCurve, listGradient[0], 3, listColor ) ); // 키 없는 채널이 있다

    for ( const utf8* pChannel : { "_green", "_blue", "_alpha" } )
    {
        SW_REQUIRE_TRUE( CatalogCurve::addKey( document, Util::findElement( document.getParsed(), pChannel ).value() ) );
    }
    CatalogCurve::collectCurves( document.getParsed(), document.getParsed().getRootIndex(), listCurve );
    SW_REQUIRE_TRUE( document.setCell( listCurve[static_cast<size_t>( listGradient[0]._red )]._listKey[0]._elementIndex, "_value", "5" ) );
    CatalogCurve::collectCurves( document.getParsed(), document.getParsed().getRootIndex(), listCurve );
    CatalogCurve::collectGradients( listCurve, listGradient );
    SW_REQUIRE_TRUE( CatalogCurve::trySampleGradient( listCurve, listGradient[0], 3, listColor ) );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listColor.size() );
    SW_EXPECT_NEAR( 1.0f, listColor[0]._x, 1e-5f ); // 5 는 1 로 자른다
    SW_EXPECT_NEAR( 1.0f, listColor[2]._w, 1e-5f );
}

// ---------------------------------------------------------------------- 표에서 고른 편집

SW_TEST_CASE( CatalogTableEditModelTest, DescribesWhatChangedOrWhyItWasRefused )
{
    CommandStack    documentStack{ kTestLimit };
    CatalogDocument document{ documentStack };
    SW_REQUIRE_TRUE( document.load( Util::kItems ) );
    const int32 row = document.getGroups()[0]._listRow[0];

    const expected<string, string> none = CatalogTableEditModel{}.apply( document );
    SW_REQUIRE_FALSE( none.has_value() );
    SW_EXPECT_TRUE( none.error().empty() );

    const auto expectDescription = [&document]( const CatalogTableEditModel& edit, const utf8* pDescription )
    {
        const expected<string, string> applied = edit.apply( document );
        SW_EXPECT_TRUE( applied.has_value() && *applied == pDescription );
    };
    expectDescription( CatalogTableEditModel{ CatalogTableEditModel::Type::SetCell, row, "cost", "7" }, "Edited Item.cost" );
    expectDescription( CatalogTableEditModel{ CatalogTableEditModel::Type::UnsetCell, row, "cost", "" }, "Unset Item.cost" );
    expectDescription( CatalogTableEditModel{ CatalogTableEditModel::Type::AddRow, sw::nullopt, "", "Item" }, "Added row to Item" );
    expectDescription( CatalogTableEditModel{ CatalogTableEditModel::Type::DuplicateRow, row, "", "" }, "Duplicated row in Item" );
    expectDescription( CatalogTableEditModel{ CatalogTableEditModel::Type::RemoveRow, row, "", "" }, "Removed row from Item" );

    const expected<string, string> refused = CatalogTableEditModel{ CatalogTableEditModel::Type::UnsetCell, document.getGroups()[0]._listRow[0], "nope", "" }.apply( document );
    SW_REQUIRE_FALSE( refused.has_value() );
    SW_EXPECT_TRUE( refused.error() == "the element has no such attribute: nope" ); // 거절의 이유가 대상(속성 이름)과 함께 나온다(`문장: 대상`)
}

// ---------------------------------------------------------------------- 파일 목록

SW_TEST_CASE( CatalogFileListTest, SortsByTypeThenIDAndFiltersIntoGroups )
{
    CatalogFileList list;
    list.setRows( {
        CatalogFileList::Row{"game/z.items.xml", "Items"},
        CatalogFileList::Row{  "game/a.vfx.xml",   "VFX"},
        CatalogFileList::Row{"game/a.items.xml", "Items"}
    } );
    SW_REQUIRE_EQUAL( size_t{ 3 }, list.getRows().size() );
    SW_EXPECT_TRUE( list.getRows()[0]._assetID == "game/a.items.xml" );
    SW_EXPECT_TRUE( list.getRows()[2]._typeLabel == "VFX" );

    const vector<CatalogFileList::Group>& listAll = list.updateGroups( "" );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listAll.size() );
    SW_EXPECT_EQUAL( size_t{ 2 }, listAll[0]._listRow.size() );

    const vector<CatalogFileList::Group>& listItem = list.updateGroups( "Z.ITEMS" ); // 거르면 머리의 수도 맞는 파일 수다
    SW_REQUIRE_EQUAL( size_t{ 1 }, listItem.size() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listItem[0]._listRow.size() );
    SW_EXPECT_EQUAL( 1u, listItem[0]._listRow[0] );

    SW_EXPECT_EQUAL( size_t{ 1 }, list.updateGroups( "vfx" ).size() ); // 종류 이름으로도 찾는다
    SW_EXPECT_TRUE( list.updateGroups( "nothing" ).empty() );          // 빈 머리를 남기지 않는다
}

// 창은 그릴 때마다 묶음을 묻는다. 거르개와 목록이 그대로면 다시 모으지 않고, 목록이 바뀌면 같은 거르개로도 다시 모은다.
SW_TEST_CASE( CatalogFileListTest, GroupsAreRebuiltOnlyWhenTheFilterOrRowsChange )
{
    CatalogFileList list;
    list.setRows( {
        CatalogFileList::Row{ "game/a.items.xml", "Items" }
    } );
    SW_REQUIRE_EQUAL( size_t{ 1 }, list.updateGroups( "items" ).size() );
    const uint32 builtCount = CatalogFileListTestAccess::getGroupRebuildCount( list );
    SW_REQUIRE_EQUAL( size_t{ 1 }, list.updateGroups( "items" ).size() );
    SW_EXPECT_EQUAL( builtCount, CatalogFileListTestAccess::getGroupRebuildCount( list ) ); // 같은 프레임 꼴의 물음은 모으지 않는다

    list.setRows( {
        CatalogFileList::Row{"game/a.items.xml", "Items"},
        CatalogFileList::Row{  "game/b.vfx.xml",   "VFX"}
    } );
    SW_EXPECT_EQUAL( size_t{ 2 }, list.updateGroups( "" ).size() );
    SW_EXPECT_EQUAL( builtCount + 1, CatalogFileListTestAccess::getGroupRebuildCount( list ) );

    list.setRows( {
        CatalogFileList::Row{ "game/b.vfx.xml", "VFX" }
    } );
    SW_EXPECT_TRUE( list.updateGroups( "" ).front()._typeLabel == "VFX" ); // 거르개가 같아도 새 목록으로 모은다
}

// 목록은 워커가 모은다. 넘겨받기(`update`) 전에는 준비가 아니고, 받은 줄은 종류가 하나인 카탈로그 파일이다.
SW_TEST_CASE( CatalogFileListTest, ScanCollectsTheCatalogFilesOnAWorker )
{
    CatalogFileList list;
    list.requestScan();
    SW_EXPECT_FALSE( list.isReady() );
    SW_REQUIRE_TRUE( test::TestRunner::waitUntil( [&list]()
    {
        list.update();
        return list.isReady();
    } ) );

    bool bHasAudioLibrary{ false };
    for ( const CatalogFileList::Row& row : list.getRows() )
    {
        if ( row._typeLabel == "AudioEventLibrary" )
            bHasAudioLibrary = true;
    }
    SW_EXPECT_TRUE( bHasAudioLibrary );
}

// ---------------------------------------------------------------------- 열린 파일

// 방금 연 파일은 되쓸 "이전 글" 이 없다. 저장한 뒤에야 저장 직전 글로 돌아갈 수 있고, 고치던 글은 Undo 로 돌아온다.
SW_TEST_CASE( CatalogFileSessionTest, RestoreBringsBackTheTextBeforeTheSaveAndKeepsEdits )
{
    CommandStack       sessionStack{ kTestLimit };
    CatalogFileSession session{ sessionStack };
    session.open( "Items", "<r x=\"1\"/>" );
    SW_EXPECT_FALSE( session.canRestorePrevious() );

    SW_REQUIRE_TRUE( session.editDocument().setCell( 0, "x", "2" ) );
    CatalogFileSessionTestAccess::onSaved( session, "<r x=\"1\"/>" );
    SW_EXPECT_FALSE( session.getDocument().isUnsaved() );
    SW_REQUIRE_TRUE( session.canRestorePrevious() );
    SW_EXPECT_TRUE( session.getPreviousText() == "<r x=\"1\"/>" );

    SW_REQUIRE_TRUE( session.editDocument().setCell( 0, "x", "3" ) ); // 아직 저장하지 않은 편집
    session.onRestored();
    SW_EXPECT_TRUE( session.getDocument().getText() == "<r x=\"1\"/>" );
    SW_EXPECT_FALSE( session.getDocument().isUnsaved() );
    SW_EXPECT_FALSE( session.canRestorePrevious() );
    sessionStack.undo();
    SW_EXPECT_TRUE( session.getDocument().getText() == "<r x=\"3\"/>" ); // 잃지 않았다
}

// 밖에서 바뀐 파일을 알고 덮어도(거절과 알림은 `AssetWriter`) 밖의 글이 "이전 파일" 로 남는다.
SW_TEST_CASE( CatalogFileSessionTest, ASaveOverAnOutsideChangeKeepsThatText )
{
    CommandStack       sessionStack{ kTestLimit };
    CatalogFileSession session{ sessionStack };
    session.open( "Items", "<r/>" );
    SW_REQUIRE_TRUE( session.editDocument().setCell( 0, "x", "1" ) );
    CatalogFileSessionTestAccess::onSaved( session, "<outside again/>" );
    SW_EXPECT_TRUE( session.canRestorePrevious() );
    SW_EXPECT_TRUE( session.getPreviousText() == "<outside again/>" );
}

SW_TEST_CASE( CatalogFileSessionTest, ValidationNeedsALoadWithoutWarningsAndSaysWhatItSaw )
{
    CommandStack       sessionStack{ kTestLimit };
    CatalogFileSession session{ sessionStack };
    session.open( "Items", "<r/>" );
    SW_EXPECT_TRUE( session.getValidationState() == CatalogFileSession::ValidationState::None );

    session.onValidated( true, {} );
    SW_EXPECT_TRUE( session.getValidationState() == CatalogFileSession::ValidationState::Passed );
    SW_EXPECT_TRUE( session.getStatus().empty() );

    session.onValidated( true, { string( "unknown key" ) } );
    SW_EXPECT_TRUE( session.getValidationState() == CatalogFileSession::ValidationState::Failed );
    SW_EXPECT_EQUAL( size_t{ 1 }, session.getWarnings().size() );

    session.onValidated( false, {} );
    SW_EXPECT_TRUE( session.getValidationState() == CatalogFileSession::ValidationState::Failed );

    SW_REQUIRE_TRUE( session.editDocument().setCell( 0, "x", "1" ) );
    session.onValidated( true, {} );
    SW_EXPECT_TRUE( session.getStatus().find( "unsaved" ) != string::npos ); // 고치던 글은 검증에 들지 않았다

    session.open( "Items", "<r/>" ); // 다른 파일을 열면 앞 결과가 남지 않는다
    SW_EXPECT_TRUE( session.getValidationState() == CatalogFileSession::ValidationState::None );
    SW_EXPECT_TRUE( session.getWarnings().empty() );
}

/** @brief [CatalogDocumentTest] 항목 상속 - 물려받은 값이 보이고(같은 파일 · 다른 파일), 표의 열이 되며, 원문은 적은 칸만 든다 */
SW_TEST_CASE( CatalogDocumentTest, ShowsInheritedValues )
{
    using Util = CatalogInheritanceTestUtil;
    test::MapDataInheritanceSource source;
    CatalogInheritanceTestUtil::addFarCatalog( source );
    CommandStack    documentStack{ kTestLimit };
    CatalogDocument document{ documentStack };
    document.setInheritanceSource( &source );
    SW_REQUIRE_TRUE( document.load( Util::kItems ) );
    SW_EXPECT_TRUE( document.getInheritanceError().empty() );

    const int32 b = Util::findRow( document, "b" ).value();
    SW_EXPECT_TRUE( document.findCellValue( b, "category" ) == nullptr );
    SW_REQUIRE_TRUE( document.findInheritedValue( b, "category" ) != nullptr );
    SW_EXPECT_EQUAL( string( "Armor" ), string( document.findInheritedValue( b, "category" ) ) );

    const int32 c = Util::findRow( document, "c" ).value();
    SW_REQUIRE_TRUE( document.findInheritedValue( c, "slot" ) != nullptr );
    SW_EXPECT_EQUAL( string( "Head" ), string( document.findInheritedValue( c, "slot" ) ) );
    SW_REQUIRE_EQUAL( document.getGroups().size(), static_cast<size_t>( 1 ) );
    SW_EXPECT_TRUE( VectorUtil::contains( document.getGroups()[0]._listColumn, string( "slot" ) ) ); // 다른 파일의 칸도 열이 된다

    SW_EXPECT_TRUE( document.findInheritedValue( Util::findRow( document, "a" ).value(), "category" ) == nullptr ); // 부모가 없다
}

/** @brief [CatalogDocumentTest] 틀 항목(`_abstract`)도 표의 행이고 자식에 물려받은 값이 보인다 - 같은 파일 · 다른 파일의 틀 모두. 틀 표시는 물려받은 칸이 아니다 */
SW_TEST_CASE( CatalogDocumentTest, ShowsValuesInheritedFromAbstractEntries )
{
    using Util = CatalogInheritanceTestUtil;
    test::MapDataInheritanceSource source;
    source.add( "common/definitions/catalogs/common.items.xml", R"(<ItemCatalog><Item id="far" _abstract="true" slot="Head" /></ItemCatalog>)" );
    CommandStack    documentStack{ kTestLimit };
    CatalogDocument document{ documentStack };
    document.setInheritanceSource( &source );
    SW_REQUIRE_TRUE( document.load( R"(<ItemCatalog>
	<Item id="t" _abstract="true" category="Armor"/>
	<Item id="b" _base="t" name="B"/>
	<Item id="c" _base="common/definitions/catalogs/common.items.xml#far"/>
</ItemCatalog>)" ) );
    SW_EXPECT_TRUE( document.getInheritanceError().empty() );
    SW_EXPECT_TRUE( Util::findRow( document, "t" ).has_value() );
    const int32 b = Util::findRow( document, "b" ).value();
    SW_REQUIRE_TRUE( document.findInheritedValue( b, "category" ) != nullptr );
    SW_EXPECT_EQUAL( string( "Armor" ), string( document.findInheritedValue( b, "category" ) ) );
    SW_EXPECT_TRUE( document.findInheritedValue( b, "_abstract" ) == nullptr );
    const int32 c = Util::findRow( document, "c" ).value();
    SW_REQUIRE_TRUE( document.findInheritedValue( c, "slot" ) != nullptr );
    SW_EXPECT_EQUAL( string( "Head" ), string( document.findInheritedValue( c, "slot" ) ) );
}

/** @brief [CatalogDocumentTest] 항목 상속의 왕복 저장 - 다른 값은 적고, 부모와 같은 값을 적으면 칸을 지우며, 부모를 고치면 적지 않은 칸이 따라간다 */
SW_TEST_CASE( CatalogDocumentTest, SavesOnlyDifferences )
{
    using Util = CatalogInheritanceTestUtil;
    test::MapDataInheritanceSource source;
    CatalogInheritanceTestUtil::addFarCatalog( source );
    CommandStack    documentStack{ kTestLimit };
    CatalogDocument document{ documentStack };
    document.setInheritanceSource( &source );
    SW_REQUIRE_TRUE( document.load( Util::kItems ) );

    SW_REQUIRE_TRUE( document.setCell( Util::findRow( document, "b" ).value(), "category", "Weapon" ) );
    SW_REQUIRE_TRUE( document.findCellValue( Util::findRow( document, "b" ).value(), "category" ) != nullptr );
    SW_REQUIRE_TRUE( document.setCell( Util::findRow( document, "b" ).value(), "category", "Armor" ) );
    SW_EXPECT_TRUE( document.findCellValue( Util::findRow( document, "b" ).value(), "category" ) == nullptr );
    SW_EXPECT_EQUAL( string( Util::kItems ), document.getText() ); // 부모와 같아지면 원문이 처음과 같다

    // 이미 없는 칸에 부모 값을 적으면 아무것도 바뀌지 않는다.
    SW_REQUIRE_TRUE( document.setCell( Util::findRow( document, "b" ).value(), "category", "Armor" ) );
    SW_EXPECT_EQUAL( string( Util::kItems ), document.getText() );

    // 부모를 고치면 적지 않은 칸이 따라간다.
    SW_REQUIRE_TRUE( document.setCell( Util::findRow( document, "a" ).value(), "category", "Cloth" ) );
    SW_EXPECT_EQUAL( string( "Cloth" ), string( document.findInheritedValue( Util::findRow( document, "b" ).value(), "category" ) ) );

    // 저장본을 다시 열어도 같다.
    const string    saved = document.getText();
    CommandStack    reopenedStack{ kTestLimit };
    CatalogDocument reopened{ reopenedStack };
    reopened.setInheritanceSource( &source );
    SW_REQUIRE_TRUE( reopened.load( saved ) );
    SW_EXPECT_EQUAL( string( "Cloth" ), string( reopened.findInheritedValue( Util::findRow( reopened, "b" ).value(), "category" ) ) );
}

/** @brief [CatalogDocumentTest] 변형 만들기 - 이 행을 `_base` 로 가리키고 id 만 적은 행이 생기며, 값은 물려받는다. 규칙에 없는 문서에는 만들 수 없다 */
SW_TEST_CASE( CatalogDocumentTest, CreatesVariantRows )
{
    using Util = CatalogInheritanceTestUtil;
    test::MapDataInheritanceSource source;
    CatalogInheritanceTestUtil::addFarCatalog( source );
    CommandStack    documentStack{ kTestLimit };
    CatalogDocument document{ documentStack };
    document.setInheritanceSource( &source );
    SW_REQUIRE_TRUE( document.load( Util::kItems ) );
    SW_REQUIRE_TRUE( document.createVariant( Util::findRow( document, "a" ).value() ) );
    const int32 variant = Util::findRow( document, "a_variant" ).value();
    SW_REQUIRE_TRUE( variant >= 0 );
    SW_EXPECT_EQUAL( string( "a" ), *document.findCellValue( variant, "_base" ) );
    SW_EXPECT_TRUE( document.findCellValue( variant, "name" ) == nullptr );
    SW_EXPECT_EQUAL( string( "A" ), string( document.findInheritedValue( variant, "name" ) ) );

    CommandStack    notListedStack{ kTestLimit };
    CatalogDocument notListed{ notListedStack };
    notListed.setInheritanceSource( &source );
    SW_REQUIRE_TRUE( notListed.load( "<Items><Item id=\"a\"/></Items>" ) );
    SW_EXPECT_FALSE( notListed.canCreateVariant( notListed.getParsed().getRowIndices()[0] ) );
}

/** @brief [CatalogDocumentTest] 자식 원소를 규칙대로 펼친다 - 적지 않은 원소도 물려받은 값으로 줄이 서고, 중첩 칸은 자기 표가 되며, 원문은 그대로다 */
SW_TEST_CASE( CatalogDocumentTest, ChildSectionsShowInheritedElements )
{
    using Util = CatalogChildTestUtil;
    test::MapDataInheritanceSource source;
    CatalogInheritanceTestUtil::addFarCatalog( source );
    CommandStack    documentStack{ kTestLimit };
    CatalogDocument document{ documentStack };
    document.setInheritanceSource( &source );
    SW_REQUIRE_TRUE( document.load( Util::kVisuals ) );
    const int32 b = Util::findRow( document, "b" ).value();

    vector<CatalogChildSection> listSection;
    document.collectChildSections( b, listSection );
    const CatalogChildSection* pParts = Util::findSection( listSection, "Part" );
    SW_REQUIRE_TRUE( pParts != nullptr );
    SW_EXPECT_TRUE( pParts->_type == CatalogChildSectionType::List );
    SW_REQUIRE_EQUAL( pParts->_listNode.size(), static_cast<size_t>( 2 ) );
    const CatalogChildNode& shell = pParts->_listNode[0];
    SW_EXPECT_TRUE( shell._bInherited );
    const CatalogChildNode::Cell* pMaterial = Util::findCell( shell, "material" );
    SW_REQUIRE_TRUE( pMaterial != nullptr );
    SW_EXPECT_EQUAL( string( "x" ), pMaterial->_value );
    SW_EXPECT_TRUE( pMaterial->_bInherited );
    SW_EXPECT_FALSE( pMaterial->_bWritten );

    const CatalogChildSection* pVariants = Util::findSection( listSection, "Part Shell / Variant" );
    SW_REQUIRE_TRUE( pVariants != nullptr );
    SW_REQUIRE_EQUAL( pVariants->_listNode.size(), static_cast<size_t>( 1 ) );
    SW_EXPECT_EQUAL( string( "v1" ), pVariants->_listNode[0]._path.back()._key );
    SW_EXPECT_EQUAL( string( Util::kVisuals ), document.getText() );

    // 부모가 없는 행은 모두 적은 칸이다.
    document.collectChildSections( Util::findRow( document, "a" ).value(), listSection );
    pParts = Util::findSection( listSection, "Part" );
    SW_REQUIRE_TRUE( pParts != nullptr );
    SW_EXPECT_FALSE( pParts->_bHasParent );
    SW_EXPECT_TRUE( Util::findCell( pParts->_listNode[0], "material" )->_bWritten );
}

/** @brief [CatalogDocumentTest] 자식 칸의 저장 - 다른 값만 그 원소의 열쇠와 함께 적고, 부모와 같은 값을 적으면 칸과 빈 원소를 지워 원문이 처음과 같다. 한 번이 되돌리기 한 단계다 */
SW_TEST_CASE( CatalogDocumentTest, ChildCellSavesOnlyDifferences )
{
    using Util = CatalogChildTestUtil;
    test::MapDataInheritanceSource source;
    CatalogInheritanceTestUtil::addFarCatalog( source );
    CommandStack    documentStack{ kTestLimit };
    CatalogDocument document{ documentStack };
    document.setInheritanceSource( &source );
    SW_REQUIRE_TRUE( document.load( Util::kVisuals ) );
    const int32 b = Util::findRow( document, "b" ).value();

    SW_REQUIRE_TRUE( document.setChildCell( b, Util::part( "Shell" ), "material", "y" ) );
    SW_EXPECT_TRUE( Util::contains( document, "<Part name=\"Shell\" material=\"y\" />" ) );
    SW_EXPECT_FALSE( Util::contains( document, "mesh=\"m\" material=\"y\"" ) ); // 물려받은 칸은 베끼지 않는다
    SW_EXPECT_TRUE( document.getInheritanceError().empty() );

    vector<CatalogChildSection> listSection;
    document.collectChildSections( b, listSection );
    const CatalogChildNode::Cell* pMaterial = Util::findCell( Util::findSection( listSection, "Part" )->_listNode[0], "material" );
    SW_EXPECT_EQUAL( string( "y" ), pMaterial->_value );
    SW_EXPECT_TRUE( pMaterial->_bWritten );

    documentStack.undo();
    SW_EXPECT_EQUAL( string( Util::kVisuals ), document.getText() );
    documentStack.redo();

    SW_REQUIRE_TRUE( document.setChildCell( b, Util::part( "Shell" ), "material", "x" ) ); // 부모와 같다
    SW_EXPECT_EQUAL( string( Util::kVisuals ), document.getText() );

    // 중첩 칸은 위 원소까지 만든다.
    CatalogChildPath variant = Util::part( "Shell" );
    variant.push_back( CatalogChildStep{ "Variant", "name", "v1", 0 } );
    SW_REQUIRE_TRUE( document.setChildCell( b, variant, "mesh", "z" ) );
    SW_EXPECT_TRUE( Util::contains( document, "<Variant name=\"v1\" mesh=\"z\" />" ) );
    SW_REQUIRE_TRUE( document.setChildCell( b, variant, "mesh", "n" ) );
    SW_EXPECT_EQUAL( string( Util::kVisuals ), document.getText() );

    // 물려받은 원소의 열쇠는 고칠 수 없다.
    SW_EXPECT_FALSE( document.setChildCell( b, Util::part( "Shell" ), "name", "Other" ) );
    SW_EXPECT_EQUAL( string( Util::kVisuals ), document.getText() );
}

/** @brief [CatalogDocumentTest] 목록 원소의 더하기 · 지우기 · 되살리기 - 물려받은 원소는 `_op="Remove"` 로 빼고, 더한 원소는 지우면 원문에서 사라진다 */
SW_TEST_CASE( CatalogDocumentTest, ChildNodesAddAndRemove )
{
    using Util = CatalogChildTestUtil;
    test::MapDataInheritanceSource source;
    CatalogInheritanceTestUtil::addFarCatalog( source );
    CommandStack    documentStack{ kTestLimit };
    CatalogDocument document{ documentStack };
    document.setInheritanceSource( &source );
    SW_REQUIRE_TRUE( document.load( Util::kVisuals ) );
    const int32 b = Util::findRow( document, "b" ).value();

    SW_REQUIRE_TRUE( document.removeChildNode( b, Util::part( "Trim" ) ) );
    SW_EXPECT_TRUE( Util::contains( document, "<Part name=\"Trim\" _op=\"Remove\" />" ) );
    SW_EXPECT_EQUAL( string( "Shell," ), Util::joinKeys( document, b, "Part" ) );
    vector<CatalogChildSection> listSection;
    document.collectChildSections( b, listSection );
    const CatalogChildSection* pParts = Util::findSection( listSection, "Part" );
    SW_REQUIRE_EQUAL( pParts->_listNode.size(), static_cast<size_t>( 2 ) );
    SW_EXPECT_TRUE( pParts->_listNode[1]._bRemoved ); // 되살릴 수 있게 끝에 보인다

    SW_REQUIRE_TRUE( document.restoreChildNode( b, Util::part( "Trim" ) ) );
    SW_EXPECT_EQUAL( string( Util::kVisuals ), document.getText() );

    SW_REQUIRE_TRUE( document.addChildNode( b, {}, "Part", "name" ) );
    SW_EXPECT_EQUAL( string( "Shell,Trim,new," ), Util::joinKeys( document, b, "Part" ) );
    SW_REQUIRE_TRUE( document.addChildNode( b, {}, "Part", "name" ) );
    SW_EXPECT_EQUAL( string( "Shell,Trim,new,new_2," ), Util::joinKeys( document, b, "Part" ) );
    SW_REQUIRE_TRUE( document.setChildCell( b, Util::part( "new_2" ), "name", "Extra" ) ); // 더한 원소의 열쇠는 고칠 수 있다
    SW_REQUIRE_TRUE( document.removeChildNode( b, Util::part( "Extra" ) ) );
    SW_REQUIRE_TRUE( document.removeChildNode( b, Util::part( "new" ) ) );
    SW_EXPECT_FALSE( Util::contains( document, "_op=" ) );
    SW_EXPECT_EQUAL( string( "Shell,Trim," ), Util::joinKeys( document, b, "Part" ) );
}

/** @brief [CatalogDocumentTest] 순서 - 앞 · 뒤로 옮기면 `_before` · `_after` 를 적고, 되돌리면 지운다. 더한 원소를 기준으로 삼아도 펼쳐진다. 끝에서는 바뀌지 않는다 */
SW_TEST_CASE( CatalogDocumentTest, ChildNodesMoveWithBeforeAfter )
{
    using Util = CatalogChildTestUtil;
    test::MapDataInheritanceSource source;
    CatalogInheritanceTestUtil::addFarCatalog( source );
    CommandStack    documentStack{ kTestLimit };
    CatalogDocument document{ documentStack };
    document.setInheritanceSource( &source );
    SW_REQUIRE_TRUE( document.load( Util::kVisuals ) );
    const int32 b = Util::findRow( document, "b" ).value();

    SW_REQUIRE_TRUE( document.moveChildNode( b, Util::part( "Trim" ), StepDirection::Previous ) );
    SW_EXPECT_TRUE( Util::contains( document, "<Part name=\"Trim\" _before=\"Shell\" />" ) );
    SW_EXPECT_EQUAL( string( "Trim,Shell," ), Util::joinKeys( document, b, "Part" ) );

    SW_REQUIRE_TRUE( document.moveChildNode( b, Util::part( "Trim" ), StepDirection::Previous ) ); // 이미 맨 앞이다
    SW_EXPECT_EQUAL( string( "Trim,Shell," ), Util::joinKeys( document, b, "Part" ) );

    SW_REQUIRE_TRUE( document.resetChildOrder( b, Util::part( "Trim" ) ) );
    SW_EXPECT_EQUAL( string( Util::kVisuals ), document.getText() );

    SW_REQUIRE_TRUE( document.addChildNode( b, {}, "Part", "name" ) );
    SW_REQUIRE_TRUE( document.moveChildNode( b, Util::part( "Trim" ), StepDirection::Next ) ); // 뒤에 적은 원소가 기준이다
    SW_EXPECT_TRUE( document.getInheritanceError().empty() );
    SW_EXPECT_EQUAL( string( "Shell,new,Trim," ), Util::joinKeys( document, b, "Part" ) );
}

/** @brief [CatalogDocumentTest] 규칙에 없는 칸 - 물려받거나, 덮어써 고치거나, 비운다. 부모와 같아지면 적은 것을 지운다 */
SW_TEST_CASE( CatalogDocumentTest, ChildGroupWithoutRuleReplacesWhole )
{
    using Util = CatalogChildTestUtil;
    test::MapDataInheritanceSource source;
    CatalogInheritanceTestUtil::addFarCatalog( source );
    CommandStack    documentStack{ kTestLimit };
    CatalogDocument document{ documentStack };
    document.setInheritanceSource( &source );
    SW_REQUIRE_TRUE( document.load( Util::kItems ) );
    const int32 b = Util::findRow( document, "b" ).value();

    vector<CatalogChildSection> listSection;
    document.collectChildSections( b, listSection );
    const CatalogChildSection* pRequires = Util::findSection( listSection, "Requires" );
    SW_REQUIRE_TRUE( pRequires != nullptr );
    SW_EXPECT_TRUE( pRequires->_type == CatalogChildSectionType::Whole );
    SW_EXPECT_FALSE( pRequires->_bOverridden );
    SW_REQUIRE_EQUAL( pRequires->_listNode.size(), static_cast<size_t>( 2 ) );

    const CatalogChildPath second{
        CatalogChildStep{ "Requires", "", "", 1 }
    };
    SW_EXPECT_FALSE( document.setChildCell( b, second, "tag", "z" ) ); // 덮어쓰기 전에는 고칠 수 없다

    SW_REQUIRE_TRUE( document.overrideChildGroup( b, {}, "Requires" ) );
    SW_REQUIRE_TRUE( document.setChildCell( b, second, "tag", "z" ) );
    document.collectChildSections( b, listSection );
    pRequires = Util::findSection( listSection, "Requires" );
    SW_EXPECT_TRUE( pRequires->_bOverridden );
    SW_EXPECT_EQUAL( string( "z" ), Util::findCell( pRequires->_listNode[1], "tag" )->_value );
    SW_REQUIRE_TRUE( document.setChildCell( b, second, "tag", "y" ) ); // 부모와 같아졌다
    SW_EXPECT_EQUAL( string( Util::kItems ), document.getText() );

    SW_REQUIRE_TRUE( document.clearChildGroup( b, {}, "Requires" ) );
    SW_EXPECT_TRUE( Util::contains( document, "<Requires _op=\"Clear\" />" ) );
    document.collectChildSections( b, listSection );
    pRequires = Util::findSection( listSection, "Requires" );
    SW_EXPECT_TRUE( pRequires->_bCleared );
    SW_EXPECT_TRUE( pRequires->_listNode.empty() );
    SW_REQUIRE_TRUE( document.inheritChildGroup( b, {}, "Requires" ) );
    SW_EXPECT_EQUAL( string( Util::kItems ), document.getText() );

    // 구조체 칸도 부모와 같으면 빈 원소를 남기지 않는다.
    const CatalogChildPath stats{
        CatalogChildStep{ "Stats", "", "", 0 }
    };
    SW_REQUIRE_TRUE( document.setChildCell( b, stats, "armor", "5" ) );
    SW_EXPECT_TRUE( Util::contains( document, "<Stats armor=\"5\" />" ) );
    SW_REQUIRE_TRUE( document.setChildCell( b, stats, "armor", "3" ) );
    SW_EXPECT_EQUAL( string( Util::kItems ), document.getText() );
}

/** @brief [CatalogDocumentTest] 상속값으로(휠클릭 — EditorUI R10) - `_base` 행이 적은 칸만 되돌릴 수 있고, 되돌리면 부모 값이 보이며 Undo 한 번에 적은 값이 돌아온다 */
SW_TEST_CASE( CatalogDocumentTest, RevertsWrittenCellToInheritedValue )
{
    using Util = CatalogInheritanceTestUtil;
    test::MapDataInheritanceSource source;
    CatalogInheritanceTestUtil::addFarCatalog( source );
    CommandStack    documentStack{ kTestLimit };
    CatalogDocument document{ documentStack };
    document.setInheritanceSource( &source );
    SW_REQUIRE_TRUE( document.load( Util::kItems ) );
    const int32 a = Util::findRow( document, "a" ).value();
    const int32 b = Util::findRow( document, "b" ).value();

    // 조건: `_base` 행(b)이 적은 칸(name)만 — 부모 없는 행(a), 적지 않은 칸(category), 항목 자신의 칸(열쇠 id · `_base`)은 아니다.
    SW_EXPECT_TRUE( document.canRevertToInherited( b, "name" ) );
    SW_EXPECT_FALSE( document.canRevertToInherited( a, "name" ) );
    SW_EXPECT_FALSE( document.canRevertToInherited( b, "category" ) );
    SW_EXPECT_FALSE( document.canRevertToInherited( b, "id" ) );
    SW_EXPECT_FALSE( document.canRevertToInherited( b, "_base" ) );
    SW_EXPECT_FALSE( document.canRevertToInherited( 999, "name" ) );

    // 되돌리기는 행 메뉴의 Unset 과 같은 편집 하나 — 부모 값이 보인다.
    SW_REQUIRE_TRUE( ( CatalogTableEditModel{ CatalogTableEditModel::Type::UnsetCell, b, "name", "" }.apply( document ).has_value() ) );
    SW_EXPECT_TRUE( document.findCellValue( b, "name" ) == nullptr );
    SW_REQUIRE_TRUE( document.findInheritedValue( b, "name" ) != nullptr );
    SW_EXPECT_EQUAL( string( "A" ), string( document.findInheritedValue( b, "name" ) ) );
    SW_EXPECT_FALSE( document.canRevertToInherited( b, "name" ) ); // 이미 물려받는 칸은 되돌릴 것이 없다

    documentStack.undo();
    SW_REQUIRE_TRUE( document.findCellValue( b, "name" ) != nullptr );
    SW_EXPECT_EQUAL( string( "B" ), *document.findCellValue( b, "name" ) );
}

/**
 * @brief [CatalogXMLTextTest] 속성 값 이스케이프(`XMLWriter::appendEscaped`)를 `CatalogXMLText::unescapeAttributeValue` 가 원래 값으로 되돌린다 — 쓰기 규칙은 하나, 원문 읽기는 그 짝이다
 */
SW_TEST_CASE( CatalogXMLTextTest, AttributeEscapeRoundTripsThroughUnescape )
{
    const string value = "a&b<c>d\"e'f\tg\nh\ri \xEA\xB0\x80";
    string       escaped;
    XMLWriter::appendEscaped( escaped, value, true );
    SW_EXPECT_EQUAL( string( "a&amp;b&lt;c&gt;d&quot;e'f&#9;g&#10;h&#13;i \xEA\xB0\x80" ), escaped );
    SW_EXPECT_EQUAL( value, CatalogXMLText::unescapeAttributeValue( escaped ) );
}

SW_TEST_FILE_END()
