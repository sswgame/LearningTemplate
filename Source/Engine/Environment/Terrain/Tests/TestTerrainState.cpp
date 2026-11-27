// TerrainStateTest — 지형의 저장하지 않은 편집(높이)이 상태 스냅샷 계약(`serializeState` · `restoreState`)으로 다시 읽은 지형에 넘어가는지(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Content/Tests/ScopedScratchDomain.h"
#include "Engine/Environment/Terrain/HeightfieldAsset.h"
#include "Engine/Environment/Terrain/TerrainComponent.h"
#include "Engine/Environment/Terrain/TerrainHeightfield.h"
#include "Engine/Environment/Terrain/Tests/TerrainTestServices.h"
#include "Engine/Object/Component/ComponentStateCodec.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Serialization/Serializer/Archive.h"

using namespace sw;

namespace TerrainStateTestUtil
{
    /** @brief 해상도 — 청크 칸 기본값(32)의 청크 하나다. */
    constexpr uint32 kResolution = 33;

    /** @brief 평평한 높이장(구멍 없음)을 케이스 도메인에 쓰고 그 에셋 id 를 돌려줍니다. */
    string writeFlatHeightfield( const test::ScopedScratchDomain& domain )
    {
        HeightfieldAsset asset;
        asset._resolution = kResolution;
        asset._listHeight.assign( static_cast<size_t>( kResolution ) * kResolution, uint16{ 0 } );
        vector<uint8> bytes;
        asset.saveToMemory( bytes );
        SW_EXPECT_TRUE( FileUtil::writeFile( domain.makeDiskPath( "flat.heightfield" ), bytes.data(), static_cast<uint64>( bytes.size() ) ).has_value() );
        return test::ScopedScratchDomain::makeID( "flat.heightfield" ).str();
    }

    /** @brief @p heightfieldID 를 읽은 지형을 새 오브젝트에 붙입니다. 읽지 못하면 nullptr 입니다. */
    TerrainComponent* addTerrain( GameObjectManager& manager, const utf8* pName, const string& heightfieldID )
    {
        GameObject* pObject = manager.createGameObject( hashed_string( pName ) );
        if ( pObject == nullptr )
            return nullptr;
        TerrainComponent* pTerrain = pObject->addComponent<TerrainComponent>();
        if ( pTerrain == nullptr )
            return nullptr;
        pTerrain->setHeightfieldPath( heightfieldID );
        return pTerrain->reloadTerrain() ? pTerrain : nullptr;
    }
} // namespace TerrainStateTestUtil

/**
 * @brief [TerrainStateTest] 쓴 높이는 상태로 실려 같은 에셋을 다시 읽은 지형에 그대로 돌아온다
 * @details 모듈 리로드 · 백엔드 교체는 씬을 속성으로 복원하고 에셋을 다시 읽으므로, 저장하지 않은 높이는 이 계약으로만 넘어간다.
 *          `ComponentStateCodec::captureObject` 는 `StateIO::writeObject`(= `writeState`)로 쓰고 다시 만든 지형은 `restoreState` 로 받는다.
 */
SW_TEST_CASE( TerrainStateTest, UnsavedHeightEditsRoundTrip )
{
    namespace Util = TerrainStateTestUtil;
    const test::ScopedScratchDomain domain;
    const string                    heightfieldID = Util::writeFlatHeightfield( domain );
    const test::TerrainTestServices services;
    GameObjectManager               manager{ services.makeServices() };
    TerrainComponent*               pEdited = Util::addTerrain( manager, "Edited", heightfieldID );
    SW_REQUIRE_NOT_NULL( pEdited );
    SW_EXPECT_FALSE( pEdited->hasWrittenEdits() );

    constexpr uint32 kSampleX    = 7;
    constexpr uint32 kSampleZ    = 5;
    const size_t     sampleIndex = static_cast<size_t>( kSampleZ ) * Util::kResolution + kSampleX;
    vector<float32>  listHeight  = pEdited->getHeightfield().getHeightSamples();
    const float32    diskHeight  = listHeight[sampleIndex];
    listHeight[sampleIndex]      = diskHeight + 4.5f;
    TerrainSampleRect editedRect{};
    editedRect.include( kSampleX, kSampleZ );
    SW_REQUIRE_TRUE( pEdited->writeHeights( listHeight, editedRect ) );
    SW_REQUIRE_TRUE( pEdited->hasWrittenEdits() );

    Archive written;
    pEdited->writeState( written );
    vector<uint8> bytes( written.getData(), written.getData() + written.getSize() );

    TerrainComponent* pRestored = Util::addTerrain( manager, "Restored", heightfieldID );
    SW_REQUIRE_NOT_NULL( pRestored );
    SW_EXPECT_NEAR( diskHeight, pRestored->getHeightfield().getHeightSamples()[sampleIndex], 1.0e-4f ); // 다시 읽은 것은 디스크 값이다
    ComponentStateCodec::restoreComponent( *pRestored, std::move( bytes ) );
    SW_EXPECT_NEAR( diskHeight + 4.5f, pRestored->getHeightfield().getHeightSamples()[sampleIndex], 1.0e-4f );
    SW_EXPECT_TRUE( pRestored->getHeightfield().getHeightSamples() == pEdited->getHeightfield().getHeightSamples() );
    SW_EXPECT_TRUE( pRestored->getHeightfield().getHoleCells() == pEdited->getHeightfield().getHoleCells() );
}

