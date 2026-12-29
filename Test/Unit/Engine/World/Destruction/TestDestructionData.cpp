#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/World/Destruction/DestructionDamageEvent.h"
#include "Engine/World/Destruction/DestructionProfile.h"
#include "Engine/World/Destruction/Fracture/FractureAsset.h"
#include "Engine/World/Destruction/Fracture/FractureGraph.h"
#include "Engine/World/Destruction/Fracture/FractureSettings.h"
#include "Engine/World/Destruction/Fracture/PolygonFractureUtil.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestDestructionData )

using namespace sw;

namespace
{
    /** @brief x 축에 놓인 잎들입니다(묶음 없음). */
    struct DestructionDataTestUtil
    {
        static FractureGraph makeLeaves( uint32 leafCount )
        {
            FractureGraph graph;
            graph._leafCount = leafCount;
            for ( uint32 leaf = 0; leaf < leafCount; ++leaf )
            {
                FractureGraph::Node node;
                node._centroid  = float3{ static_cast<float32>( leaf ), 0.0f, 0.0f };
                node._volume    = 1.0f;
                node._firstLeaf = leaf;
                node._leafCount = 1;
                graph._listNode.push_back( node );
            }
            return graph;
        }

        static vector<DestructionDamageEvent::LeafStrain> computeStrain( const FractureGraph& graph, const DestructionDamageEvent& event, vector_reference<const uint32> listLeafGroup = {} )
        {
            vector<DestructionDamageEvent::LeafStrain> listStrain;
            DestructionDamageEvent::computeLeafStrain( graph, event, listLeafGroup, listStrain );
            return listStrain;
        }
    };
} // namespace

// 반경이 0 이면 가장 가까운 잎 하나, 힌트가 있으면 그 잎이 맞는다.
SW_TEST_CASE( DestructionDamageTest, ZeroRadiusHitsOneLeaf )
{
    using Util                   = DestructionDataTestUtil;
    const FractureGraph    graph = Util::makeLeaves( 4 );
    DestructionDamageEvent event;
    event._strain   = 5.0f;
    event._position = float3{ 2.2f, 0.0f, 0.0f };

    vector<DestructionDamageEvent::LeafStrain> listStrain = Util::computeStrain( graph, event );
    SW_REQUIRE_EQUAL( listStrain.size(), size_t{ 1 } );
    SW_EXPECT_EQUAL( listStrain[0]._leaf, 2u );
    SW_EXPECT_NEAR( listStrain[0]._strain, 5.0f, 1.0e-6f );

    event._leafHint = 0;
    listStrain      = Util::computeStrain( graph, event );
    SW_REQUIRE_EQUAL( listStrain.size(), size_t{ 1 } );
    SW_EXPECT_EQUAL( listStrain[0]._leaf, 0u );

    event._leafHint = 99; // 범위 밖 힌트는 없는 것과 같다
    listStrain      = Util::computeStrain( graph, event );
    SW_REQUIRE_EQUAL( listStrain.size(), size_t{ 1 } );
    SW_EXPECT_EQUAL( listStrain[0]._leaf, 2u );

    event._strain = 0.0f;
    SW_EXPECT_TRUE( Util::computeStrain( graph, event ).empty() );
}

// 반경 안은 거리에 따라 선형으로 줄고, 힌트 잎은 줄지 않는다. 결과는 잎 번호 순이다.
SW_TEST_CASE( DestructionDamageTest, RadiusFallsOffLinearly )
{
    using Util                   = DestructionDataTestUtil;
    const FractureGraph    graph = Util::makeLeaves( 4 );
    DestructionDamageEvent event;
    event._strain   = 8.0f;
    event._radius   = 2.0f;
    event._position = float3{ 0.0f, 0.0f, 0.0f };

    vector<DestructionDamageEvent::LeafStrain> listStrain = Util::computeStrain( graph, event );
    SW_REQUIRE_EQUAL( listStrain.size(), size_t{ 2 } ); // 거리 2 인 잎은 0 이라 빠진다
    SW_EXPECT_EQUAL( listStrain[0]._leaf, 0u );
    SW_EXPECT_NEAR( listStrain[0]._strain, 8.0f, 1.0e-5f );
    SW_EXPECT_EQUAL( listStrain[1]._leaf, 1u );
    SW_EXPECT_NEAR( listStrain[1]._strain, 4.0f, 1.0e-5f );

    event._leafHint = 3;
    listStrain      = Util::computeStrain( graph, event );
    SW_REQUIRE_EQUAL( listStrain.size(), size_t{ 3 } );
    SW_EXPECT_EQUAL( listStrain[2]._leaf, 3u );
    SW_EXPECT_NEAR( listStrain[2]._strain, 8.0f, 1.0e-5f );
}

