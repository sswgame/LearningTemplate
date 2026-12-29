// TerrainSaveTest — 지형 저장(`TerrainBrushViewModel::saveTerrain`)이 지형이 읽은 뒤 밖에서 바뀐 높이장 · 가중치를 말없이 덮지 않는지(nogpu).
#include "pch.h"
#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다

#include "Core/File/FileUtil.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Viewport/Model/Gizmo/TerrainBrushViewModel.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/World/Environment/Terrain/HeightfieldAsset.h"
#include "Engine/World/Environment/Terrain/LayerWeightsAsset.h"
#include "Engine/World/Environment/Terrain/TerrainComponent.h"
#include "Engine/World/Environment/Terrain/TerrainHeightfield.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/File/ScopedRefusedWrite.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/World/Environment/Terrain/TerrainComponentTestAccess.h"
#include "Unit/Engine/World/Environment/Terrain/TerrainTestServices.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestTerrainSave )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct TerrainBrushViewModelTestAccess @brief `TerrainBrushViewModel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TerrainBrushViewModelTestAccess
    {
        static constexpr const utf8* kSaveTerrain = "saveTerrain";

        static bool saveTerrain( AssetWriter& writer, TerrainComponent& terrain ) { return test::ReflectedMethod<bool( AssetWriter&, TerrainComponent& )>::callStatic<TerrainBrushViewModel>( kSaveTerrain, writer, terrain ); }
    };

    struct TerrainSaveTestInternal
    {
        static constexpr uint32      kResolution      = 33; ///< 청크 칸 기본값(32)의 청크 하나다
        static constexpr const utf8* kHeightfieldFile = "flat.heightfield";
        static constexpr const utf8* kWeightsFile     = "flat.layerweights";

        /** @brief @p heightfieldID · @p weightsID(비면 없음)를 읽은 지형을 새 오브젝트에 붙입니다. 읽지 못하면 nullptr 입니다. */
        static TerrainComponent* addTerrain( GameObjectManager& manager, const string& heightfieldID, const string& weightsID )
        {
            GameObject* const       pObject  = manager.createGameObject( hashed_string( "Terrain" ) );
            TerrainComponent* const pTerrain = pObject != nullptr ? pObject->addComponent<TerrainComponent>() : nullptr;
            if ( pTerrain == nullptr )
                return nullptr;
            pTerrain->setHeightfieldPath( heightfieldID );
            pTerrain->setLayerWeightsPath( weightsID );
            return TerrainComponentTestAccess::reloadTerrain( *pTerrain ) ? pTerrain : nullptr;
        }

        /** @brief 샘플 하나를 @p delta 만큼 올립니다. */
        static bool raiseSample( TerrainComponent& terrain, float32 delta )
        {
            vector<float32> listHeight = terrain.getBaseHeights();
            listHeight[static_cast<size_t>( 5 ) * kResolution + 7] += delta;
            TerrainSampleRect rect{};
            rect.include( 7, 5 );
            return terrain.writeHeights( listHeight, rect );
        }

        /** @brief 밖의 도구가 다시 뽑은 높이장 흉내입니다 — 모든 샘플이 @p height 인 파일로 바꾸고 그 바이트를 돌려줍니다. */
        static vector<uint8> replaceHeightfieldFile( const AbsolutePath& path, uint16 height )
        {
            HeightfieldAsset asset;
            asset._resolution = kResolution;
            asset._listHeight.assign( static_cast<size_t>( kResolution ) * kResolution, height );
            vector<uint8> bytes;
            asset.saveToMemory( bytes );
            SW_EXPECT_TRUE( FileUtil::writeFile( path, bytes ).has_value() );
            return bytes;
        }

        /** @brief 2 x 2 텍셀이 모두 레이어 @p layer 인 가중치 파일을 쓰고 그 바이트를 돌려줍니다. */
        static vector<uint8> writeWeightsFile( const AbsolutePath& path, uint32 layer )
        {
            LayerWeightsAsset asset;
            asset._width  = 2;
            asset._height = 2;
            asset._bytes.assign( static_cast<size_t>( 4 ) * SurfaceLayerWeights::kLayerCount, uint8{ 0 } );
            for ( size_t texel = 0; texel < 4; ++texel )
            {
                asset._bytes[texel * SurfaceLayerWeights::kLayerCount + layer] = 255;
            }
            vector<uint8> bytes;
            asset.saveToMemory( bytes );
            SW_EXPECT_TRUE( FileUtil::writeFile( path, bytes ).has_value() );
            return bytes;
        }

        static vector<uint8> readBytes( const AbsolutePath& path )
        {
            vector<uint8> bytes;
            SW_EXPECT_TRUE( FileUtil::readFile( path, bytes ).has_value() );
            return bytes;
        }
    };
} // namespace

