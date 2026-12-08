// 옷차림 아틀라스 정의 읽기 — XML 본문에서 부품 · 텍스처 종류 · 수치를 읽고, 부품에 없는 이름을 가리킨 정의는 거절하고 비운다. 결과 경로는 정의 경로에서, 맵 아틀라스 자리는 결과 옆 폴더에서 나온다(nogpu, 굽기 · 파일 없음).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Editor/Common/Asset/OutfitAtlasDef.h"

#include "Engine/Content/AssetPaths.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;
using namespace sw::editor;

namespace
{
    struct OutfitAtlasDefTestInternal
    {
        static constexpr const utf8* kValidText = R"(<OutfitAtlas group="Outfit" size="512" padding="2">
  <Part name="Torso" mesh="game/x/models/torso.mesh"/>
  <Part name="Legs" mesh="game/x/models/legs.mesh"/>
  <Map name="BaseColor" rule="Albedo">
    <Source part="Torso" texture="raw/game/x/textures/torso_basecolor.png"/>
    <Source part="Legs" texture="raw/game/x/textures/legs_basecolor.png"/>
  </Map>
</OutfitAtlas>)";

        static constexpr const utf8* kUnknownPartText = R"(<OutfitAtlas group="Outfit">
  <Part name="Torso" mesh="game/x/models/torso.mesh"/>
  <Map name="BaseColor">
    <Source part="Arms" texture="raw/game/x/textures/arms_basecolor.png"/>
  </Map>
</OutfitAtlas>)";
    };
} // namespace

/**
 * @brief [OutfitAtlasDefTest] 정의 본문의 수치 · 부품 · 텍스처 종류를 순서대로 읽는다
 */
SW_TEST_CASE( OutfitAtlasDefTest, ParsesPartsMapsAndNumbers )
{
    OutfitAtlasDef def;
    SW_REQUIRE_TRUE( OutfitAtlasDef::loadFromDetachedText( OutfitAtlasDefTestInternal::kValidText, "knight.outfitatlas.xml", def ) );
    SW_EXPECT_TRUE( def._group == hashed_string( "Outfit" ) );
    SW_EXPECT_EQUAL( 512, def._size );
    SW_EXPECT_EQUAL( 2, def._padding );
    SW_REQUIRE_EQUAL( size_t{ 2 }, def._listPart.size() );
    SW_EXPECT_TRUE( def._listPart[1]._name == hashed_string( "Legs" ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, def._listMap.size() );
    SW_EXPECT_EQUAL( string( "Albedo" ), def._listMap[0]._rule );
    SW_REQUIRE_EQUAL( size_t{ 2 }, def._listMap[0]._listSource.size() );
    SW_EXPECT_TRUE( def._listMap[0]._listSource[0]._part == hashed_string( "Torso" ) );
}

/**
 * @brief [OutfitAtlasDefTest] 병합 메시 경로는 정의 경로에서 나온다 — 두 마디 접미사를 통째로 떼고, 원본 폴더 밖 · 다른 접미사는 빈 경로다
 */
SW_TEST_CASE( OutfitAtlasDefTest, ImportedPathComesFromTheDefPath )
{
    const AbsolutePath root        = FileUtil::getCurrentPath();
    const AbsolutePath contentRoot = root.join( "Content" );
    const AbsolutePath derived     = AssetPaths::joinContentPath( contentRoot, AssetPaths::kImportedDomain ); // 병합 메시는 파생 뿌리의 같은 콘텐츠 경로다
    SW_EXPECT_EQUAL( derived.join( "game/x/outfitatlases/knight.mesh" ).str(), OutfitAtlasDef::makeImportedPath( contentRoot, root.join( "Content_Raw/game/x/outfitatlases/knight.outfitatlas.xml" ) ).str() );
    SW_EXPECT_EQUAL( derived.join( "game/x/outfitatlases/sub/knight.mesh" ).str(), OutfitAtlasDef::makeImportedPath( contentRoot, root.join( "Content_Raw/game/x/outfitatlases/sub/knight.outfitatlas.xml" ) ).str() );
    SW_EXPECT_TRUE( OutfitAtlasDef::makeImportedPath( contentRoot, root.join( "Content_Raw/game/x/atlas/knight.outfitatlas.xml" ) ).empty() );
    SW_EXPECT_TRUE( OutfitAtlasDef::makeImportedPath( contentRoot, root.join( "Content_Raw/game/x/outfitatlases/knight.xml" ) ).empty() );
    // 맵 아틀라스는 메시 옆 폴더 안이다 — 원본 트리(`Content_Raw`)에 닿지 않고, 일괄 임포트의 고아 거두기가 옆 폴더째 지운다.
    SW_EXPECT_EQUAL( root.join( "Content/game/x/outfitatlases/knight/basecolor.dds" ).str(),
                     OutfitAtlasDef::makeMapTexturePath( root.join( "Content/game/x/outfitatlases/knight.mesh" ), hashed_string( "BaseColor" ) ).str() );
}

/**
 * @brief [OutfitAtlasDefTest] 부품에 없는 이름을 가리킨 텍스처는 오류이고, 실패하면 반쯤 읽은 정의를 남기지 않는다
 */
SW_TEST_CASE( OutfitAtlasDefTest, UnknownPartIsRefusedAndClearsTheDef )
{
    SW_EXPECT_LOG( "Outfit.MapPartUnknown" );
    OutfitAtlasDef def;
    SW_EXPECT_FALSE( OutfitAtlasDef::loadFromDetachedText( OutfitAtlasDefTestInternal::kUnknownPartText, "broken.outfitatlas.xml", def ) );
    SW_EXPECT_TRUE( def._listPart.empty() );
    SW_EXPECT_TRUE( def._listMap.empty() );
}