// 그룹을 지정한 사건은 그 그룹의 잎만 맞고, 그룹 밖 힌트는 무시한다.
SW_TEST_CASE( DestructionDamageTest, GroupFilterLimitsTheLeaves )
{
    using Util                   = DestructionDataTestUtil;
    const FractureGraph    graph = Util::makeLeaves( 4 );
    const vector<uint32>   listGroup{ 1, 1, 2, 2 };
    DestructionDamageEvent event;
    event._strain   = 8.0f;
    event._position = float3{ 0.0f, 0.0f, 0.0f };
    event._groupID  = 2;

    vector<DestructionDamageEvent::LeafStrain> listStrain = Util::computeStrain( graph, event, listGroup );
    SW_REQUIRE_EQUAL( listStrain.size(), size_t{ 1 } );
    SW_EXPECT_EQUAL( listStrain[0]._leaf, 2u );

    event._leafHint = 0;
    listStrain      = Util::computeStrain( graph, event, listGroup );
    SW_REQUIRE_EQUAL( listStrain.size(), size_t{ 1 } );
    SW_EXPECT_EQUAL( listStrain[0]._leaf, 2u );

    event._leafHint = sw::DestructionDamageEvent::kNoLeafHint;
    event._radius   = 10.0f;
    listStrain      = Util::computeStrain( graph, event, listGroup );
    SW_REQUIRE_EQUAL( listStrain.size(), size_t{ 2 } );
    SW_EXPECT_EQUAL( listStrain[1]._leaf, 3u );

    event._groupID = 9;
    event._radius  = 0.0f;
    SW_EXPECT_TRUE( Util::computeStrain( graph, event, listGroup ).empty() );
}

// 충격량은 문턱을 넘은 만큼만 변형이 된다.
SW_TEST_CASE( DestructionDamageTest, ImpactEventUsesTheProfile )
{
    DestructionProfile profile;
    profile._impact._minImpulse      = 10.0f;
    profile._impact._impulseToStrain = 0.5f;
    profile._impact._radius          = 0.25f;

    DestructionDamageEvent event = DestructionDamageEvent::makeImpactEvent( profile, float3{ 1.0f, 2.0f, 3.0f }, float3{ 0.0f, 1.0f, 0.0f }, 30.0f );
    SW_EXPECT_TRUE( event._type == DestructionDamageType::Impact );
    SW_EXPECT_NEAR( event._strain, 10.0f, 1.0e-5f );
    SW_EXPECT_NEAR( event._radius, 0.25f, 1.0e-6f );
    SW_EXPECT_NEAR( event._position._z, 3.0f, 1.0e-6f );
    SW_EXPECT_NEAR( event._direction._y, 1.0f, 1.0e-6f );

    event = DestructionDamageEvent::makeImpactEvent( profile, float3{}, float3{}, 10.0f );
    SW_EXPECT_NEAR( event._strain, 0.0f, 1.0e-6f );
}