namespace TerrainStateTestUtil
{
    /** @brief 샘플 열 @p column 하나를 높이 @p height 로 덮는 레이어입니다(길 한 줄을 흉내 낸다). */
    TerrainHeightLayer makeColumnLayer( const void* pSource, uint32 column, float32 height )
    {
        TerrainHeightLayer layer;
        layer._pSource = pSource;
        layer._listHeight.assign( static_cast<size_t>( kResolution ) * kResolution, 0.0f );
        layer._listWeight.assign( static_cast<size_t>( kResolution ) * kResolution, 0.0f );
        for ( uint32 sampleZ = 0; sampleZ < kResolution; ++sampleZ )
        {
            const size_t index       = static_cast<size_t>( sampleZ ) * kResolution + column;
            layer._listHeight[index] = height;
            layer._listWeight[index] = 1.0f;
            layer._rect.include( column, sampleZ );
        }
        return layer;
    }
} // namespace TerrainStateTestUtil

/**
 * @brief [TerrainStateTest] 높이 레이어는 비파괴다: 덮은 높이는 원본에 들지 않아 저장 · 다시 열기 뒤에도 원본이 그대로이고, 레이어를 옮기면 옛 자리는 원래 땅으로 돌아온다. 브러시 쓰기는 원본을 고친다
 */
SW_TEST_CASE( TerrainStateTest, HeightLayersKeepTheOriginalGround )
{
    namespace Util = TerrainStateTestUtil;
    const test::ScopedScratchDomain domain;
    const string                    heightfieldID = Util::writeFlatHeightfield( domain );
    const test::TerrainTestServices services;
    GameObjectManager               manager{ services.makeServices() };
    TerrainComponent*               pTerrain = Util::addTerrain( manager, "Layered", heightfieldID );
    SW_REQUIRE_NOT_NULL( pTerrain );
    const float32     ground          = pTerrain->getHeightfield().getHeightSamples()[0];
    const int32       source          = 0;       // 레이어를 낸 쪽의 열쇠(주소)
    constexpr float32 kSavedTolerance = 1.0e-2f; // 저장은 높이 범위를 16 비트로 양자화한다

    SW_REQUIRE_TRUE( pTerrain->setHeightLayer( Util::makeColumnLayer( &source, 4, ground + 3.0f ) ) );
    SW_EXPECT_NEAR( ground + 3.0f, pTerrain->getHeightfield().getSampleHeight( 4, 10 ), 1.0e-4f );
    SW_EXPECT_NEAR( ground, pTerrain->getBaseHeights()[static_cast<size_t>( 10 ) * Util::kResolution + 4], 1.0e-4f ); // 원본은 그대로
    SW_EXPECT_LOG( "TerrainComponent.HeightLayerDoesNotFit" );
    SW_EXPECT_FALSE( pTerrain->setHeightLayer( TerrainHeightLayer{} ) ); // 크기가 맞지 않는다

    // 브러시 쓰기(원본)는 레이어 아래로 들어간다 — 덮인 자리는 레이어 높이 그대로다.
    vector<float32> listBase                                    = pTerrain->getBaseHeights();
    listBase[static_cast<size_t>( 10 ) * Util::kResolution + 4] = ground + 1.0f;
    listBase[static_cast<size_t>( 10 ) * Util::kResolution + 6] = ground + 1.0f;
    TerrainSampleRect brushRect{};
    brushRect.include( 4, 10 );
    brushRect.include( 6, 10 );
    SW_REQUIRE_TRUE( pTerrain->writeHeights( listBase, brushRect ) );
    SW_EXPECT_NEAR( ground + 3.0f, pTerrain->getHeightfield().getSampleHeight( 4, 10 ), 1.0e-4f );
    SW_EXPECT_NEAR( ground + 1.0f, pTerrain->getHeightfield().getSampleHeight( 6, 10 ), 1.0e-4f );

    // 저장은 원본만 싣는다 — 다시 연 지형에는 레이어 높이가 없고, 낸 쪽이 다시 넣으면 같은 땅이다.
    HeightfieldAsset saved;
    pTerrain->makeBaseHeightfieldAsset( saved );
    vector<uint8> bytes;
    saved.saveToMemory( bytes );
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "saved.heightfield" ), bytes.data(), static_cast<uint64>( bytes.size() ) ).has_value() );
    TerrainComponent* pReopened = Util::addTerrain( manager, "Reopened", test::ScopedScratchDomain::makeID( "saved.heightfield" ).str() );
    SW_REQUIRE_NOT_NULL( pReopened );
    SW_EXPECT_NEAR( ground, pReopened->getHeightfield().getSampleHeight( 4, 3 ), kSavedTolerance );
    SW_EXPECT_NEAR( ground + 1.0f, pReopened->getHeightfield().getSampleHeight( 6, 10 ), kSavedTolerance );
    SW_REQUIRE_TRUE( pReopened->setHeightLayer( Util::makeColumnLayer( &source, 4, ground + 3.0f ) ) );
    SW_EXPECT_NEAR( ground + 3.0f, pReopened->getHeightfield().getSampleHeight( 4, 3 ), kSavedTolerance );

    // 레이어를 옆 열로 옮기면 옛 열은 원래 땅(브러시로 올린 샘플 포함)으로 돌아온다.
    SW_REQUIRE_TRUE( pReopened->setHeightLayer( Util::makeColumnLayer( &source, 20, ground + 3.0f ) ) );
    SW_EXPECT_NEAR( ground, pReopened->getHeightfield().getSampleHeight( 4, 3 ), kSavedTolerance );
    SW_EXPECT_NEAR( ground + 1.0f, pReopened->getHeightfield().getSampleHeight( 4, 10 ), kSavedTolerance );
    SW_EXPECT_NEAR( ground + 3.0f, pReopened->getHeightfield().getSampleHeight( 20, 3 ), kSavedTolerance );
    SW_EXPECT_EQUAL( size_t( 1 ), pReopened->getHeightLayers().size() );

    SW_EXPECT_TRUE( pReopened->removeHeightLayer( &source ) );
    SW_EXPECT_NEAR( ground, pReopened->getHeightfield().getSampleHeight( 20, 3 ), kSavedTolerance );
    SW_EXPECT_FALSE( pReopened->removeHeightLayer( &source ) );
    // 레이어가 없으면 원본 사본을 들지 않는다. 원본은 높이장 그 자체다(배포 지형이 높이를 두 벌 들지 않는다).
    SW_EXPECT_TRUE( pReopened->getBaseHeights().data() == pReopened->getHeightfield().getHeightSamples().data() );
    SW_EXPECT_NEAR( ground + 1.0f, pReopened->getBaseHeights()[static_cast<size_t>( 10 ) * Util::kResolution + 6], kSavedTolerance );
}

