/**
 * @file TestEditorAssetIndex.cpp
 * @brief 에디터 에셋 색인(`EditorAssetIndex`)이 바뀐 파일만 고치는지 봅니다 — 생긴 파일 · 사라진 파일 · 옮긴 파일(GUID 참조가 따라간다).
 */
#include "pch.h"

#include "Core/Base/atomic.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PlatformFileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/MonotonicClock.h"

#include "Editor/Base/Asset/EditorAssetIndex.h"

#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/AssetScanCache.h"
#include "Engine/Data/Serialization/Reference/AssetMeta.h"

#include "Framework/ScopedAllocationCount.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/File/PlatformFileUtilTestAccess.h"
#include "Unit/Editor/Base/Asset/EditorAssetIndexTestAccess.h"
#include "Unit/Engine/Data/Serialization/Reference/AssetMetaTestAccess.h"

SW_TEST_FILE_BEGIN( TestEditorAssetIndex )

using namespace sw;
using namespace sw::editor;

namespace
{
    struct EditorAssetIndexTestInternal
    {
        static void write( const AbsolutePath& root, string_view assetID, string_view text )
        {
            const AbsolutePath absPath = AssetPaths::joinContentPath( root, assetID );
            SW_EXPECT_TRUE( FileUtil::writeFile( absPath, text ).has_value() ); // 도우미라 REQUIRE(케이스 본문 전용)를 쓰지 않는다
        }

        /** @brief 글 에셋과 그 GUID @p guid 를 든 곁 `.meta` 를 씁니다. */
        static void writeAsset( const AbsolutePath& root, const string& assetID, string_view text, const AssetGUID& guid )
        {
            write( root, assetID, text );
            write( root, AssetMeta::makePath( assetID ), AssetMetaTestAccess::makeText( assetID, guid ) );
        }

        static void remove( const AbsolutePath& root, string_view assetID ) { SW_EXPECT_TRUE( FileUtil::removeFile( AssetPaths::joinContentPath( root, assetID ) ).has_value() ); }

        static EditorAssetIndex scan( const AbsolutePath& root )
        {
            EditorAssetIndexData data{};
            EditorAssetIndex::scan( root, {}, data, nullptr );
            EditorAssetIndex index;
            index.assign( std::move( data ) );
            return index;
        }

        static vector<string> findReferrerIDs( const EditorAssetIndex& index, string_view targetID )
        {
            vector<EditorAssetReference> listReference;
            index.findReferrers( targetID, listReference );
            vector<string> listReferrer;
            for ( const EditorAssetReference& reference : listReference )
            {
                listReferrer.push_back( reference._referrerPath );
            }
            return listReferrer;
        }

        /** @brief 폴더 하나에 담는 파일 수입니다(실제 콘텐츠 폴더와 비슷하게 넓게 나눈다). */
        static constexpr uint32 kFilePerFolder = 100;
        /** @brief 파일 하나가 적는 참조 수입니다(설계의 평균 4). */
        static constexpr uint32 kReferencePerFile = 4;

        static string makeAssetID( uint32 fileIndex )
        {
            StringBuilder<constant::buffer::kMax256> builder;
            builder.appendFormat( "game/bench/d%#/f%#.prefab.xml", fileIndex / kFilePerFolder, fileIndex );
            return builder.toString();
        }

        /** @brief 파일 @p fileIndex 의 글입니다 — 앞 파일 넷을 경로로 적는다(맨 앞 파일들은 뒤를 감아 적는다). */
        static string makeText( uint32 fileIndex, uint32 fileCount )
        {
            StringBuilder<constant::buffer::kMax1024> text;
            text.append( "<Prefab formatVersion=\"0\">\n" );
            for ( uint32 referenceIndex = 1; referenceIndex <= kReferencePerFile; ++referenceIndex )
            {
                const uint32 target = ( fileIndex + fileCount - referenceIndex ) % fileCount;
                text.appendFormat( "  <Child _prefab=\"%#\"/>\n", makeAssetID( target ) );
            }
            text.append( "</Prefab>\n" );
            return text.toString();
        }

        /** @brief @p root 아래 @p fileCount 개의 합성 트리를 씁니다. */
        static bool writeTree( const AbsolutePath& root, uint32 fileCount )
        {
            for ( uint32 fileIndex = 0; fileIndex < fileCount; ++fileIndex )
            {
                const AbsolutePath absPath = root.join( makeAssetID( fileIndex ) );
                if ( FileUtil::writeFile( absPath, makeText( fileIndex, fileCount ) ).has_value() == false )
                    return false;
            }
            return true;
        }
    };

    /** @brief 색인이 아는 파일의 표기 목록과 디스크를 새로 훑은 목록이 같으면 true 입니다. */
    bool matchesFreshScan( const EditorAssetIndex& index, const AbsolutePath& root )
    {
        vector<string> listIndexed;
        index.collectDisplayPaths( listIndexed );
        vector<string> listOnDisk;
        EditorAssetIndexTestInternal::scan( root ).collectDisplayPaths( listOnDisk );
        return listIndexed == listOnDisk;
    }
} // namespace

