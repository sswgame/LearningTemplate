// 옷차림 아틀라스 정의 읽기 — XML 본문에서 부품 · 텍스처 종류 · 수치를 읽고, 부품에 없는 이름을 가리킨 정의는 거절하고 비운다. 결과 경로는 정의 경로에서, 맵 아틀라스 자리는 결과 옆 폴더에서 나온다(nogpu, 굽기 · 파일 없음).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Editor/Common/Asset/OutfitAtlasDef.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestOutfitAtlasDef )

using namespace sw;
using namespace sw::editor;

namespace
{
    struct OutfitAtlasDefTestInternal
    {
        static constexpr const utf8* kValidText = R"(<OutfitAtlas group="Outfit" size="512" padding="2">
  <Part name="Torso" mesh="game/x/models/torso.mesh"/>
  <Part name="Legs" mesh="game/x/models/legs.mesh"/>
  <Map name="BaseColor" kind="PixelArt">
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
    SW_EXPECT_TRUE( def._listMap[0]._kind == TextureKind::PixelArt );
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
    SW_EXPECT_EQUAL( contentRoot.join( "game/hub/resource/x/outfit_atlases/knight.mesh" ).str(), OutfitAtlasDef::makeImportedPath( contentRoot, root.join( "Content/game/hub/raw/x/outfit_atlases/knight.outfitatlas.xml" ) ).str() );
    SW_EXPECT_EQUAL( contentRoot.join( "game/hub/resource/x/outfit_atlases/sub/knight.mesh" ).str(), OutfitAtlasDef::makeImportedPath( contentRoot, root.join( "Content/game/hub/raw/x/outfit_atlases/sub/knight.outfitatlas.xml" ) ).str() );
    SW_EXPECT_TRUE( OutfitAtlasDef::makeImportedPath( contentRoot, root.join( "Content/game/hub/raw/x/atlas/knight.outfitatlas.xml" ) ).empty() );
    SW_EXPECT_TRUE( OutfitAtlasDef::makeImportedPath( contentRoot, root.join( "Content/game/hub/raw/x/outfit_atlases/knight.xml" ) ).empty() );
    // 맵 아틀라스는 메시 옆 폴더 안이다 — 원본 폴더(`raw`)에 닿지 않고, 일괄 임포트의 고아 거두기가 옆 폴더째 지운다.
    SW_EXPECT_EQUAL( root.join( "Content/game/hub/resource/x/outfit_atlases/knight/basecolor.dds" ).str(),
                     OutfitAtlasDef::makeMapTexturePath( root.join( "Content/game/hub/resource/x/outfit_atlases/knight.mesh" ), hashed_string( "BaseColor" ) ).str() );
}

/**
 * @brief [OutfitAtlasDefTest] 부품에 없는 이름을 가리킨 텍스처는 오류이고, 실패하면 반쯤 읽은 정의를 남기지 않는다
 */
SW_TEST_CASE( OutfitAtlasDefTest, UnknownPartIsRefusedAndClearsTheDef )
{
    SW_EXPECT_LOG( "Outfit.MapPartUnknown" );
    SW_EXPECT_LOG( "Outfit.MapSourceCount" ); // Torso 의 원본이 없다
    OutfitAtlasDef def;
    SW_EXPECT_FALSE( OutfitAtlasDef::loadFromDetachedText( OutfitAtlasDefTestInternal::kUnknownPartText, "broken.outfitatlas.xml", def ) );
    SW_EXPECT_TRUE( def._listPart.empty() );
    SW_EXPECT_TRUE( def._listMap.empty() );
}

namespace
{
    /** @brief 고치기 전 검사가 받던, 잘못된 정의 하나와 그때 남는 로그 id 입니다. */
    struct BrokenOutfitAtlas
    {
        const utf8* _pTestName;
        const utf8* _pText;
        const utf8* _pLogID;
    };

    constexpr BrokenOutfitAtlas kArrBrokenOutfitAtlas[] = {
        // 개수는 부품 수와 같지만 Torso 를 두 번 적고 Legs 를 빠뜨렸다.
        {"SourceRepeatsAPart", R"(<OutfitAtlas group="Outfit"><Part name="Torso" mesh="game/x/models/torso.mesh"/><Part name="Legs" mesh="game/x/models/legs.mesh"/>)"
                               R"(<Map name="BaseColor"><Source part="Torso" texture="raw/game/x/textures/a.png"/><Source part="Torso" texture="raw/game/x/textures/b.png"/></Map></OutfitAtlas>)",
         "Outfit.MapSourceCount"},
        {"DuplicatePart", R"(<OutfitAtlas group="Outfit"><Part name="Torso" mesh="game/x/models/torso.mesh"/><Part name="Torso" mesh="game/x/models/legs.mesh"/>)"
                          R"(<Map name="BaseColor"><Source part="Torso" texture="raw/game/x/textures/a.png"/></Map></OutfitAtlas>)",
         "Outfit.PartDuplicate"},
        // 맵 이름은 소문자로 파일 이름이 된다 — 둘이 한 파일 `basecolor.dds` 에 쓴다.
        {"MapNamesCollideInLowercase", R"(<OutfitAtlas group="Outfit"><Part name="Torso" mesh="game/x/models/torso.mesh"/>)"
                                       R"(<Map name="BaseColor"><Source part="Torso" texture="raw/game/x/textures/a.png"/></Map>)"
                                       R"(<Map name="basecolor"><Source part="Torso" texture="raw/game/x/textures/b.png"/></Map></OutfitAtlas>)",
         "Outfit.MapNameDuplicate"},
        {"MapNameHasASeparator", R"(<OutfitAtlas group="Outfit"><Part name="Torso" mesh="game/x/models/torso.mesh"/>)"
                                 R"(<Map name="../BaseColor"><Source part="Torso" texture="raw/game/x/textures/a.png"/></Map></OutfitAtlas>)",
         "Outfit.MapNameInvalid"},
    };
} // namespace

/**
 * @brief [OutfitAtlasDefTest] 부품 집합이 맞지 않는 맵 · 겹친 부품 · 소문자로 겹치는 맵 이름 · 구분자가 든 맵 이름은 정의 오류인지 검증
 * @details 고치기 전 검사는 맵의 원본 수만 견주고 이름은 보지 않아 넷을 모두 받았다.
 */
SW_TEST_CASE_EACH( OutfitAtlasDefTest, BrokenDefIsRefused, kArrBrokenOutfitAtlas )
{
    SW_EXPECT_LOG( param._pLogID );
    OutfitAtlasDef def;
    SW_EXPECT_FALSE( OutfitAtlasDef::loadFromDetachedText( param._pText, "broken.outfitatlas.xml", def ) );
}

SW_TEST_FILE_END()
