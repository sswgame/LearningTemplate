// EditorAssetClassifierTest — 빠른 열기 · 에셋 선택기 목록: 에디터 에셋 색인이 콘텐츠 뿌리 셋 전부를 들어 산출물 자리가 바뀌어도 메시 · 텍스처가 목록에 남는다(nogpu).
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"

#include "Editor/Common/Asset/EditorAssetIndex.h"
#include "Editor/Common/Commands/Asset/EditorAssetClassifier.h"

#include "Engine/Content/AssetPaths.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;
using namespace sw::editor;

/**
 * @brief [EditorAssetClassifierTest] 색인은 콘텐츠 루트 · 원본 · 파생 뿌리를 모두 든다. 지금 배치(산출물이 콘텐츠 루트)와 이전 뒤 배치(파생 뿌리)의 메시 · 텍스처가 목록(`classifyAsset`)에 나오고,
 *        원본은 색인에는 있되 목록에는 나오지 않는다. 임포트가 새로 쓴 산출물 하나도 그 id(`imported/…`)로 색인에 들어간다
 */
SW_TEST_CASE( EditorAssetClassifierTest, OutputsStayListedInBothLayouts )
{
    const AbsolutePath contentRoot = sw::test::makeScratchPath( "rootset" ).join( constant::path::kContentFolder );
    const auto         writeAsset  = [&contentRoot]( string_view assetID ) // 디스크 자리는 뿌리 표의 규칙 하나로 잇는다(폴더 이름을 적지 않는다)
    { SW_EXPECT_TRUE( FileUtil::writeFile( AssetPaths::joinContentPath( contentRoot, assetID ), "bytes" ).has_value() ); };
    writeAsset( "game/x/models/old.mesh" );  // 지금 배치
    writeAsset( "game/x/textures/old.dds" ); // 지금 배치
    writeAsset( "imported/game/x/models/crate.mesh" );
    writeAsset( "imported/game/x/textures/brick.dds" );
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
        if ( EditorAssetClassifier::classifyAsset( displayPath, entry ) )
            listListed.push_back( entry._path );
    }
    SW_EXPECT_TRUE( index.containsFile( "raw/game/x/models/crate.glb" ) ); // 원본도 참조 역색인에는 든다
    SW_EXPECT_TRUE( VectorUtil::contains( listListed, string( "game/x/models/old.mesh" ) ) );
    SW_EXPECT_TRUE( VectorUtil::contains( listListed, string( "game/x/textures/old.dds" ) ) );
    SW_EXPECT_TRUE( VectorUtil::contains( listListed, string( "imported/game/x/models/crate.mesh" ) ) );
    SW_EXPECT_TRUE( VectorUtil::contains( listListed, string( "imported/game/x/textures/brick.dds" ) ) );
    SW_EXPECT_FALSE( VectorUtil::contains( listListed, string( "raw/game/x/models/crate.glb" ) ) );
    SW_EXPECT_FALSE( VectorUtil::contains( listListed, string( "raw/game/x/textures/brick.png" ) ) );

    writeAsset( "imported/game/x/models/barrel.mesh" );
    index.applyChanges( contentRoot, { "imported/game/x/models/barrel.mesh" } );
    SW_EXPECT_TRUE( index.containsFile( "imported/game/x/models/barrel.mesh" ) );
}