/**
 * @brief [EditorAssetIndexTest] 경로 조회(`find` · `findGUID`)는 조회 키 글을 새로 잡지 않고, 대소문자가 다른 철자도 찾는다(프레임마다 파일 줄 · 폴더 줄이 부른다)
 */
SW_TEST_CASE( EditorAssetIndexTest, LookupDoesNotAllocate )
{
    using Internal             = EditorAssetIndexTestInternal;
    const AbsolutePath root    = sw::test::TestRunner::makeScratchPath( "lookupAlloc" );
    const string       assetID = "game/characters/knight/texture/knight_armor_albedo.png"; // 짧은 문자열 최적화보다 길다
    Internal::writeAsset( root, assetID, "png", AssetGUID::create() );
    EditorAssetIndex index = Internal::scan( root );

    // 리플렉션이 메서드를 찾는 몫은 세지 않는다
    const auto   find     = test::ReflectedMethod<const EditorAssetEntry*( string_view )>::bind( index, EditorAssetIndexTestAccess::kFind );
    const auto   findGUID = test::ReflectedMethod<optional<AssetGUID>( string_view )>::bind( index, EditorAssetIndexTestAccess::kFindGUID );
    const string spelled  = "Game/Characters/Knight/Texture/Knight_Armor_Albedo.PNG";
    SW_REQUIRE_TRUE( find( spelled ) != nullptr ); // 키 자리의 용량을 한 번 잡는다
    SW_REQUIRE_TRUE( findGUID( spelled ).has_value() );

    const test::ScopedAllocationCount allocations;
    const bool                        bFound     = find( spelled ) != nullptr;
    const bool                        bFoundGUID = findGUID( spelled ).has_value();
    const uint64                      count      = allocations.getCount();
    SW_EXPECT_TRUE( bFound );
    SW_EXPECT_TRUE( bFoundGUID );
    if ( test::ScopedAllocationCount::kCountsAreActive )
        SW_EXPECT_EQUAL( uint64{ 0 }, count );
}

/**
 * @brief [EditorAssetIndexTest] 없던 파일이 생기면 그 파일만 넣어도 이미 그 경로를 적어 둔 참조자가 보인다(다른 파일을 다시 읽지 않는다). 바뀐 참조자도 그 파일만 다시 읽는다.
 */
SW_TEST_CASE( EditorAssetIndexTest, AddedFileRefreshesIncrementally )
{
    using Internal          = EditorAssetIndexTestInternal;
    const AbsolutePath root = sw::test::TestRunner::makeScratchPath( "added" );
    Internal::write( root, "game/a/scene.scene.xml", "<Scene>\n  <Sprite _texture=\"game/a/later.png\"/>\n  <Sprite _texture=\"game/a/now.png\"/>\n</Scene>\n" );
    Internal::write( root, "game/a/now.png", "png" );
    EditorAssetIndex index = Internal::scan( root );
    SW_EXPECT_EQUAL( size_t{ 1 }, Internal::findReferrerIDs( index, "game/a/now.png" ).size() );
    SW_EXPECT_TRUE( Internal::findReferrerIDs( index, "game/a/later.png" ).empty() ); // 아직 없는 파일

    Internal::write( root, "game/a/later.png", "png" );
    index.applyChanges( root, { "game/a/later.png" } );
    SW_EXPECT_TRUE( EditorAssetIndexTestAccess::containsFile( index, "game/a/later.png" ) );
    const vector<string> listReferrer = Internal::findReferrerIDs( index, "game/a/later.png" );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listReferrer.size() );
    SW_EXPECT_EQUAL( string( "game/a/scene.scene.xml" ), listReferrer[0] );

    // 참조자를 고치면 그 파일의 줄만 바뀐다.
    Internal::write( root, "game/a/scene.scene.xml", "<Scene>\n  <Sprite _texture=\"game/a/later.png\"/>\n</Scene>\n" );
    index.applyChanges( root, { "game/a/scene.scene.xml" } );
    SW_EXPECT_TRUE( Internal::findReferrerIDs( index, "game/a/now.png" ).empty() );
    vector<EditorAssetReference> listDependency;
    index.findDependencies( "game/a/scene.scene.xml", listDependency );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listDependency.size() );
    SW_EXPECT_EQUAL( string( "game/a/later.png" ), listDependency[0]._targetPath );
    SW_EXPECT_EQUAL( 2u, listDependency[0]._line );
}

/**
 * @brief [EditorAssetIndexTest] 의존 다이제스트는 자신과 사슬로 적은 대상이 바뀌거나 생길 때만 바뀌고 순환에서도 끝난다.
 */
