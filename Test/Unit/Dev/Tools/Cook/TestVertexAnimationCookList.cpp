// VAT 쿠킹 목록(`*.vertexanimation.xml`)의 칸 읽기: 클립 목록이 `<clips><item>` 자식으로 왕복하고, 빈 목록 · 모르는 자식은 거절한다.
#include "pch.h"

#include "Dev/Tools/Cook/VertexAnimationCookList.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/ReflectionValidation.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestVertexAnimationCookList )

using namespace sw;

namespace
{
    /** @brief 가리키는 파일은 보지 않고 칸만 읽습니다(파일이 있는지는 `VertexAnimationCookList::loadFromDetachedText` 가 본다). */
    bool readList( string_view clipsXML, VertexAnimationCookList& outList )
    {
        string text = R"(<VertexAnimationCookList mesh="game/probe/models/a.mesh" skeleton="game/probe/models/a.skeleton.xml" animation_set="game/probe/models/a.animset.xml">)";
        text += clipsXML;
        text += "</VertexAnimationCookList>";
        XMLDocument document;
        SW_EXPECT_TRUE( document.parse( text ) );
        ValidationContext context( "probe" );
        auto [list, bRead] = XMLFields::readProperties<VertexAnimationCookList>( document.getRoot(), context );
        outList            = std::move( list );
        return bRead;
    }
} // namespace

/** @brief [VertexAnimationCookListTest] 읽은 목록을 쓰고 다시 읽으면 경로와 클립 순서가 같다 */
SW_TEST_CASE( VertexAnimationCookListTest, ClipsRoundTrip )
{
    VertexAnimationCookList list;
    SW_REQUIRE_TRUE( readList( "<clips><item>Walk</item><item>Run</item></clips>", list ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, list._listClip.size() );
    SW_EXPECT_TRUE( list._listClip[0] == hashed_string( "Walk" ) );
    SW_EXPECT_TRUE( list._listClip[1] == hashed_string( "Run" ) );

    XMLDocument   written;
    const XMLNode root = written.appendRoot( "VertexAnimationCookList" );
    XMLFields::writeProperties( root, list );
    ValidationContext context( "round trip" );
    const auto [reread, bReread] = XMLFields::readProperties<VertexAnimationCookList>( root, context );
    SW_REQUIRE_TRUE_MSG( bReread, written.saveToString().c_str() );
    SW_EXPECT_TRUE( reread._listClip == list._listClip );
    SW_EXPECT_EQUAL( string( list._meshPath.c_str() ), string( reread._meshPath.c_str() ) );
    SW_EXPECT_EQUAL( string( list._skeletonPath.c_str() ), string( reread._skeletonPath.c_str() ) );
    SW_EXPECT_EQUAL( string( list._animationSetPath.c_str() ), string( reread._animationSetPath.c_str() ) );
}

/** @brief [VertexAnimationCookListTest] 클립이 없는 목록 · 빈 목록 · `<item>` 이 아닌 자식 · 모르는 자식은 읽기 오류다(쿠킹이 조용히 덜 굽지 않는다) */
SW_TEST_CASE( VertexAnimationCookListTest, BrokenClipListsAreErrors )
{
    VertexAnimationCookList list;
    SW_EXPECT_FALSE( readList( "", list ) );
    SW_EXPECT_FALSE( readList( "<clips/>", list ) );
    SW_EXPECT_FALSE( readList( "<clips><clip>Walk</clip></clips>", list ) );
    SW_EXPECT_FALSE( readList( "<clips><item>Walk</item></clips><clip>Run</clip>", list ) );
}

SW_TEST_FILE_END()