SW_TEST_CASE( DestructionProfileTest, ReadsEveryElementAndKeepsDefaultsForTheRest )
{
    DestructionProfile profile;
    SW_REQUIRE_TRUE( profile.loadFromDetachedText( R"(<DestructionProfile density="500" physicsMaterial="Wood">
        <Strain thresholds="1 2 3"/>
        <Links strength="4" supportStrength="5"/>
        <Impact impulseToStrain="6" minImpulse="7" radius="8"/>
        <Debris lifetime="9" maxBodies="10" smallVolume="11" fadeTime="12" sleepRemoveTime="13" keepCollisionVolume="14" hullShrink="15"/>
        <Network poseRate="16"/>
    </DestructionProfile>)",
                                                   "test" ) );
    SW_EXPECT_NEAR( profile._root._density, 500.0f, 1.0e-3f );
    SW_EXPECT_TRUE( profile._root._physicsMaterial == hashed_string( "Wood" ) );
    SW_EXPECT_EQUAL( profile._listStrainThreshold.size(), size_t{ 3 } );
    SW_EXPECT_NEAR( profile._link._strength, 4.0f, 1.0e-5f );
    SW_EXPECT_NEAR( profile._link._supportStrength, 5.0f, 1.0e-5f );
    SW_EXPECT_NEAR( profile._impact._impulseToStrain, 6.0f, 1.0e-5f );
    SW_EXPECT_NEAR( profile._impact._minImpulse, 7.0f, 1.0e-5f );
    SW_EXPECT_NEAR( profile._impact._radius, 8.0f, 1.0e-5f );
    SW_EXPECT_NEAR( profile._debris._lifetime.toSecondsFloat32(), 9.0f, 1.0e-5f );
    SW_EXPECT_EQUAL( profile._debris._maxBodies, 10u );
    SW_EXPECT_NEAR( profile._debris._smallVolume, 11.0f, 1.0e-5f );
    SW_EXPECT_NEAR( profile._debris._fadeTime.toSecondsFloat32(), 12.0f, 1.0e-5f );
    SW_EXPECT_NEAR( profile._debris._sleepRemoveTime.toSecondsFloat32(), 13.0f, 1.0e-5f );
    SW_EXPECT_NEAR( profile._debris._keepCollisionVolume, 14.0f, 1.0e-5f );
    SW_EXPECT_NEAR( profile._debris._hullShrink, 15.0f, 1.0e-5f );
    SW_EXPECT_NEAR( profile._network._poseRate, 16.0f, 1.0e-5f );

    const DestructionProfile defaults{};
    SW_REQUIRE_TRUE( profile.loadFromDetachedText( R"(<DestructionProfile density="3"/>)", "test" ) );
    SW_EXPECT_NEAR( profile._root._density, 3.0f, 1.0e-5f );
    SW_EXPECT_NEAR( profile._link._strength, defaults._link._strength, 1.0e-3f ); // 앞 내용이 남지 않는다
    SW_EXPECT_NEAR( profile._debris._fadeTime.toSecondsFloat32(), defaults._debris._fadeTime.toSecondsFloat32(), 1.0e-5f ); // 적지 않은 원소는 Params 초기값이다
}

// 결함: 깊이는 uint8 로 접혀 레벨 255 를 넘으면 돌아가는데 `validate` 가 깊이를 보지 않아 틀린 임계값 인덱스가 읽기 검증을 지나갔다.
SW_TEST_CASE( FractureGraphTest, ValidateRefusesADepthThatIsNotParentPlusOne )
{
    using Util           = DestructionDataTestUtil;
    FractureGraph  graph = Util::makeLeaves( 4 );
    vector<uint32> listLeafOrder;
    FractureGraph::populateHierarchy( graph, {}, listLeafOrder ); // 루트(깊이 0) 아래 잎(깊이 1)
    SW_REQUIRE_TRUE( ValidationContext::validateToExpected( graph, {} ).has_value() );

    graph._listNode[0]._depth = static_cast<uint8>( graph._listNode[0]._depth + 1 );
    SW_EXPECT_FALSE( ValidationContext::validateToExpected( graph, {} ).has_value() );
}

// 결함: 조각 수 · 슬라이스 칸 · 레벨 수에 상한이 없어 2D 쪼개기가 조각 수 제곱 크기의 연결 표를 잡았다. 상한을 넘는 설정은 쪼개기 전에 거절한다.
SW_TEST_CASE( FractureSettingsTest, FractureRefusesSettingsOverTheLimits )
{
    FractureSettings settings;
    SW_EXPECT_TRUE( settings.isWithinLimits() );
    settings._pieceCount = FractureSettings::kMaxPieceCount + 1;
    SW_EXPECT_FALSE( settings.isWithinLimits() );
    const vector<float2> listBorder{
        float2{0.0f, 0.0f},
        float2{1.0f, 0.0f},
        float2{1.0f, 1.0f}
    };
    FractureAsset asset;
    SW_EXPECT_FALSE( PolygonFractureUtil::fracture( listBorder, settings, asset ).has_value() );

    settings                   = FractureSettings{};
    settings._arrSliceCount[0] = 100;
    settings._arrSliceCount[1] = 100;
    SW_EXPECT_FALSE( settings.isWithinLimits() ); // 칸마다는 상한 안이어도 곱이 넘는다

    settings = FractureSettings{};
    settings._listLevelCount.assign( FractureSettings::kMaxLevelCount + 1, 2u );
    SW_EXPECT_FALSE( settings.isWithinLimits() );
}