SW_TEST_CASE( EditorAssetIndexTest, DependencyDigestFollowsTheReferenceChain )
{
    EditorAssetIndex index;
    EditorAssetIndexTestAccess::applyText( index, "game/a/unit.prefab.xml", "<Prefab>\n  <Mesh _material=\"game/a/skin.material\"/>\n</Prefab>\n", FileStat{ 1, 1 } );
    EditorAssetIndexTestAccess::applyText( index, "game/a/skin.material", "<MaterialDef _albedo=\"game/a/skin.png\" _owner=\"game/a/unit.prefab.xml\"/>\n", FileStat{ 1, 1 } );
    const uint64 initial = index.computeDependencyDigest( "game/a/unit.prefab.xml" );

    EditorAssetIndexTestAccess::applyText( index, "game/a/other.xml", "<Data/>", FileStat{ 1, 1 } );
    SW_EXPECT_EQUAL( initial, index.computeDependencyDigest( "game/a/unit.prefab.xml" ) );
    EditorAssetIndexTestAccess::applyText( index, "game/a/skin.png", {}, FileStat{ 1, 1 } ); // 적어 둔 대상이 생겼다
    const uint64 withTexture = index.computeDependencyDigest( "game/a/unit.prefab.xml" );
    SW_EXPECT_NOT_EQUAL( initial, withTexture );
    EditorAssetIndexTestAccess::applyText( index, "game/a/skin.png", {}, FileStat{ 1, 2 } );
    SW_EXPECT_NOT_EQUAL( withTexture, index.computeDependencyDigest( "game/a/unit.prefab.xml" ) );
}

/**
 * @brief [EditorAssetIndexTest] 사라진 파일은 그 줄 · 그 파일이 적은 참조 · 정체성 줄이 빠진다. 사라진 폴더는 그 아래 줄이 모두 빠진다.
 */
SW_TEST_CASE( EditorAssetIndexTest, RemovedFileDropsItsReferences )
{
    using Internal          = EditorAssetIndexTestInternal;
    const AbsolutePath root = sw::test::TestRunner::makeScratchPath( "removed" );
    const AssetGUID    guid = AssetGUID::create();
    Internal::write( root, "game/a/target.png", "png" );
    Internal::writeAsset( root, "game/a/referrer.prefab.xml", "<Prefab>\n  <Sprite _texture=\"game/a/target.png\"/>\n</Prefab>\n", guid );
    Internal::write( root, "game/b/one.png", "png" );
    Internal::write( root, "game/b/two.png", "png" );
    EditorAssetIndex index = Internal::scan( root );
    SW_EXPECT_EQUAL( 1u, index.countReferrerFiles( "game/a/target.png" ) );
    SW_REQUIRE_TRUE( EditorAssetIndexTestAccess::findPath( index, guid ).has_value() );

    Internal::remove( root, "game/a/referrer.prefab.xml" );
    Internal::remove( root, "game/a/referrer.prefab.xml.meta" );
    index.applyChanges( root, { "game/a/referrer.prefab.xml", "game/a/referrer.prefab.xml.meta" } );
    SW_EXPECT_FALSE( EditorAssetIndexTestAccess::containsFile( index, "game/a/referrer.prefab.xml" ) );
    SW_EXPECT_EQUAL( 0u, index.countReferrerFiles( "game/a/target.png" ) );
    SW_EXPECT_FALSE( EditorAssetIndexTestAccess::findPath( index, guid ).has_value() );

    // 사라진 대상은 참조자가 글에 적어 두어도 묻지 않는다(대상 없음).
    Internal::write( root, "game/a/referrer.prefab.xml", "<Prefab>\n  <Sprite _texture=\"game/a/target.png\"/>\n</Prefab>\n" );
    Internal::remove( root, "game/a/target.png" );
    index.applyChanges( root, { "game/a/referrer.prefab.xml", "game/a/target.png" } );
    SW_EXPECT_TRUE( Internal::findReferrerIDs( index, "game/a/target.png" ).empty() );
    vector<EditorAssetReference> listDependency;
    index.findDependencies( "game/a/referrer.prefab.xml", listDependency );
    SW_EXPECT_TRUE( listDependency.empty() );

    SW_REQUIRE_TRUE( FileUtil::removeFolder( AssetPaths::joinContentPath( root, "game/b" ) ).has_value() );
    index.applyChanges( root, { "game/b" } );
    SW_EXPECT_FALSE( EditorAssetIndexTestAccess::containsFile( index, "game/b/one.png" ) );
    SW_EXPECT_FALSE( EditorAssetIndexTestAccess::containsFile( index, "game/b/two.png" ) );
    SW_EXPECT_TRUE( EditorAssetIndexTestAccess::containsFile( index, "game/a/referrer.prefab.xml" ) );
}

/**
 * @brief [EditorAssetIndexTest] GUID 로 적은 참조는 대상을 옮겨도(옛 id 삭제 + 새 id 생김) 참조자를 다시 읽지 않고 새 자리를 가리킨다 — 글 에셋과 바이너리 원본 모두.
 */