/** @brief [TerrainSaveTest] 읽은 뒤 첫 편집 전에 밖에서 바뀐 높이장도 첫 저장이 거절하고 파일을 둔다. 다시 저장하면 덮는다 */
SW_TEST_CASE( TerrainSaveTest, OutsideChangeBeforeTheFirstEditIsRefusedOnce )
{
    using Internal = TerrainSaveTestInternal;
    const test::ScopedScratchDomain domain;
    const string                    heightfieldID = test::TerrainTestUtil::writeFlatHeightfield( domain, Internal::kResolution, Internal::kHeightfieldFile );
    const AbsolutePath              path          = domain.makeDiskPath( Internal::kHeightfieldFile );
    const test::TerrainTestServices services;
    GameObjectManager               manager{ services.makeServices() };
    TerrainComponent* const         pTerrain = Internal::addTerrain( manager, heightfieldID, string{} );
    SW_REQUIRE_NOT_NULL( pTerrain );

    const vector<uint8> outside = Internal::replaceHeightfieldFile( path, 1000 );
    SW_REQUIRE_TRUE( Internal::raiseSample( *pTerrain, 4.5f ) );

    AssetWriter writer{ AssetWriteBaseline::Captured };
    SW_EXPECT_LOG( "AssetWriter.ChangedOnDisk" );
    SW_EXPECT_FALSE( TerrainBrushViewModelTestAccess::saveTerrain( writer, *pTerrain ) );
    SW_EXPECT_TRUE( Internal::readBytes( path ) == outside );
    SW_EXPECT_TRUE( TerrainBrushViewModelTestAccess::saveTerrain( writer, *pTerrain ) );
    SW_EXPECT_FALSE( Internal::readBytes( path ) == outside );
}

/** @brief [TerrainSaveTest] 저장하지 않은 편집을 상태로 되돌린 지형(모듈 리로드 · 플레이 복원)은 편집이 나온 파일을 기준으로 지킨다 — 다시 읽은 파일이 기준이 되면 바깥 변경을 덮는다 */
SW_TEST_CASE( TerrainSaveTest, RestoredEditsKeepTheirOwnBaseline )
{
    using Internal = TerrainSaveTestInternal;
    const test::ScopedScratchDomain domain;
    const string                    heightfieldID = test::TerrainTestUtil::writeFlatHeightfield( domain, Internal::kResolution, Internal::kHeightfieldFile );
    const AbsolutePath              path          = domain.makeDiskPath( Internal::kHeightfieldFile );
    const test::TerrainTestServices services;
    GameObjectManager               manager{ services.makeServices() };
    TerrainComponent* const         pTerrain = Internal::addTerrain( manager, heightfieldID, string{} );
    SW_REQUIRE_NOT_NULL( pTerrain );
    SW_REQUIRE_TRUE( Internal::raiseSample( *pTerrain, 4.5f ) );

    const vector<uint8> outside = Internal::replaceHeightfieldFile( path, 1000 );
    Archive             written;
    pTerrain->writeState( written );
    SW_REQUIRE_TRUE( TerrainComponentTestAccess::reloadTerrain( *pTerrain ) );
    ComponentStateCodec::restoreComponent( *pTerrain, vector<uint8>( written.getData(), written.getData() + written.getSize() ) );

    AssetWriter writer{ AssetWriteBaseline::Captured };
    SW_EXPECT_LOG( "AssetWriter.ChangedOnDisk" );
    SW_EXPECT_FALSE( TerrainBrushViewModelTestAccess::saveTerrain( writer, *pTerrain ) );
    SW_EXPECT_TRUE( Internal::readBytes( path ) == outside );
}

/** @brief [TerrainSaveTest] 가중치만 밖에서 바뀌어도 높이장까지 쓰지 않는다(한 벌). 다시 저장하면 둘 다 쓴다 */
SW_TEST_CASE( TerrainSaveTest, ChangedWeightsKeepBothFiles )
{
    using Internal = TerrainSaveTestInternal;
    const test::ScopedScratchDomain domain;
    const string                    heightfieldID   = test::TerrainTestUtil::writeFlatHeightfield( domain, Internal::kResolution, Internal::kHeightfieldFile );
    const AbsolutePath              heightfieldPath = domain.makeDiskPath( Internal::kHeightfieldFile );
    const AbsolutePath              weightsPath     = domain.makeDiskPath( Internal::kWeightsFile );
    const vector<uint8>             loadedWeights   = Internal::writeWeightsFile( weightsPath, 0 );
    const test::TerrainTestServices services;
    GameObjectManager               manager{ services.makeServices() };
    TerrainComponent* const         pTerrain = Internal::addTerrain( manager, heightfieldID, test::ScopedScratchDomain::makeID( Internal::kWeightsFile ).str() );
    SW_REQUIRE_NOT_NULL( pTerrain );
    SW_REQUIRE_TRUE( Internal::raiseSample( *pTerrain, 4.5f ) );

    const vector<uint8> heightfieldBefore = Internal::readBytes( heightfieldPath );
    const vector<uint8> outside           = Internal::writeWeightsFile( weightsPath, 1 );
    AssetWriter         writer{ AssetWriteBaseline::Captured };
    SW_EXPECT_LOG( "AssetWriter.ChangedOnDisk" );
    SW_EXPECT_FALSE( TerrainBrushViewModelTestAccess::saveTerrain( writer, *pTerrain ) );
    SW_EXPECT_TRUE( Internal::readBytes( heightfieldPath ) == heightfieldBefore );
    SW_EXPECT_TRUE( Internal::readBytes( weightsPath ) == outside );

    SW_EXPECT_TRUE( TerrainBrushViewModelTestAccess::saveTerrain( writer, *pTerrain ) );
    SW_EXPECT_FALSE( Internal::readBytes( heightfieldPath ) == heightfieldBefore );
    SW_EXPECT_TRUE( Internal::readBytes( weightsPath ) == loadedWeights );
}