// 깊이가 표보다 깊으면 마지막 값이다.
SW_TEST_CASE( DestructionProfileTest, StrainThresholdFollowsDepth )
{
    DestructionProfile profile;
    profile._listStrainThreshold = { 1.0f, 2.0f };
    SW_EXPECT_NEAR( profile.getStrainThreshold( 0 ), 1.0f, 1.0e-6f );
    SW_EXPECT_NEAR( profile.getStrainThreshold( 1 ), 2.0f, 1.0e-6f );
    SW_EXPECT_NEAR( profile.getStrainThreshold( 200 ), 2.0f, 1.0e-6f );
}

// 토큰이 없는 thresholds 는 무한 임계값(절대 안 깨지는 벽)이 되지 않고 로드 오류다.
SW_TEST_CASE( DestructionProfileTest, EmptyThresholdsAreAnError )
{
    SW_EXPECT_LOG( "Destruction.ThresholdsMissing" );
    DestructionProfile profile;
    SW_EXPECT_FALSE( profile.loadFromDetachedText( R"(<DestructionProfile><Strain thresholds=" "/></DestructionProfile>)", "test" ) );
    SW_EXPECT_FALSE( profile._listStrainThreshold.empty() ); // 오류면 기본값이다
}

SW_TEST_CASE( DestructionDamageTest, NonFiniteImpulseMakesNoStrain )
{
    const DestructionProfile     profile;
    const DestructionDamageEvent event = DestructionDamageEvent::makeImpactEvent( profile, float3{}, float3{}, std::numeric_limits<float32>::infinity() );
    SW_EXPECT_NEAR( event._strain, 0.0f, 1.0e-6f );
}

SW_TEST_CASE( DestructionProfileTest, RepeatedElementIsAnError )
{
    SW_EXPECT_LOG( "Destruction.ElementRepeated" );
    DestructionProfile profile;
    SW_EXPECT_FALSE( profile.loadFromDetachedText( R"(<DestructionProfile density="3"><Links strength="1"/><Links strength="2"/></DestructionProfile>)", "test" ) );
    SW_EXPECT_NEAR( profile._root._density, DestructionProfile{}._root._density, 1.0e-3f ); // 오류면 값은 기본값이다
}

SW_TEST_CASE( DestructionProfileTest, BadThresholdsAreAnError )
{
    SW_EXPECT_LOG( "Destruction.ThresholdInvalid" );
    DestructionProfile profile;
    SW_EXPECT_FALSE( profile.loadFromDetachedText( R"(<DestructionProfile><Strain thresholds="1 -2 3"/></DestructionProfile>)", "test" ) );
}

SW_TEST_CASE( DestructionProfileTest, UnreadableThresholdIsAnError )
{
    // 못 읽는 낱말이 있으면 칸 읽기가 목록을 비운다
    SW_EXPECT_LOG( "XMLFields.ValueUnreadable" );
    SW_EXPECT_LOG( "Destruction.ThresholdsMissing" );
    DestructionProfile profile;
    SW_EXPECT_FALSE( profile.loadFromDetachedText( R"(<DestructionProfile><Strain thresholds="1 nope"/></DestructionProfile>)", "test" ) );
}

SW_TEST_CASE( DestructionProfileTest, MissingThresholdsIsAnError )
{
    SW_EXPECT_LOG( "Destruction.ThresholdsMissing" );
    DestructionProfile profile;
    SW_EXPECT_FALSE( profile.loadFromDetachedText( R"(<DestructionProfile><Strain/></DestructionProfile>)", "test" ) );
}

