// EditorSearchQueryTest — 통합 런타임 탐색의 칸 필터: `type:` · `tag:` · `is:` 낱말과 나머지 글로 나누기, 칸 필터는 모두 맞아야 하고 칸이 없는 항목은 빠진다(nogpu).
#include "pch.h"

#include "Editor/Base/Commands/Asset/EditorAssetIndexEntry.h"
#include "Editor/Shell/Input/Model/EditorSearchItem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorSearchQuery )

using namespace sw;
using namespace sw::editor;

namespace
{
    EditorSearchItem makeObject( string_view name, std::initializer_list<const utf8*> facets )
    {
        EditorSearchItem item{};
        item._source   = EditorSearchSource::GameObject;
        item._category = "GameObject";
        item._title    = string( name );
        for ( const utf8* pFacet : facets )
        {
            item._facets.emplace_back( pFacet );
        }
        return item;
    }
} // namespace

/** @brief [EditorSearchQueryTest] `칸:값` 낱말은 칸 필터(칸은 소문자), 나머지는 글 — 앞뒤가 빈 `:` 낱말은 글이다 */
SW_TEST_CASE( EditorSearchQueryTest, ParseSplitsFacetsFromText )
{
    const EditorSearchQuery query = EditorSearchQuery::parse( "Type:Mesh goblin is:inactive camp :x y:" );
    SW_EXPECT_EQUAL( string( "goblin camp :x y:" ), query._text );
    SW_REQUIRE_EQUAL( size_t{ 2 }, query._facets.size() );
    SW_EXPECT_EQUAL( string( "type" ), query._facets[0].first );
    SW_EXPECT_EQUAL( string( "Mesh" ), query._facets[0].second );
    SW_EXPECT_EQUAL( string( "is" ), query._facets[1].first );
}

/** @brief [EditorSearchQueryTest] 이름 · 컴포넌트 유형 · 태그 · 상태로 씬 오브젝트를 고르고, 칸이 없는 항목(명령)은 칸 필터가 있으면 빠진다 */
SW_TEST_CASE( EditorSearchQueryTest, FacetsNarrowGameObjects )
{
    vector<EditorSearchItem> items;
    items.push_back( makeObject( "Goblin_01", { "type:SkeletalMeshComponent", "tag:Enemy", "is:active" } ) );
    items.push_back( makeObject( "Goblin_02", { "type:SkeletalMeshComponent", "tag:Enemy", "is:inactive" } ) );
    items.push_back( makeObject( "Crate", { "type:MeshComponent", "is:active" } ) );
    EditorSearchItem command{};
    command._source = EditorSearchSource::Command;
    command._title  = "Goblin spawn command";
    items.push_back( command );

    vector<const EditorSearchItem*> foundList;
    EditorSearchItem::filter( { &items }, "type:mesh", foundList );
    SW_EXPECT_EQUAL( size_t{ 3 }, foundList.size() ); // 메시 둘 + 스켈레탈 메시 — 명령은 칸이 없어 빠진다

    EditorSearchItem::filter( { &items }, "tag:enemy is:inactive", foundList );
    SW_REQUIRE_EQUAL( size_t{ 1 }, foundList.size() );
    SW_EXPECT_EQUAL( string( "Goblin_02" ), foundList[0]->_title );

    EditorSearchItem::filter( { &items }, "goblin", foundList );
    SW_EXPECT_EQUAL( size_t{ 3 }, foundList.size() ); // 칸 필터가 없으면 예전 그대로 글로 거른다(명령 포함)

    EditorSearchItem::filter( { &items }, "goblin is:active", foundList );
    SW_REQUIRE_EQUAL( size_t{ 1 }, foundList.size() );
    SW_EXPECT_EQUAL( string( "Goblin_01" ), foundList[0]->_title );
}

/** @brief [EditorSearchQueryTest] 에셋은 종류가 `type:` 칸이다 — 이름 조각이 같은 다른 종류(앞에 정렬되는 짝 애니메이션 데이터)를 빼고 클립만 남긴다 */
SW_TEST_CASE( EditorSearchQueryTest, TypeFacetNarrowsAssets )
{
    vector<EditorAssetIndexEntry> entries( 2 );
    entries[0]._category = "Data";
    entries[0]._title    = "cheer_pair.pairedanim.xml";
    entries[1]._category = "AnimationClip";
    entries[1]._title    = "cheer_loud.animclip";
    vector<EditorSearchItem> items;
    EditorSearchItem::appendAssets( entries, items );

    vector<const EditorSearchItem*> foundList;
    EditorSearchItem::filter( { &items }, "cheer_", foundList );
    SW_EXPECT_EQUAL( size_t{ 2 }, foundList.size() );
    EditorSearchItem::filter( { &items }, "cheer_ type:AnimationClip", foundList );
    SW_REQUIRE_EQUAL( size_t{ 1 }, foundList.size() );
    SW_EXPECT_EQUAL( string( "cheer_loud.animclip" ), foundList[0]->_title );
}

SW_TEST_FILE_END()