SW_TEST_CASE( EditorAssetIndexTest, MoveKeepsReferrers )
{
    using Internal                = EditorAssetIndexTestInternal;
    const AbsolutePath root       = sw::test::TestRunner::makeScratchPath( "moved" );
    const AssetGUID    prefabGUID = AssetGUID::create();
    const AssetGUID    soundGUID  = AssetGUID::create();
    Internal::writeAsset( root, "game/a/hero.prefab.xml", "<Prefab/>\n", prefabGUID );
    Internal::write( root, "game/a/hit.ogg", "ogg" );
    Internal::write( root, "game/a/hit.ogg.meta", AssetMetaTestAccess::makeText( "game/a/hit.ogg", soundGUID ) );
    StringBuilder<constant::buffer::kMax256> sceneText;
    sceneText.appendFormat( "<Scene>\n  <Spawn _prefab=\"%#\"/>\n  <Sound _clip=\"%#\"/>\n</Scene>\n", AssetIndex::makeReferenceText( prefabGUID ), AssetIndex::makeReferenceText( soundGUID ) );
    Internal::write( root, "game/a/level.scene.xml", sceneText.view() );
    EditorAssetIndex index = Internal::scan( root );
    SW_EXPECT_EQUAL( 1u, index.countReferrerFiles( "game/a/hero.prefab.xml" ) );
    SW_EXPECT_EQUAL( 1u, index.countReferrerFiles( "game/a/hit.ogg" ) );

    Internal::writeAsset( root, "game/b/hero.prefab.xml", "<Prefab/>\n", prefabGUID );
    Internal::remove( root, "game/a/hero.prefab.xml" );
    Internal::remove( root, "game/a/hero.prefab.xml.meta" );
    Internal::write( root, "game/b/hit.ogg", "ogg" );
    Internal::write( root, "game/b/hit.ogg.meta", AssetMetaTestAccess::makeText( "game/b/hit.ogg", soundGUID ) );
    Internal::remove( root, "game/a/hit.ogg" );
    Internal::remove( root, "game/a/hit.ogg.meta" );
    // 새 자리가 먼저 와도 옛 자리를 빼는 일이 새 줄을 지우지 않는다.
    index.applyChanges( root, { "game/b/hero.prefab.xml", "game/b/hero.prefab.xml.meta", "game/a/hero.prefab.xml", "game/a/hero.prefab.xml.meta", "game/b/hit.ogg", "game/b/hit.ogg.meta", "game/a/hit.ogg", "game/a/hit.ogg.meta" } );

    SW_EXPECT_EQUAL( string( "game/b/hero.prefab.xml" ), EditorAssetIndexTestAccess::findPath( index, prefabGUID ).value_or( string{} ) );
    SW_EXPECT_EQUAL( string( "game/b/hit.ogg" ), EditorAssetIndexTestAccess::findPath( index, soundGUID ).value_or( string{} ) );
    const vector<string> listReferrer = Internal::findReferrerIDs( index, "game/b/hero.prefab.xml" );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listReferrer.size() );
    SW_EXPECT_EQUAL( string( "game/a/level.scene.xml" ), listReferrer[0] );
    SW_EXPECT_EQUAL( 1u, index.countReferrerFiles( "game/b/hit.ogg" ) );
    SW_EXPECT_EQUAL( 0u, index.countReferrerFiles( "game/a/hero.prefab.xml" ) );

    vector<EditorAssetReference> listDependency;
    index.findDependencies( "game/a/level.scene.xml", listDependency );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listDependency.size() );
    SW_EXPECT_EQUAL( string( "game/b/hero.prefab.xml" ), listDependency[0]._targetPath );
    SW_EXPECT_TRUE( listDependency[0]._bByGUID ); // 옮기기의 다시 쓰기가 건너뛴다 — 고칠 글이 없다
    SW_EXPECT_EQUAL( string( "game/b/hit.ogg" ), listDependency[1]._targetPath );
}

/**
 * @brief [EditorAssetIndexTest] 시나리오 사본 도메인(`scratch/`)도 경로 참조의 시작이다 — 빠지면 사본 안의 참조(이름 바꾸기가 고칠 씬)를 세지 못한다. 경계 안의 글(`mygame/`)은 아니다.
 */
SW_TEST_CASE( EditorAssetIndexTest, ScratchCopiesAreReferenceDomains )
{
    vector<EditorAssetLink> listLink;
    EditorAssetIndex::extractLinks( "<A _a=\"scratch/run1/x.png\" _b=\"mygame/x.png\" _base=\"game/p.xml#id\"/>", listLink );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listLink.size() );
    SW_EXPECT_EQUAL( string( "scratch/run1/x.png" ), listLink[0]._target );
    SW_EXPECT_FALSE( listLink[0]._bInlined );
    SW_EXPECT_EQUAL( string( "game/p.xml" ), listLink[1]._target );
    SW_EXPECT_TRUE( listLink[1]._bInlined );
}

/** @brief [EditorAssetIndexTest] 32 자보다 긴 `guid:` 글과 머리를 대문자로 쓴 글은 참조가 아니다(엔진의 `parseReferenceText` 와 같은 판정) — 앞 32 자만 참조로 세지 않는다 */
SW_TEST_CASE( EditorAssetIndexTest, OverlongGUIDTextIsNotAReference )
{
    vector<EditorAssetLink> listLink;
    EditorAssetIndex::extractLinks( "<A _a=\"guid:0000000000000000000000000000f00e0\" _b=\"guid:0000000000000000000000000000f00e\" _c=\"GUID:0000000000000000000000000000f00e\"/>", listLink );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listLink.size() );
    SW_EXPECT_EQUAL( string( "guid:0000000000000000000000000000f00e" ), listLink[0]._target );
}