// 뒤집힌 연결은 A < B 로 돌리고, 같은 쌍은 넓이를 더하고, 자기 연결은 버린다.
SW_TEST_CASE( FractureGraphTest, NormalizeLinksSortsAndMerges )
{
    vector<FractureGraph::Link> listLink{
        {3, 1, 1.0f},
        {0, 2, 2.0f},
        {1, 3, 4.0f},
        {2, 2, 8.0f}
    };
    FractureGraph::normalizeLinks( listLink );
    SW_REQUIRE_EQUAL( listLink.size(), size_t{ 2 } );
    SW_EXPECT_EQUAL( listLink[0]._leafA, 0u );
    SW_EXPECT_EQUAL( listLink[0]._leafB, 2u );
    SW_EXPECT_EQUAL( listLink[1]._leafA, 1u );
    SW_EXPECT_EQUAL( listLink[1]._leafB, 3u );
    SW_EXPECT_NEAR( listLink[1]._area, 5.0f, 1.0e-6f );
}

// 계층을 만들면 유효한 그래프이고, 잎 번호를 바꿔도 연결 · 부피 · 위치는 같은 조각을 가리킨다.
SW_TEST_CASE( FractureGraphTest, PopulateHierarchyKeepsLeavesAndLinks )
{
    FractureGraph graph = DestructionDataTestUtil::makeLeaves( 8 );
    for ( uint32 leaf = 0; leaf < 8; ++leaf )
    {
        graph._listNode[leaf]._volume = 1.0f + static_cast<float32>( leaf );
    }
    for ( uint32 leaf = 0; leaf + 1 < 8; ++leaf )
    {
        graph._listLink.push_back( FractureGraph::Link{ leaf, leaf + 1, 1.0f + static_cast<float32>( leaf ) } );
    }
    const FractureGraph source = graph;

    vector<uint32>       listOrder;
    const vector<uint32> listLevel{ 2, 4 };
    FractureGraph::populateHierarchy( graph, listLevel, listOrder );

    SW_REQUIRE_TRUE( ValidationContext::validateToExpected( graph, {} ).has_value() );
    SW_EXPECT_EQUAL( graph._leafCount, 8u );
    SW_EXPECT_EQUAL( graph.getDepthCount(), 4u ); // 루트 · 2 · 4 · 잎 - 줄로 이어져 묶음이 갈리지 않는다
    SW_REQUIRE_EQUAL( listOrder.size(), size_t{ 8 } );
    SW_EXPECT_NEAR( graph._listNode[graph.getRootNode()]._volume, 36.0f, 1.0e-4f );

    vector<uint8> listSeen( 8, 0 );
    for ( uint32 leaf = 0; leaf < 8; ++leaf )
    {
        ++listSeen[listOrder[leaf]];
        SW_EXPECT_NEAR( graph._listNode[leaf]._volume, source._listNode[listOrder[leaf]]._volume, 1.0e-6f );
        SW_EXPECT_NEAR( graph._listNode[leaf]._centroid._x, source._listNode[listOrder[leaf]]._centroid._x, 1.0e-6f );
    }
    for ( const uint8 seen : listSeen )
    {
        SW_EXPECT_EQUAL( seen, static_cast<uint8>( 1 ) );
    }
    SW_REQUIRE_EQUAL( graph._listLink.size(), source._listLink.size() );
    for ( const FractureGraph::Link& link : graph._listLink )
    {
        const uint32 oldA = listOrder[link._leafA];
        const uint32 oldB = listOrder[link._leafB];
        const uint32 low  = oldA < oldB ? oldA : oldB;
        SW_EXPECT_EQUAL( ( oldA < oldB ? oldB : oldA ), low + 1 );
        SW_EXPECT_NEAR( link._area, 1.0f + static_cast<float32>( low ), 1.0e-5f );
    }
}

