// TerrainStateTest — 지형의 저장하지 않은 편집(높이)이 상태 스냅샷 계약(`serializeState` · `restoreState`)으로 다시 읽은 지형에 넘어가는지(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Engine/Environment/Terrain/HeightfieldAsset.h"
#include "Engine/Environment/Terrain/TerrainComponent.h"
#include "Engine/Environment/Terrain/TerrainHeightfield.h"
#include "Engine/Object/Component/ComponentStateCodec.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Serialization/Serializer/Archive.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Environment/Terrain/TerrainTestServices.h"

SW_TEST_FILE_BEGIN( TestTerrainState )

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
 * @brief [TerrainStateTest] 지형 편집 서명은 지운 지형 자리에 같은 세대의 새 지형이 서도 바뀐다(폴리지가 지형을 따라가는 신호, `FoliageTerrainFollowerSubsystem`)
 * @details 변이: 컴포넌트 주소로 접으면 풀이 같은 칸을 다시 내줄 때 두 서명이 같아 진다.
 */
SW_TEST_CASE( TerrainStateTest, EditSignatureSeesAReplacedTerrain )
{
    namespace Util = TerrainStateTestUtil;
    const test::ScopedScratchDomain domain;
    const string                    heightfieldID = Util::writeFlatHeightfield( domain );
    const test::TerrainTestServices services;
    GameObjectManager               manager{ services.makeServices() };
    TerrainComponent*               pFirst = Util::addTerrain( manager, "First", heightfieldID );
    SW_REQUIRE_NOT_NULL( pFirst );
    const uint64 before = TerrainComponent::computeSceneEditSignature( manager );
    SW_EXPECT_EQUAL( before, TerrainComponent::computeSceneEditSignature( manager ) ); // 바뀐 것이 없으면 같다
    const uint32 generation = pFirst->getHeightfieldGeneration();

    manager.destroyComponent( pFirst );
    manager.processDeferredDestruction();
    const TerrainComponent* pSecond = Util::addTerrain( manager, "Second", heightfieldID );
    SW_REQUIRE_NOT_NULL( pSecond );
    SW_EXPECT_EQUAL( generation, pSecond->getHeightfieldGeneration() );
    SW_EXPECT_TRUE( before != TerrainComponent::computeSceneEditSignature( manager ) );
}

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

SW_TEST_FILE_END()
