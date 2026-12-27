#include "pch.h"

#include "Editor/Panels/Asset/Animation/Model/AnimationGraphLayerEditModel.h"

#include "Engine/Animation/Graph/AnimationGraphAsset.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAnimationGraphLayerEditModel )

using namespace sw;
using namespace sw::editor;

SW_TEST_CASE( AnimationGraphLayerEditModelTest, NewItemsGetUniqueNames )
{
    AnimationGraphAsset graph;
    SW_EXPECT_EQUAL( 0, AnimationGraphLayerEditModel::addLayer( graph ) );
    SW_EXPECT_EQUAL( 1, AnimationGraphLayerEditModel::addLayer( graph ) );
    SW_EXPECT_TRUE( graph._listLayer[0]._name == hashed_string( "Layer" ) );
    SW_EXPECT_TRUE( graph._listLayer[1]._name == hashed_string( "Layer2" ) );
    SW_EXPECT_EQUAL( 0, AnimationGraphLayerEditModel::addMask( graph, hashed_string{} ) );
    SW_EXPECT_EQUAL( 1, AnimationGraphLayerEditModel::addMask( graph, hashed_string{} ) );
    SW_EXPECT_TRUE( graph._listBoneMask[1]._name == hashed_string( "Mask2" ) );
}

SW_TEST_CASE( AnimationGraphLayerEditModelTest, MoveStopsAtTheEnds )
{
    AnimationGraphAsset graph;
    (void)AnimationGraphLayerEditModel::addLayer( graph );
    (void)AnimationGraphLayerEditModel::addLayer( graph );
    SW_EXPECT_EQUAL( 0, AnimationGraphLayerEditModel::moveLayer( graph, 0, -1 ) );
    SW_EXPECT_EQUAL( 1, AnimationGraphLayerEditModel::moveLayer( graph, 0, 1 ) );
    SW_EXPECT_TRUE( graph._listLayer[1]._name == hashed_string( "Layer" ) );
    SW_EXPECT_EQUAL( 1, AnimationGraphLayerEditModel::moveLayer( graph, 1, 1 ) );
}

// 레이어가 쓰는 마스크를 지우면 저장한 그래프가 로드 오류가 된다.
SW_TEST_CASE( AnimationGraphLayerEditModelTest, MaskInUseIsNotRemoved )
{
    AnimationGraphAsset graph;
    (void)AnimationGraphLayerEditModel::addMask( graph, hashed_string{} );
    (void)AnimationGraphLayerEditModel::addLayer( graph );
    graph._listLayer[0]._maskName = graph._listBoneMask[0]._name;
    SW_EXPECT_FALSE( AnimationGraphLayerEditModel::removeMask( graph, 0 ) );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( graph._listBoneMask.size() ) );
    graph._listLayer[0]._maskName = hashed_string{};
    SW_EXPECT_TRUE( AnimationGraphLayerEditModel::removeMask( graph, 0 ) );
    SW_EXPECT_FALSE( AnimationGraphLayerEditModel::removeMask( graph, 0 ) );
}

// 마스크 이름이 레이어의 참조라, 이름을 바꾸면 그 마스크를 쓰던 레이어도 따라간다. 빈 이름 · 다른 마스크의 이름은 거절한다.
SW_TEST_CASE( AnimationGraphLayerEditModelTest, MaskRenameFollowsTheLayers )
{
    SW_EXPECT_LOG( "AnimationGraphLayers.BoneMaskNameEmpty" );
    AnimationGraphAsset graph;
    (void)AnimationGraphLayerEditModel::addMask( graph, hashed_string{} );
    (void)AnimationGraphLayerEditModel::addMask( graph, hashed_string{} );
    (void)AnimationGraphLayerEditModel::addLayer( graph );
    graph._listLayer[0]._maskName = graph._listBoneMask[0]._name;
    SW_EXPECT_TRUE( AnimationGraphLayerEditModel::renameMask( graph, graph._listBoneMask[0], hashed_string( "UpperBody" ) ) );
    SW_EXPECT_TRUE( graph._listLayer[0]._maskName == hashed_string( "UpperBody" ) );
    SW_EXPECT_FALSE( AnimationGraphLayerEditModel::renameMask( graph, graph._listBoneMask[0], graph._listBoneMask[1]._name ) );
    SW_EXPECT_FALSE( AnimationGraphLayerEditModel::renameMask( graph, graph._listBoneMask[0], hashed_string{} ) );
    SW_EXPECT_TRUE( graph._listBoneMask[0]._name == hashed_string( "UpperBody" ) );

    SW_EXPECT_TRUE( AnimationGraphLayerEditModel::removeLayer( graph, 0 ) );
    SW_EXPECT_FALSE( AnimationGraphLayerEditModel::removeLayer( graph, 0 ) );
}

// 항목이 빈 마스크(Undo 로 되살린 깨진 마스크)에서 마지막 항목을 베끼면 정의되지 않은 동작이다.
SW_TEST_CASE( AnimationGraphLayerEditModelTest, AddEntryToEmptyMaskStartsWithTheRootBone )
{
    const hashed_string  rootBone( "pelvis" );
    AnimationBoneMaskDef mask;
    AnimationGraphLayerEditModel::addMaskEntry( mask, rootBone );
    SW_REQUIRE_EQUAL( size_t{ 1 }, mask._listEntry.size() );
    SW_EXPECT_TRUE( mask._listEntry[0]._bone == rootBone );
    mask._listEntry[0]._weight = 0.25f;
    AnimationGraphLayerEditModel::addMaskEntry( mask, rootBone );
    SW_REQUIRE_EQUAL( size_t{ 2 }, mask._listEntry.size() );
    SW_EXPECT_NEAR( 0.25f, mask._listEntry[1]._weight, 1e-6f );
}

// 스켈레톤 · 클립 상태가 없어도 이름은 비지 않는다. 빈 이름이면 저장 · 되돌리기 글이 읽히지 않는다.
SW_TEST_CASE( AnimationGraphLayerEditModelTest, NewItemsWithoutASourceStillHaveNames )
{
    AnimationGraphAsset graph;
    (void)AnimationGraphLayerEditModel::addMask( graph, hashed_string{} );
    (void)AnimationGraphLayerEditModel::addLayer( graph );
    SW_REQUIRE_EQUAL( size_t{ 1 }, graph._listBoneMask[0]._listEntry.size() );
    SW_EXPECT_FALSE( graph._listBoneMask[0]._listEntry[0]._bone.empty() );
    SW_EXPECT_FALSE( graph._listLayer[0]._clipName.empty() );
}

SW_TEST_CASE( AnimationGraphLayerEditModelTest, EmptyPresetEmbedsTheEntries )
{
    AnimationBoneMaskDef mask;
    mask._filePath = "x.bonemask.xml";
    SW_EXPECT_TRUE( AnimationGraphLayerEditModel::applyMaskPreset( mask, "" ) == BoneMaskPresetResult::Embedded );
    SW_EXPECT_TRUE( mask._filePath.empty() );
}

SW_TEST_FILE_END()