// 연결이 없는 조각은 같은 묶음에 넣지 않는다(떨어진 것을 한 몸으로 묶지 않는다).
SW_TEST_CASE( FractureGraphTest, DisconnectedLeavesAreNotClusteredTogether )
{
    FractureGraph graph = DestructionDataTestUtil::makeLeaves( 4 );
    graph._listLink.push_back( FractureGraph::Link{ 0, 1, 1.0f } );
    graph._listLink.push_back( FractureGraph::Link{ 2, 3, 1.0f } );
    graph._listNode[2]._centroid = float3{ 0.5f, 0.0f, 0.0f }; // 가까워도 이어지지 않으면 갈린다

    vector<uint32>       listOrder;
    const vector<uint32> listLevel{ 3 };
    FractureGraph::populateHierarchy( graph, listLevel, listOrder );

    SW_REQUIRE_TRUE( ValidationContext::validateToExpected( graph, {} ).has_value() );
    for ( uint32 node = graph._leafCount; node < graph.getRootNode(); ++node )
    {
        const FractureGraph::Node& cluster = graph._listNode[node];
        for ( uint32 leaf = cluster._firstLeaf; leaf + 1 < cluster.getLeafEnd(); ++leaf )
        {
            const uint32 oldA = listOrder[leaf];
            const uint32 oldB = listOrder[leaf + 1];
            SW_EXPECT_EQUAL( oldA / 2, oldB / 2 ); // {0,1} · {2,3}
        }
    }
}

// 잎 하나뿐이면 묶음 없이 그 잎이 루트다.
SW_TEST_CASE( FractureGraphTest, SingleLeafIsItsOwnRoot )
{
    FractureGraph  graph = DestructionDataTestUtil::makeLeaves( 1 );
    vector<uint32> listOrder;
    FractureGraph::populateHierarchy( graph, {}, listOrder );
    SW_REQUIRE_TRUE( ValidationContext::validateToExpected( graph, {} ).has_value() );
    SW_EXPECT_EQUAL( graph.getRootNode(), 0u );
    SW_EXPECT_EQUAL( graph.getDepthCount(), 1u );
    SW_EXPECT_TRUE( graph.getChildren( 0 ).empty() );
}

// 구조 검사는 틀린 곳마다 이유를 말한다.
SW_TEST_CASE( FractureGraphTest, IsValidExplainsWhatIsWrong )
{
    const auto getReasonOf = []( const FractureGraph& graph )
    {
        ValidationContext context;
        graph.validate( context );
        return context.getIssues().empty() ? string{} : context.getIssues()[0]._message;
    };
    SW_EXPECT_EQUAL( getReasonOf( FractureGraph{} ), string( "no leaves" ) );

    FractureGraph  base = DestructionDataTestUtil::makeLeaves( 2 );
    vector<uint32> listOrder;
    FractureGraph::populateHierarchy( base, {}, listOrder );
    base._listLink.push_back( FractureGraph::Link{ 0, 1, 1.0f } );
    SW_EXPECT_TRUE( ValidationContext::validateToExpected( base, {} ).has_value() );

    FractureGraph badLink = base;
    badLink._listLink[0]  = FractureGraph::Link{ 1, 0, 1.0f };
    SW_EXPECT_EQUAL( getReasonOf( badLink ), string( "bad link" ) );

    FractureGraph badRoot               = base;
    badRoot._listNode.back()._leafCount = 1;
    SW_EXPECT_EQUAL( getReasonOf( badRoot ), string( "root must hold every leaf" ) );

    FractureGraph badParent        = base;
    badParent._listNode[0]._parent = 0;
    SW_EXPECT_EQUAL( getReasonOf( badParent ), string( "a parent must come after its child" ) );

    FractureGraph badChild     = base;
    badChild._listChildNode[0] = 99;
    SW_EXPECT_EQUAL( getReasonOf( badChild ), string( "child does not point back at its parent" ) );

    FractureGraph badLeaf = base;
    badLeaf._leafCount    = 3;
    SW_EXPECT_EQUAL( getReasonOf( badLeaf ), string( "root must hold every leaf" ) );
}

/**
 * @brief [FractureAssetValidationTest] 조각 정점 구간은 넘치지 않게 잰다 — 32 비트로 더하면 합이 2^32 를 돌아 정점 3 개 목록과 "맞는" 조각들을 거절한다
 * @details 손댄 에셋의 조각 정점 수 0xFFFFFFFF × 3 + 6 과 시작 0, 0xFFFFFFFF, 0xFFFFFFFE, 0xFFFFFFFD 는 모두 3 의 배수 · 연속이고 32 비트 합이 3 이다.
 */