/**
 * @brief [EditorAssetIndexTest] 주석 안에 적은 `_base` 는 상속 참조가 아니고, 주석이 닫힌 뒤 · 다시 열린 주석 뒤의 칸은 제 자리대로 가른다(글을 한 번 훑으며 주석 상태를 든다)
 */
SW_TEST_CASE( EditorAssetIndexTest, CommentedBaseIsNotInlined )
{
    vector<EditorAssetLink> listLink;
    EditorAssetIndex::extractLinks( "<!-- <A _base=\"game/a.xml\"/> --> <B _base=\"game/b.xml\"/> <!-- <C _base=\"game/c.xml\"/> --> <D _base=\"game/d.xml\"/> <!-- <E _base=\"game/e.xml\"/>",
                                    listLink );
    SW_REQUIRE_EQUAL( size_t{ 5 }, listLink.size() );
    SW_EXPECT_FALSE( listLink[0]._bInlined );
    SW_EXPECT_TRUE( listLink[1]._bInlined );
    SW_EXPECT_FALSE( listLink[2]._bInlined );
    SW_EXPECT_TRUE( listLink[3]._bInlined );
    SW_EXPECT_FALSE( listLink[4]._bInlined ); // 닫히지 않은 주석은 끝까지 주석이다
}

/**
 * @brief [EditorAssetIndexTest] 참조는 적힌 원소의 `name` 을 칸 이름으로 싣는다 — 앞뒤 차례 · 따옴표 종류 · 값 안의 `>` 를 가리지 않고, `name` 이 없는 원소 · 태그 밖의 글 · 주석 · JSON 은 비었다
 */
SW_TEST_CASE( EditorAssetIndexTest, LinksCarryTheSlotTheyAreWrittenIn )
{
    vector<EditorAssetLink> listLink;
    EditorAssetIndex::extractLinks( "<item name=\"_a\" assetPath=\"game/a.dds\"/>\n<item assetPath = 'game/b.dds'\n note=\"x > y\" name='_b'/>\n<Sprite _texture=\"game/c.dds\"/>\n"
                                    "<item name=\"_d\">game/d.dds</item>\n<!-- <item name=\"_e\" assetPath=\"game/e.dds\"/> -->\n<item name=\"_f\" assetPath=\"guid:0123456789abcdef0000000000000002\"/>",
                                    listLink );
    SW_REQUIRE_EQUAL( size_t{ 6 }, listLink.size() );
    SW_EXPECT_EQUAL( string( "_a" ), listLink[0]._slotName );
    SW_EXPECT_EQUAL( string( "_b" ), listLink[1]._slotName );
    SW_EXPECT_TRUE( listLink[2]._slotName.empty() );
    SW_EXPECT_TRUE( listLink[3]._slotName.empty() );
    SW_EXPECT_TRUE( listLink[4]._slotName.empty() );
    SW_EXPECT_EQUAL( string( "_f" ), listLink[5]._slotName );

    listLink.clear();
    EditorAssetIndex::extractLinks( "{ \"name\": \"x\", \"note\": \"a < b\", \"path\": \"game/a.dds\" }", listLink );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listLink.size() );
    SW_EXPECT_TRUE( listLink[0]._slotName.empty() );
}

/**
 * @brief [EditorAssetIndexTest] 열쇠는 소문자 에셋 id 이고 목록에는 디스크 표기가 그대로 나온다 — 전체 훑기와 한 파일 갱신이 같다. `.meta` 는 목록의 파일이 아니다.
 */
SW_TEST_CASE( EditorAssetIndexTest, DisplayPathKeepsDiskSpelling )
{
    using Internal          = EditorAssetIndexTestInternal;
    const AbsolutePath root = sw::test::TestRunner::makeScratchPath( "spelling" );
    Internal::write( root, "game/a/HeroIcon.png", "png" );
    Internal::write( root, "game/a/HeroIcon.png.meta", AssetMetaTestAccess::makeText( "game/a/HeroIcon.png", AssetGUID::create() ) );
    EditorAssetIndex index = Internal::scan( root );
    Internal::write( root, "game/a/LaterIcon.png", "png" );
    index.applyChanges( root, { "game/a/LaterIcon.png" } );

    SW_EXPECT_TRUE( EditorAssetIndexTestAccess::containsFile( index, "game/a/heroicon.png" ) );
    SW_EXPECT_FALSE( EditorAssetIndexTestAccess::containsFile( index, "game/a/heroicon.png.meta" ) );
    SW_EXPECT_TRUE( EditorAssetIndexTestAccess::findGUID( index, "game/a/HeroIcon.png" ).has_value() );
    vector<string> listPath;
    index.collectDisplayPaths( listPath );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listPath.size() );
    SW_EXPECT_EQUAL( string( "game/a/HeroIcon.png" ), listPath[0] );
    SW_EXPECT_EQUAL( string( "game/a/LaterIcon.png" ), listPath[1] );
}