/**
 * @brief [TerrainStateTest] 길이 다른 지형으로 옮겨 가면 새 지형을 뺀 모든 지형에서 그 길의 레이어가 빠져 옛 지형은 원래 땅이다. 다른 낸 쪽의 레이어는 남는다
 */
SW_TEST_CASE( TerrainStateTest, HeightLayerLeavesTheTerrainItMovedOff )
{
    namespace Util = TerrainStateTestUtil;
    const test::ScopedScratchDomain domain;
    const string                    heightfieldID = Util::writeFlatHeightfield( domain );
    const test::TerrainTestServices services;
    GameObjectManager               manager{ services.makeServices() };
    TerrainComponent*               pOld = Util::addTerrain( manager, "Old", heightfieldID );
    TerrainComponent*               pNew = Util::addTerrain( manager, "New", heightfieldID );
    SW_REQUIRE_NOT_NULL( pOld );
    SW_REQUIRE_NOT_NULL( pNew );
    const float32 ground = pOld->getHeightfield().getSampleHeight( 4, 3 );
    const int32   road   = 0;
    const int32   other  = 0;
    SW_REQUIRE_TRUE( pOld->setHeightLayer( Util::makeColumnLayer( &road, 4, ground + 3.0f ) ) );
    SW_REQUIRE_TRUE( pOld->setHeightLayer( Util::makeColumnLayer( &other, 8, ground + 2.0f ) ) );
    SW_REQUIRE_TRUE( pNew->setHeightLayer( Util::makeColumnLayer( &road, 4, ground + 3.0f ) ) );

    SW_EXPECT_EQUAL( 1u, TerrainComponent::removeHeightLayerExcept( manager, &road, pNew ) );
    SW_EXPECT_NEAR( ground, pOld->getHeightfield().getSampleHeight( 4, 3 ), 1.0e-4f );
    SW_EXPECT_NEAR( ground + 2.0f, pOld->getHeightfield().getSampleHeight( 8, 3 ), 1.0e-4f ); // 다른 낸 쪽은 그대로
    SW_EXPECT_NEAR( ground + 3.0f, pNew->getHeightfield().getSampleHeight( 4, 3 ), 1.0e-4f );
    SW_EXPECT_EQUAL( 1u, TerrainComponent::removeHeightLayerExcept( manager, &road, nullptr ) ); // 등록 해제: 모든 지형에서
    SW_EXPECT_NEAR( ground, pNew->getHeightfield().getSampleHeight( 4, 3 ), 1.0e-4f );
}