/** @brief [TerrainSaveTest] 높이장을 쓴 뒤 가중치 쓰기가 지면 높이장도 되돌리고 지형의 기준은 그대로다 — 다시 저장하면 거절 없이 둘 다 쓴다 */
SW_TEST_CASE( TerrainSaveTest, FailedWeightsWriteRollsBackTheHeightfield )
{
    using Internal = TerrainSaveTestInternal;
    const test::ScopedScratchDomain domain;
    const string                    heightfieldID   = test::TerrainTestUtil::writeFlatHeightfield( domain, Internal::kResolution, Internal::kHeightfieldFile );
    const AbsolutePath              heightfieldPath = domain.makeDiskPath( Internal::kHeightfieldFile );
    const AbsolutePath              weightsPath     = domain.makeDiskPath( Internal::kWeightsFile );
    const vector<uint8>             loadedWeights   = Internal::writeWeightsFile( weightsPath, 0 );
    const test::TerrainTestServices services;
    GameObjectManager               manager{ services.makeServices() };
    TerrainComponent* const         pTerrain = Internal::addTerrain( manager, heightfieldID, test::ScopedScratchDomain::makeID( Internal::kWeightsFile ).str() );
    SW_REQUIRE_NOT_NULL( pTerrain );
    SW_REQUIRE_TRUE( Internal::raiseSample( *pTerrain, 4.5f ) );

    // 거절 도우미는 되돌리기가 그 경로를 지우는 것도 막는다 — 읽은 뒤 지워진 파일을 다시 만드는 자리로 진다.
    SW_REQUIRE_TRUE( FileUtil::removeFile( weightsPath ).has_value() );
    const vector<uint8> heightfieldBefore = Internal::readBytes( heightfieldPath );
    AssetWriter         writer{ AssetWriteBaseline::Captured };
    {
        const test::ScopedRefusedWrite refused{ weightsPath.str() };
        SW_EXPECT_LOG( "File.WriteRefused" );
        SW_EXPECT_LOG( "EditorFileTransaction.WriteFailed" );
        SW_EXPECT_LOG( "TerrainBrushTool.TerrainSaveRolledBack" );
        SW_EXPECT_FALSE( TerrainBrushViewModelTestAccess::saveTerrain( writer, *pTerrain ) );
    }
    SW_EXPECT_TRUE( Internal::readBytes( heightfieldPath ) == heightfieldBefore );
    SW_EXPECT_FALSE( FileUtil::exists( weightsPath ) );

    SW_EXPECT_TRUE( TerrainBrushViewModelTestAccess::saveTerrain( writer, *pTerrain ) );
    SW_EXPECT_FALSE( Internal::readBytes( heightfieldPath ) == heightfieldBefore );
    SW_EXPECT_TRUE( Internal::readBytes( weightsPath ) == loadedWeights );
}

/** @brief [TerrainSaveTest] 저장한 내용이 지형의 새 기준이다 — 다시 고쳐 저장해도, 새 쓰기 문(에디터 모듈 리로드 뒤)으로 저장해도 거절하지 않는다 */
SW_TEST_CASE( TerrainSaveTest, OwnSaveBecomesTheBaseline )
{
    using Internal = TerrainSaveTestInternal;
    const test::ScopedScratchDomain domain;
    const string                    heightfieldID = test::TerrainTestUtil::writeFlatHeightfield( domain, Internal::kResolution, Internal::kHeightfieldFile );
    const test::TerrainTestServices services;
    GameObjectManager               manager{ services.makeServices() };
    TerrainComponent* const         pTerrain = Internal::addTerrain( manager, heightfieldID, string{} );
    SW_REQUIRE_NOT_NULL( pTerrain );

    AssetWriter writer{ AssetWriteBaseline::Captured };
    SW_REQUIRE_TRUE( Internal::raiseSample( *pTerrain, 4.5f ) );
    SW_EXPECT_TRUE( TerrainBrushViewModelTestAccess::saveTerrain( writer, *pTerrain ) );
    SW_REQUIRE_TRUE( Internal::raiseSample( *pTerrain, 2.0f ) );
    SW_EXPECT_TRUE( TerrainBrushViewModelTestAccess::saveTerrain( writer, *pTerrain ) );

    AssetWriter reloadedWriter{ AssetWriteBaseline::Captured };
    SW_REQUIRE_TRUE( Internal::raiseSample( *pTerrain, 1.0f ) );
    SW_EXPECT_TRUE( TerrainBrushViewModelTestAccess::saveTerrain( reloadedWriter, *pTerrain ) );
}

SW_TEST_FILE_END()