/**
 * @brief [EditorAssetIndexTest] 같은 GUID 를 든 복사본이 생겼다가 새 GUID 를 받거나 지워져도 원본은 그 GUID 의 자리로 남는다(GUID 참조의 의존이 끊기지 않는다).
 */
SW_TEST_CASE( EditorAssetIndexTest, CopiedIdentityDoesNotLoseTheOriginal )
{
    using Internal          = EditorAssetIndexTestInternal;
    const AbsolutePath root = sw::test::TestRunner::makeScratchPath( "copied" );
    const AssetGUID    guid = AssetGUID::create();
    Internal::writeAsset( root, "game/a/hero.prefab.xml", "<Prefab/>\n", guid );
    StringBuilder<constant::buffer::kMax256> sceneText;
    sceneText.appendFormat( "<Scene>\n  <Spawn _prefab=\"%#\"/>\n</Scene>\n", AssetIndex::makeReferenceText( guid ) );
    Internal::write( root, "game/a/map.scene.xml", sceneText.view() );
    EditorAssetIndex index = Internal::scan( root );

    // 탐색기에서 복사한 파일은 같은 GUID 를 든다 — 주인은 원본이다.
    Internal::writeAsset( root, "game/a/copy.prefab.xml", "<Prefab/>\n", guid );
    index.applyChanges( root, { "game/a/copy.prefab.xml", "game/a/copy.prefab.xml.meta" } );
    SW_EXPECT_EQUAL( string( "game/a/hero.prefab.xml" ), EditorAssetIndexTestAccess::findPath( index, guid ).value_or( string{} ) );

    // 복사본이 새 GUID 를 받는다(글이 길어 갱신이 보인다).
    Internal::writeAsset( root, "game/a/copy.prefab.xml", "<Prefab>\n</Prefab>\n", AssetGUID::create() );
    index.applyChanges( root, { "game/a/copy.prefab.xml", "game/a/copy.prefab.xml.meta" } );
    SW_EXPECT_EQUAL( string( "game/a/hero.prefab.xml" ), EditorAssetIndexTestAccess::findPath( index, guid ).value_or( string{} ) );
    vector<EditorAssetReference> listDependency;
    index.findDependencies( "game/a/map.scene.xml", listDependency );
    SW_EXPECT_EQUAL( size_t{ 1 }, listDependency.size() );
}

/**
 * @brief [EditorAssetIndexTest] 훑기 캐시는 도장이 그대로인 파일의 참조 · 정체성을 열지 않고 내고, 곁 서술만 바뀌어도 원본의 정체성을 다시 읽는다
 */
SW_TEST_CASE( EditorAssetIndexTest, ScanCacheReopensOnlyChangedFiles )
{
    using Internal               = EditorAssetIndexTestInternal;
    const AbsolutePath root      = sw::test::TestRunner::makeScratchPath( "cached" );
    const AbsolutePath cachePath = sw::test::TestRunner::makeScratchPath( "cached.bin" );
    const string       sceneID   = "game/a/scene.scene.xml";
    const string       spriteID  = "game/a/now.png";
    const AssetGUID    first     = AssetGUID::create();
    const AssetGUID    second    = AssetGUID::create();
    const int64        stable    = FileUtil::getCurrentFileWriteTime() - 3600 * FileUtil::kFileTimeTicksPerSecond;
    const auto         write     = [&root]( string_view assetID, string_view text, int64 ticks )
    {
        Internal::write( root, assetID, text );
        SW_REQUIRE_TRUE( FileUtil::setFileWriteTime( AssetPaths::joinContentPath( root, assetID ), ticks ).has_value() );
    };
    const auto scan = [&root, &cachePath]()
    {
        AssetScanCache cache{ EditorAssetIndex::kScanPayloadVersion };
        SW_EXPECT_TRUE( cache.load( cachePath ).has_value() );
        EditorAssetIndexData data{};
        EditorAssetIndex::scan( root, {}, data, nullptr, {}, &cache );
        SW_EXPECT_TRUE( cache.save( cachePath ).has_value() );
        EditorAssetIndex index;
        index.assign( std::move( data ) );
        return index;
    };
    const string_view sceneText = "<Scene>\n  <Sprite name=\"_s\" _texture=\"game/a/now.png\"/>\n</Scene>\n";
    const string_view otherText = "<Scene>\n  <Sprite name=\"_s\" _texture=\"game/a/new.png\"/>\n</Scene>\n";
    write( sceneID, sceneText, stable );
    write( spriteID, "png", stable );
    write( AssetMeta::makePath( spriteID ), AssetMetaTestAccess::makeText( spriteID, first ), stable );
    SW_EXPECT_EQUAL( size_t{ 1 }, Internal::findReferrerIDs( scan(), spriteID ).size() );

    write( sceneID, otherText, stable ); // 크기 · 시각이 같다 — 열지 않았으니 앞 참조가 보인다
    const EditorAssetIndex cached = scan();
    SW_EXPECT_EQUAL( size_t{ 1 }, Internal::findReferrerIDs( cached, spriteID ).size() );
    SW_EXPECT_TRUE( EditorAssetIndexTestAccess::findGUID( cached, spriteID ) == optional<AssetGUID>{ first } );
    vector<EditorAssetReference> listCached;
    cached.findDependencies( sceneID, listCached );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listCached.size() );
    SW_EXPECT_EQUAL( string( "_s" ), listCached[0]._slotName ); // 칸 이름도 캐시를 지난다

    write( sceneID, otherText, stable + FileUtil::kFileTimeTicksPerSecond );
    write( AssetMeta::makePath( spriteID ), AssetMetaTestAccess::makeText( spriteID, second ), stable + FileUtil::kFileTimeTicksPerSecond );
    const EditorAssetIndex changed = scan();
    SW_EXPECT_TRUE( Internal::findReferrerIDs( changed, spriteID ).empty() );
    SW_EXPECT_TRUE( EditorAssetIndexTestAccess::findGUID( changed, spriteID ) == optional<AssetGUID>{ second } );
}