SW_TEST_CASE( FractureAssetValidationTest, PieceVertexRangesDoNotWrap )
{
    constexpr uint32 kLeafCount = 4;
    FractureAsset    asset;
    asset._graph = DestructionDataTestUtil::makeLeaves( kLeafCount );
    vector<uint32> listOrder;
    FractureGraph::populateHierarchy( asset._graph, {}, listOrder );
    SW_REQUIRE_TRUE( ValidationContext::validateToExpected( asset._graph, {} ).has_value() );
    asset._listHullPoint = {
        float3{0.0f, 0.0f, 0.0f},
        float3{1.0f, 0.0f, 0.0f},
        float3{0.0f, 1.0f, 0.0f}
    };
    for ( uint32 leaf = 0; leaf < kLeafCount; ++leaf )
    {
        FractureAsset::Piece piece;
        piece._firstVertex    = leaf * 3;
        piece._vertexCount    = 3;
        piece._hullPointCount = 3;
        asset._listPiece.push_back( piece );
    }
    asset._listVertex.resize( static_cast<size_t>( kLeafCount ) * 3 );
    asset._listTriangleSlot.resize( kLeafCount );
    SW_EXPECT_TRUE( ValidationContext::validateToExpected( asset, {} ).has_value() ); // 맞는 조각들

    asset._listVertex.resize( 3 );
    asset._listTriangleSlot.resize( 1 );
    const uint32 arrFirst[kLeafCount] = { 0u, 0xFFFFFFFFu, 0xFFFFFFFEu, 0xFFFFFFFDu };
    const uint32 arrCount[kLeafCount] = { 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 6u };
    for ( uint32 leaf = 0; leaf < kLeafCount; ++leaf )
    {
        asset._listPiece[leaf]._firstVertex = arrFirst[leaf];
        asset._listPiece[leaf]._vertexCount = arrCount[leaf];
    }
    ValidationContext context;
    asset.validate( context );
    SW_REQUIRE_FALSE( context.getIssues().empty() );
    SW_EXPECT_EQUAL( string( "piece vertex ranges must be contiguous triangle lists" ), context.getIssues()[0]._message );
}

/**
 * @brief [DestructionProfileTest] 같은 경로는 공유 캐시의 같은 객체이고, 다시 읽기는 쥔 객체를 바꾸지 않고 떼어 내며 다시 받으면 새 값인지 검증(파괴 오브젝트는 다시 읽은 횟수로 다시 받아 상태를 다시 시작한다)
 */
SW_TEST_CASE( DestructionProfileTest, SharedCacheGivesOneObjectAndReloadDetaches )
{
    const test::ScopedScratchDomain domain;
    const string                    id = test::ScopedScratchDomain::makeID( "concrete.destruction.xml" ).str();
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "concrete.destruction.xml" ), R"(<DestructionProfile density="3"/>)" ).has_value() );

    const shared_ptr<const DestructionProfile> pHeld  = SharedAssetCache<DestructionProfile>::load( id ).snapshot();
    const shared_ptr<const DestructionProfile> pAgain = SharedAssetCache<DestructionProfile>::load( id ).snapshot();
    SW_REQUIRE_TRUE( pHeld != nullptr );
    SW_EXPECT_TRUE( pHeld.get() == pAgain.get() );
    SW_EXPECT_NEAR( 3.0f, pHeld->_root._density, 0.0001f );

    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "concrete.destruction.xml" ), R"(<DestructionProfile density="5"/>)" ).has_value() );
    AssetReloadWatch<DestructionProfile> watch;
    watch.markSeen();
    const uint32 reloadsBefore = watch.getSeenCount();
    SW_REQUIRE_TRUE( SharedAssetCache<DestructionProfile>::reloadShared( id ) );
    watch.markSeen();
    SW_EXPECT_EQUAL( reloadsBefore + 1, watch.getSeenCount() );
    SW_EXPECT_NEAR( 3.0f, pHeld->_root._density, 0.0001f ); // 쥔 객체는 바뀌지 않는다(A-7)
    const shared_ptr<const DestructionProfile> pFresh = SharedAssetCache<DestructionProfile>::load( id ).snapshot();
    SW_REQUIRE_TRUE( pFresh != nullptr );
    SW_EXPECT_TRUE( pFresh.get() != pHeld.get() );
    SW_EXPECT_NEAR( 5.0f, pFresh->_root._density, 0.0001f );
}

SW_TEST_FILE_END()
