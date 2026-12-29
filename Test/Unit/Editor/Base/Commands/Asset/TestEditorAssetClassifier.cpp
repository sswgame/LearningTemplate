// EditorAssetClassifierTest — 빠른 열기 · 에셋 선택기 목록: 에디터 에셋 색인은 콘텐츠 · 원본 뿌리를 함께 들고, 목록에는 산출물(메시 · 텍스처)만 나온다(nogpu).
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"

#include "Editor/Base/Asset/EditorAssetIndex.h"
#include "Editor/Base/Commands/Asset/EditorAssetClassifier.h"

#include "Engine/Data/Content/AssetPaths.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Base/Asset/EditorAssetIndexTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestEditorAssetClassifier )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorAssetClassifierTestAccess @brief `EditorAssetClassifier` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorAssetClassifierTestAccess
    {
        static constexpr const utf8* kClassifyAsset = "classifyAsset";

        static bool classifyAsset( string_view displayID, EditorAssetIndexEntry& outEntry ) { return test::ReflectedMethod<bool( string_view, EditorAssetIndexEntry& )>::callStatic<EditorAssetClassifier>( kClassifyAsset, displayID, outEntry ); }
    };
} // namespace

/**
 * @brief [EditorAssetClassifierTest] 색인은 콘텐츠 루트와 원본 뿌리를 함께 든다. 콘텐츠의 산출물(메시 · 텍스처)은 목록(`classifyAsset`)에 나오고,
 *        원본은 색인에는 있되 목록에는 나오지 않는다. 임포트가 새로 쓴 산출물 하나도 그 콘텐츠 id 로 색인에 들어간다
 */
SW_TEST_CASE( EditorAssetClassifierTest, OutputsAreListedAndSourcesAreNot )
{
    const AbsolutePath contentRoot = sw::test::TestRunner::makeScratchPath( "rootset" ).join( constant::path::kContentFolder );
    const auto         writeAsset  = [&contentRoot]( string_view assetID ) // 디스크 자리는 뿌리 표의 규칙 하나로 잇는다(폴더 이름을 적지 않는다)
    { SW_EXPECT_TRUE( FileUtil::writeFile( AssetPaths::joinContentPath( contentRoot, assetID ), "bytes" ).has_value() ); };
    writeAsset( "game/x/models/crate.mesh" );
    writeAsset( "game/x/textures/brick.dds" );
    writeAsset( "raw/game/x/models/crate.glb" );
    writeAsset( "raw/game/x/textures/brick.png" );

    EditorAssetIndexData data{};
    EditorAssetIndex::scan( contentRoot, {}, data, nullptr );
    EditorAssetIndex index;
    index.assign( std::move( data ) );
    vector<string> listDisplayPath;
    index.collectDisplayPaths( listDisplayPath );
    vector<string> listListed;
    for ( const string& displayPath : listDisplayPath )
    {
        EditorAssetIndexEntry entry{};
        if ( EditorAssetClassifierTestAccess::classifyAsset( displayPath, entry ) )
            listListed.push_back( entry._path );
    }
    SW_EXPECT_TRUE( EditorAssetIndexTestAccess::containsFile( index, "raw/game/x/models/crate.glb" ) ); // 원본도 참조 역색인에는 든다
    SW_EXPECT_TRUE( VectorUtil::contains( listListed, string( "game/x/models/crate.mesh" ) ) );
    SW_EXPECT_TRUE( VectorUtil::contains( listListed, string( "game/x/textures/brick.dds" ) ) );
    SW_EXPECT_FALSE( VectorUtil::contains( listListed, string( "raw/game/x/models/crate.glb" ) ) );
    SW_EXPECT_FALSE( VectorUtil::contains( listListed, string( "raw/game/x/textures/brick.png" ) ) );

    writeAsset( "game/x/models/barrel.mesh" );
    index.applyChanges( contentRoot, { "game/x/models/barrel.mesh" } );
    SW_EXPECT_TRUE( EditorAssetIndexTestAccess::containsFile( index, "game/x/models/barrel.mesh" ) );
}

SW_TEST_FILE_END()