/**
 * @brief [EditorAssetIndexTest] 폴더를 옮긴 뒤 감시 창구가 낸 파일 사건(옛 자리 지움 · 새 자리 생김)만으로 색인이 디스크와 같고, 참조자는 새 자리를 가리킨다
 * @details 변이: 폴더 사건을 "모름" 으로 보고 전체를 다시 읽던 길을 없앴다 — 파일 사건만 넣었을 때 옛 줄이 남거나 새 줄이 빠지면 진다.
 */
SW_TEST_CASE( EditorAssetIndexTest, FolderMoveByFileEventsMatchesDisk )
{
    using Internal          = EditorAssetIndexTestInternal;
    const AbsolutePath root = sw::test::TestRunner::makeScratchPath( "foldermove" );
    vector<string>     listChangedID;
    for ( uint32 number = 0; number < 20; ++number )
    {
        StringBuilder<constant::buffer::kMax64> name;
        name.appendFormat( "item%#.png", number );
        StringBuilder<constant::buffer::kMax128> before;
        before.appendFormat( "game/before/%#", name.view() );
        StringBuilder<constant::buffer::kMax128> after;
        after.appendFormat( "game/after/%#", name.view() );
        Internal::write( root, before.view(), "png" );
        listChangedID.push_back( before.toString() );
        listChangedID.push_back( after.toString() );
    }
    Internal::write( root, "game/level.scene.xml", "<Scene>\n  <Sprite _texture=\"game/after/item0.png\"/>\n</Scene>\n" );
    EditorAssetIndex index = Internal::scan( root );
    SW_REQUIRE_TRUE( FileUtil::renamePath( AssetPaths::joinContentPath( root, "game/before" ), AssetPaths::joinContentPath( root, "game/after" ) ).has_value() );

    vector<EditorAssetIndexChangeRequest> listRequest;
    index.makeChangeRequests( listChangedID, listRequest );
    vector<EditorAssetIndexChange> listChange;
    EditorAssetIndex::readChanges( root, listRequest, listChange );
    index.applyReadChanges( std::move( listChange ) );

    SW_EXPECT_TRUE_MSG( matchesFreshScan( index, root ), "after the folder move the index differs from the disk" );
    SW_EXPECT_FALSE( EditorAssetIndexTestAccess::containsFile( index, "game/before/item0.png" ) );
    SW_EXPECT_EQUAL( 1u, index.countReferrerFiles( "game/after/item0.png" ) );
}

/**
 * @brief [EditorAssetIndexTest] 여러 파일이 한 묶음으로 바뀌어도 에디터 스레드의 몫(요청 짓기 · 읽은 줄 넣기)은 파일을 열지 않는다 — 읽기는 워커 몫(`readChanges`)에만 있다
 * @details 변이: 넣는 쪽이 도장이 다른 파일을 다시 열거나(예전 `applyChanges` 를 에디터 스레드에서 부르던 모양) 요청을 지으며 디스크를 보면 센 읽기가 0 이 아니다.
 *          판정은 단계마다 연 수라 파일 수와 무관하다. 5,000 개는 파일 쓰기만 25 초가 들어 부하가 있으면 케이스 시한(30 초)을 넘었다.
 */
SW_TEST_CASE( EditorAssetIndexTest, BatchIsReadOffTheEditorThread )
{
    using Internal            = EditorAssetIndexTestInternal;
    constexpr uint32   kCount = 500;
    const AbsolutePath root   = sw::test::TestRunner::makeScratchPath( "burst" );
    const auto         makeID = []( uint32 number )
    {
        StringBuilder<constant::buffer::kMax64> assetID;
        assetID.appendFormat( "game/burst/p%#.prefab.xml", number );
        return assetID.toString();
    };
    for ( uint32 number = 0; number < kCount; ++number )
    {
        Internal::write( root, makeID( number ), "<Prefab/>\n" );
    }
    Internal::write( root, "game/burst/target.png", "png" );
    EditorAssetIndex index = Internal::scan( root );
    SW_REQUIRE_EQUAL( 0u, index.countReferrerFiles( "game/burst/target.png" ) );

    vector<string> listChangedID;
    for ( uint32 number = 0; number < kCount; ++number )
    {
        Internal::write( root, makeID( number ), "<Prefab>\n  <Sprite _texture=\"game/burst/target.png\"/>\n</Prefab>\n" );
        listChangedID.push_back( makeID( number ) );
    }

    vector<EditorAssetIndexChangeRequest> listRequest;
    vector<EditorAssetIndexChange>        listChange;
    {
        const test::ScopedFileOpenCounter counter;
        index.makeChangeRequests( listChangedID, listRequest );
        const uint32 requestOpenCount = counter.getOpenCount();
        EditorAssetIndex::readChanges( root, listRequest, listChange ); // 워커 몫(`EditorAssetIndexChangeInput::read`) — 테스트는 같은 스레드에서 돌리고 단계마다 센다
        const uint32 readOpenCount = counter.getOpenCount() - requestOpenCount;
        index.applyReadChanges( std::move( listChange ) );
        const uint32 applyOpenCount = counter.getOpenCount() - requestOpenCount - readOpenCount;
        SW_EXPECT_EQUAL( 0u, requestOpenCount );
        SW_EXPECT_EQUAL( 0u, applyOpenCount );
        SW_EXPECT_TRUE( readOpenCount >= kCount );
    }
    SW_EXPECT_EQUAL( kCount, index.countReferrerFiles( "game/burst/target.png" ) );
}

// ------------------------------------------------------------------------------
// 비용 — 합성 트리 크기별 전체 스캔과 파일 하나 바뀜(UI 스레드)의 ns. 전체 스캔은 캐시 없는 첫 스캔이다(다음부터는 훑기 캐시 `AssetScanCache`).
// 재는 법: `App --test --test-filter=EditorAssetIndexTest.ScanCostBySize` 를 Release 로 5 번 돌려 로그 `EditorAssetIndexTest.ScanCost` 의 크기별 중앙값을 본다.
// ------------------------------------------------------------------------------

/**
 * @brief [EditorAssetIndexTest] 합성 트리(1 만 · 10 만 파일, 참조 평균 4)의 전체 스캔과 파일 하나 바뀜의 ns 를 로그로 남깁니다. 시간 문턱은 두지 않는다.
 * @details 전체 스캔은 작업 관리자 없이(호출 스레드 하나) 잰다 — 에디터는 워커로 나누므로 기동 시간의 상한이다. 파일 하나 바뀜은 UI 스레드가 하는 일 그대로다.
 */
SW_TEST_CASE( EditorAssetIndexTest, ScanCostBySize, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다" )
{
    using Internal                              = EditorAssetIndexTestInternal;
    static constexpr uint32 kArrFileCount[]     = { 10000, 100000 };
    static constexpr uint32 kRefreshRepeatCount = 16;

    for ( const uint32 fileCount : kArrFileCount )
    {
        StringBuilder<constant::buffer::kMax64> folderName;
        folderName.appendFormat( "tree%#", fileCount );
        const AbsolutePath root = sw::test::TestRunner::makeScratchPath( folderName.view() );
        SW_REQUIRE_TRUE( Internal::writeTree( root, fileCount ) );

        EditorAssetIndexData       data{};
        const MonotonicNanoseconds scanStart = MonotonicClock::now();
        EditorAssetIndex::scan( root, {}, data, nullptr );
        const int64 scanNanoseconds = ( MonotonicClock::now() - scanStart ).toNanoseconds();
        SW_EXPECT_EQUAL( fileCount, data._scannedFileCount );
        SW_EXPECT_EQUAL( static_cast<size_t>( fileCount ), data._mapReferrer.size() ); // 파일마다 넷이 가리킨다

        EditorAssetIndex index;
        index.assign( std::move( data ) );
        const string changedID = Internal::makeAssetID( fileCount / 2 );
        // 바뀐 파일을 실제로 다시 읽게 한다 — 크기 · 시각이 같으면 열지 않으므로 줄 끝 공백 수를 바꿔 크기를 바꾼다.
        int64 refreshNanoseconds = 0;
        for ( uint32 repeat = 0; repeat < kRefreshRepeatCount; ++repeat )
        {
            string changedText = Internal::makeText( fileCount / 2, fileCount );
            changedText.append( repeat + 1, ' ' );
            SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( changedID ), changedText ).has_value() );
            const MonotonicNanoseconds refreshStart = MonotonicClock::now();
            index.applyChanges( root, { changedID } );
            refreshNanoseconds += ( MonotonicClock::now() - refreshStart ).toNanoseconds();
        }
        refreshNanoseconds /= kRefreshRepeatCount;
        SW_EXPECT_EQUAL( Internal::kReferencePerFile, index.countReferrerFiles( Internal::makeAssetID( fileCount / 2 - 1 ) ) );

        SW_LOG_INFO_ID( "EditorAssetIndexTest.ScanCost", "Asset index: %# files -> full scan %# ns, one changed file %# ns (UI thread)", fileCount, scanNanoseconds, refreshNanoseconds );
    }
}

SW_TEST_FILE_END()
