#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Identity/SlotHandle.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/World/Character/Fit/AppearanceGeometry.h"
#include "Engine/World/Character/Fit/FitPartDef.h"
#include "Engine/World/Character/Fit/FitSolver.h"
#include "Engine/World/Character/Fit/FitTables.h"
#include "Engine/World/Character/Fit/SurfaceBVH.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Task/ParallelForTestUtil.h"

SW_TEST_FILE_BEGIN( TestFitSolver )

using namespace sw;

// 피팅 풀이(FitSolver)의 삼각형 자르기 — 바깥 겹의 숨김 영역이 안쪽 몸을 지우고, 남는 쪽과의 경계 한 겹은 남긴다. 디바이스 없음(nogpu).

namespace
{
    /** @brief 게임이 더한 연산입니다. 걸리면 보고에 문장 하나를 남깁니다. */
    class FitSolverTestCustomOperator final : public IFitOperator
    {
    public:
        static constexpr const utf8* kMessageID = "Test.FitCustomOperator";

        string_view getName() const override { return "Custom"; }
        FitPhase getPhase() const override { return FitPhase::Validate; }
        bool     canAcceptArgument( const hashed_string& ) const override { return false; }
        void     collectAskedParts( const FitSolveState&, const PairContext&, vector<uint32>& ) const override {}
        void     execute( FitSolveState& state, const PairContext& ) const override { state._pReport->addMessage( kMessageID, "custom operator ran" ); }
    };

    /** @brief 바깥 부품을 반복마다 +z 로 1 옮기며, 옮기기 전에 그 표면까지의 거리를 적습니다. */
    class FitSolverTestMovingOperator final : public IFitOperator
    {
    public:
        mutable vector<float32> _listDistance{}; ///< 반복마다 하나

        string_view getName() const override { return "Moving"; }
        FitPhase getPhase() const override { return FitPhase::Deform; }
        bool     canAcceptArgument( const hashed_string& ) const override { return false; }
        void     collectAskedParts( const FitSolveState&, const PairContext& pair, vector<uint32>& inoutListPart ) const override { inoutListPart.push_back( pair._outerPart ); }
        void     execute( FitSolveState& state, const PairContext& pair ) const override
        {
            vector<SlotHandle>                       listScratch;
            const optional<SurfaceBVH::ClosestPoint> closest = state.updateSurface( pair._outerPart ).findClosestPoint( float3{ 0.25f, 0.25f, 0.0f }, 100.0f, listScratch );
            _listDistance.push_back( closest.has_value() ? closest->_distance : -1.0f );
            const uint32 vertexCount = static_cast<uint32>( state._listPart[pair._outerPart]._listPosition.size() );
            for ( uint32 vertex = 0; vertex < vertexCount; ++vertex )
            {
                state.addDisplacement( pair._outerPart, vertex, float3{ 0.0f, 0.0f, 1.0f } );
            }
        }
    };

    struct FitSolverTestInternal
    {
        /**
         * @brief 영역마다 모든 정점을 훑는 `FitTables::assignRegions` 의 기준 구현입니다. 앞 영역이 먼저이고, 같은 본이 두 번 적혔으면 두 번 더한다.
         */
        static vector<uint16> assignRegionsPerRegion( const FitTables& tables, const AppearanceGeometry& geometry, const CharacterBoneArray& bones )
        {
            const uint32   vertexCount = geometry.getVertexCount();
            vector<uint16> listVertexRegion( vertexCount, AppearanceGeometry::kNoGroup );
            for ( size_t regionIndex = 0; regionIndex < tables.getRegions().size(); ++regionIndex )
            {
                const BodyRegionDef&   region = tables.getRegions()[regionIndex];
                const optional<uint16> group  = geometry.findGroup( region._group );
                for ( uint32 vertex = 0; vertex < vertexCount; ++vertex )
                {
                    if ( listVertexRegion[vertex] != AppearanceGeometry::kNoGroup )
                        continue;
                    bool bInside = false;
                    if ( region._group.empty() == false )
                    {
                        bInside = group.has_value() && geometry._listVertexGroup.size() == vertexCount && geometry._listVertexGroup[vertex] == *group;
                    }
                    else if ( geometry.isSkinned() )
                    {
                        float32 weight = 0.0f;
                        for ( uint32 slot = 0; slot < MeshSkinVertex::kMaxInfluence; ++slot )
                        {
                            for ( const hashed_string& boneName : region._listBone )
                            {
                                const optional<uint32> bone = bones.findBone( boneName );
                                if ( bone.has_value() && *bone == geometry._listSkin[vertex]._arrJoint[slot] )
                                    weight += geometry._listSkin[vertex]._arrWeight[slot];
                            }
                        }
                        bInside = weight >= region._minWeight && weight > 0.0f;
                    }
                    if ( bInside )
                        listVertexRegion[vertex] = static_cast<uint16>( regionIndex );
                }
            }
            return listVertexRegion;
        }

        /** @brief x 로 늘어선 사각형 넷(정점 열 x = 0..4, 삼각형 여덟). 열 0..2 는 칠한 그룹 "torso", 열 3..4 는 "head" 다. */
        static AppearanceGeometry makeBodyStrip()
        {
            AppearanceGeometry geometry;
            geometry._listGroupName = { hashed_string( "torso" ), hashed_string( "head" ) };
            for ( uint32 column = 0; column <= 4u; ++column )
            {
                for ( uint32 row = 0; row <= 1u; ++row )
                {
                    geometry._listPosition.push_back( float3{ static_cast<float32>( column ), static_cast<float32>( row ), 0.0f } );
                    geometry._listVertexGroup.push_back( column <= 2u ? 0u : 1u );
                }
            }
            for ( uint32 quad = 0; quad < 4u; ++quad )
            {
                const uint32 corner = quad * 2u; // (x, 0) 이 2x, (x, 1) 이 2x + 1
                geometry._listIndex.insert( geometry._listIndex.end(), { corner, corner + 2u, corner + 3u, corner, corner + 3u, corner + 1u } );
            }
            return geometry;
        }

        /** @brief 몸에서 멀리 떨어진 사각형 하나 — 덮임 거리 밖이라 덮어서 자르지 않고 숨김 영역으로만 지운다(헐렁한 옷). */
        static AppearanceGeometry makeFarShirt()
        {
            AppearanceGeometry geometry;
            geometry._listPosition = {
                float3{0.0f, 0.0f, 5.0f},
                float3{1.0f, 0.0f, 5.0f},
                float3{1.0f, 1.0f, 5.0f},
                float3{0.0f, 1.0f, 5.0f}
            };
            geometry._listIndex = { 0u, 1u, 2u, 0u, 2u, 3u };
            return geometry;
        }
    };
} // namespace

/**
 * @brief [FitSolverTest] 바깥 겹이 숨긴 영역의 몸 삼각형은 지우되, 남는 삼각형과 정점을 나누는 경계 한 겹은 남기는지 검증(옷 끝과 영역 경계 사이의 틈을 막는다)
 */
SW_TEST_CASE( FitSolverTest, HiddenRegionCutsBodyButKeepsBorderRing )
{
    using Internal = FitSolverTestInternal;
    FitTables tables;
    SW_REQUIRE_TRUE( tables.loadFromDetachedText( R"(<FitTables>
        <Layer name="Body" order="0"/><Layer name="Shirt" order="10"/>
        <Region name="Torso" group="torso"/><Region name="Head" group="head"/>
        <Profile name="Skin" rigidity="0" coverageDistance="0.02"/>
        <Profile name="Cloth" rigidity="0" shrinkStrength="1" pushDistance="0.004" falloffWidth="0.05" coverageDistance="0.02"/>
        <Interaction inner="Skin" outer="Cloth" operator="Cut"/></FitTables>)",
                                                  "test" ) );
    FitPartDef bodyFit;
    FitPartDef shirtFit;
    SW_REQUIRE_TRUE( bodyFit.loadFromDetachedText( R"(<PartFit layer="Body" profile="Skin"/>)", "body" ) );
    SW_REQUIRE_TRUE( shirtFit.loadFromDetachedText( R"(<PartFit layer="Shirt" profile="Cloth"><Hide region="Torso"/></PartFit>)", "shirt" ) );

    const AppearanceGeometry body  = Internal::makeBodyStrip();
    const AppearanceGeometry shirt = Internal::makeFarShirt();
    const CharacterBoneArray bones;
    FitSolver                solver;
    solver._pBindBones = &bones;
    solver._listPart.push_back( FitPartInput{ hashed_string( "Body" ), &body, &bodyFit } );
    solver._listPart.push_back( FitPartInput{ hashed_string( "Shirt" ), &shirt, &shirtFit } );
    FitResult result;
    SW_REQUIRE_TRUE( solver.solve( tables, result ) );

    // 사각형 0(열 0..1)은 지운다. 사각형 1(열 1..2)도 숨김 영역이지만 남는 사각형 2 와 열 2 를 나눠 경계로 남는다. 사각형 2 · 3 은 머리가 섞여 숨기지 않는다.
    const FitPartResult& bodyResult = result._listPart[0];
    SW_EXPECT_EQUAL( 2u, bodyResult._cutTriangleCount );
    SW_EXPECT_FALSE( bodyResult.isTriangleVisible( 0 ) );
    SW_EXPECT_FALSE( bodyResult.isTriangleVisible( 1 ) );
    for ( uint32 triangle = 2; triangle < 8u; ++triangle )
    {
        SW_EXPECT_TRUE( bodyResult.isTriangleVisible( triangle ) );
    }
    SW_EXPECT_EQUAL( 0u, result._listPart[1]._cutTriangleCount );
    // 정점 영역은 숨김 영역과 견줄 몸만 구한다. 셔츠 위에는 겹이 없다.
    const vector<uint16> listExpectedRegion = { 0u, 0u, 0u, 0u, 0u, 0u, 1u, 1u, 1u, 1u };
    SW_EXPECT_TRUE( bodyResult._listVertexRegion == listExpectedRegion );
    SW_EXPECT_TRUE( result._listPart[1]._listVertexRegion.empty() );
}

/**
 * @brief [FitSolverTest] 같은 겹의 두 부품은 제 표면으로 따로 판정하고, 부품을 워커에 나눠 풀어도 결과가 한 스레드와 같은지 검증
 * @details 몸의 앞 사각형은 왼쪽 천만, 나머지 셋은 오른쪽 천만 온전히 덮는다. 한쪽 표면을 빠뜨리거나 섞으면 잘린 수가 여덟이 아니다.
 */
SW_TEST_CASE( FitSolverTest, SameLayerPartsKeepTheirOwnSurfaces )
{
    using Internal = FitSolverTestInternal;
    FitTables tables;
    SW_REQUIRE_TRUE( tables.loadFromDetachedText( R"(<FitTables>
        <Layer name="Body" order="0"/><Layer name="Shirt" order="10"/>
        <Profile name="Skin" rigidity="0" coverageDistance="0.02"/><Profile name="Cloth" rigidity="0" coverageDistance="0.02"/>
        <Interaction inner="Skin" outer="Cloth" operator="Cut"/></FitTables>)",
                                                  "test" ) );
    FitPartDef bodyFit;
    FitPartDef clothFit;
    SW_REQUIRE_TRUE( bodyFit.loadFromDetachedText( R"(<PartFit layer="Body" profile="Skin"/>)", "body" ) );
    SW_REQUIRE_TRUE( clothFit.loadFromDetachedText( R"(<PartFit layer="Shirt" profile="Cloth"/>)", "cloth" ) );
    const auto makeCloth = []( float32 minimumX, float32 maximumX )
    {
        AppearanceGeometry geometry;
        geometry._listPosition = {
            float3{minimumX, -0.6f, 0.01f},
            float3{maximumX, -0.6f, 0.01f},
            float3{maximumX,  1.7f, 0.01f},
            float3{minimumX,  1.7f, 0.01f}
        };
        geometry._listIndex = { 0u, 1u, 2u, 0u, 2u, 3u };
        return geometry;
    };
    const AppearanceGeometry body    = Internal::makeBodyStrip();
    const AppearanceGeometry leftCloth = makeCloth( -0.5f, 1.5f );
    const AppearanceGeometry rightCloth = makeCloth( 0.5f, 4.5f );
    FitSolver                solver;
    solver._listPart.push_back( FitPartInput{ hashed_string( "Body" ), &body, &bodyFit } );
    solver._listPart.push_back( FitPartInput{ hashed_string( "Left" ), &leftCloth, &clothFit } );
    solver._listPart.push_back( FitPartInput{ hashed_string( "Right" ), &rightCloth, &clothFit } );
    FitResult serial;
    SW_REQUIRE_TRUE( solver.solve( tables, serial ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), serial._listPart.size() );
    SW_EXPECT_EQUAL( 8u, serial._listPart[0]._cutTriangleCount );
    SW_EXPECT_EQUAL( 0u, serial._listPart[1]._cutTriangleCount );
    SW_EXPECT_EQUAL( 0u, serial._listPart[2]._cutTriangleCount );

    const ScopedParallelForWrapper wrapper{ &ParallelForTestUtil::runOnWorkers };
    FitResult                      parallel;
    SW_REQUIRE_TRUE( solver.solve( tables, parallel ) );
    SW_REQUIRE_EQUAL( serial._listPart.size(), parallel._listPart.size() );
    for ( size_t index = 0; index < serial._listPart.size(); ++index )
    {
        SW_EXPECT_TRUE( serial._listPart[index]._name == parallel._listPart[index]._name );
        SW_EXPECT_TRUE( serial._listPart[index]._listVisibleBit == parallel._listPart[index]._listVisibleBit );
        SW_EXPECT_TRUE( serial._listPart[index]._listVertexDelta == parallel._listPart[index]._listVertexDelta );
    }
}

/**
 * @brief [FitSolverTest] 상호작용 인자(`<Argument name value>`)를 칸으로 읽고, 모르는 인자 · 숫자가 아닌 값은 읽기 오류이며 앞 표를 지키는지 검증
 * @details 음성 대조: 인자 칸을 읽지 않으면 `findArgument` 가 비어 연산자가 프로필 값으로 돈다.
 */
SW_TEST_CASE( FitSolverTest, InteractionArgumentsAreReadFromText )
{
    FitTables tables;
    SW_REQUIRE_TRUE( tables.loadFromDetachedText( R"(<FitTables><Profile name="Rigid" rigidity="1"/>
        <Interaction inner="Rigid" outer="Rigid" operator="Report"><Argument name="tolerance" value="0.25"/></Interaction></FitTables>)",
                                                  "test" ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), tables.getInteractions().size() );
    const optional<float32> tolerance = tables.getInteractions()[0].findArgument( hashed_string( "tolerance" ) );
    SW_REQUIRE_TRUE( tolerance.has_value() );
    SW_EXPECT_NEAR( 0.25f, *tolerance, 1.0e-6f );

    SW_EXPECT_LOG( "Character.FitArgumentUnknown" ); // 연산자가 모르는 인자다
    SW_EXPECT_FALSE( tables.loadFromDetachedText( R"(<FitTables><Profile name="Rigid" rigidity="1"/>
        <Interaction inner="Rigid" outer="Rigid" operator="Report"><Argument name="tolerence" value="0.25"/></Interaction></FitTables>)",
                                                  "test" ) );
    SW_EXPECT_LOG( "XMLFields.ValueUnreadable" );
    SW_EXPECT_FALSE( tables.loadFromDetachedText( R"(<FitTables><Profile name="Rigid" rigidity="1"/>
        <Interaction inner="Rigid" outer="Rigid" operator="Report"><Argument name="tolerance" value="much"/></Interaction></FitTables>)",
                                                  "test" ) );
    SW_EXPECT_EQUAL( size_t( 1 ), tables.getInteractions().size() );
}

/**
 * @brief [FitSolverTest] 게임이 올린 연산은 표가 이름으로 고르고 풀이가 걸며, 구독이 풀린 뒤에는 읽기와 풀이가 모르는 연산으로 거절하는지 검증
 */
SW_TEST_CASE( FitSolverTest, SubscribedOperatorRunsFromTables )
{
    static constexpr const utf8* kTablesText = R"(<FitTables><Layer name="Body" order="0"/><Layer name="Shirt" order="10"/>
        <Profile name="Skin"/><Profile name="Cloth"/><Interaction inner="Skin" outer="Cloth" operator="Custom"/></FitTables>)";
    const FitSolverTestCustomOperator customOperator;
    Subscription                     subscription = IFitOperator::subscribe( &customOperator );
    FitTables                        tables;
    SW_REQUIRE_TRUE( tables.loadFromDetachedText( kTablesText, "test" ) );
    FitPartDef bodyFit;
    FitPartDef shirtFit;
    SW_REQUIRE_TRUE( bodyFit.loadFromDetachedText( R"(<PartFit layer="Body" profile="Skin"/>)", "body" ) );
    SW_REQUIRE_TRUE( shirtFit.loadFromDetachedText( R"(<PartFit layer="Shirt" profile="Cloth"/>)", "shirt" ) );

    const AppearanceGeometry body  = FitSolverTestInternal::makeBodyStrip();
    const AppearanceGeometry shirt = FitSolverTestInternal::makeFarShirt();
    FitSolver                solver;
    solver._listPart.push_back( FitPartInput{ hashed_string( "Body" ), &body, &bodyFit } );
    solver._listPart.push_back( FitPartInput{ hashed_string( "Shirt" ), &shirt, &shirtFit } );
    FitResult result;
    SW_REQUIRE_TRUE( solver.solve( tables, result ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), result._report._listMessageID.size() );
    SW_EXPECT_TRUE( string_view( result._report._listMessageID[0] ) == string_view( FitSolverTestCustomOperator::kMessageID ) );

    subscription.reset();
    SW_EXPECT_FALSE( solver.solve( tables, result ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), result._report._listMessageID.size() );
    SW_EXPECT_TRUE( string_view( result._report._listMessageID[0] ) == string_view( "Character.FitSolveOperatorUnknown" ) );
    SW_EXPECT_LOG( "Character.FitOperatorUnknown" );
    SW_EXPECT_FALSE( tables.loadFromDetachedText( kTablesText, "test" ) );
}

/**
 * @brief [FitSolverTest] 변형 반복이 움직인 부품을 다시 물으면 옮긴 위치의 표면을 받는지 검증 — BVH 는 물을 때 지으므로, 낡은 트리를 그대로 주면 거리가 그대로다
 */
SW_TEST_CASE( FitSolverTest, MovedPartIsRebuiltWhenAsked )
{
    const FitSolverTestMovingOperator movingOperator;
    const Subscription                subscription = IFitOperator::subscribe( &movingOperator );
    FitTables                         tables;
    SW_REQUIRE_TRUE( tables.loadFromDetachedText( R"(<FitTables><Layer name="Body" order="0"/><Layer name="Shirt" order="10"/>
        <Profile name="Skin"/><Profile name="Cloth"/><Interaction inner="Skin" outer="Cloth" operator="Moving"/></FitTables>)",
                                                  "test" ) );
    FitPartDef bodyFit;
    FitPartDef shirtFit;
    SW_REQUIRE_TRUE( bodyFit.loadFromDetachedText( R"(<PartFit layer="Body" profile="Skin"/>)", "body" ) );
    SW_REQUIRE_TRUE( shirtFit.loadFromDetachedText( R"(<PartFit layer="Shirt" profile="Cloth"/>)", "shirt" ) );
    const AppearanceGeometry body  = FitSolverTestInternal::makeBodyStrip();
    const AppearanceGeometry shirt = FitSolverTestInternal::makeFarShirt();
    FitSolver                solver;
    solver._listPart.push_back( FitPartInput{ hashed_string( "Body" ), &body, &bodyFit } );
    solver._listPart.push_back( FitPartInput{ hashed_string( "Shirt" ), &shirt, &shirtFit } );
    FitResult result;
    SW_REQUIRE_TRUE( solver.solve( tables, result ) );

    SW_REQUIRE_TRUE( movingOperator._listDistance.size() >= 2u );
    for ( size_t iteration = 0; iteration < movingOperator._listDistance.size(); ++iteration )
    {
        SW_EXPECT_NEAR( 5.0f + static_cast<float32>( iteration ), movingOperator._listDistance[iteration], 1.0e-4f );
    }
}

/**
 * @brief [FitSolverTest] 정점을 한 번 훑는 영역 배정이 영역마다 훑는 기준 구현과 같은지 검증 — 겹친 본, 두 번 적힌 본, 없는 본 · 그룹, 같은 그룹을 적은 두 영역, 최소 가중치 0, 범위 밖 관절
 */
SW_TEST_CASE( FitSolverTest, AssignRegionsMatchesPerRegionScan )
{
    using Internal = FitSolverTestInternal;
    FitTables tables;
    SW_REQUIRE_TRUE( tables.loadFromDetachedText( R"(<FitTables>
        <Region name="R0" bones="b1 b2" minWeight="0.6"/><Region name="R1" group="painted"/>
        <Region name="R2" bones="b2 b3 b2" minWeight="0.5"/><Region name="R3" group="painted"/>
        <Region name="R4" bones="b1 nowhere" minWeight="0"/><Region name="R5" group="absent"/>
        <Region name="R6" bones="b4" minWeight="0.25"/></FitTables>)",
                                                  "test" ) );
    SW_REQUIRE_EQUAL( size_t( 7 ), tables.getRegions().size() );
    CharacterBoneArray bones;
    bones._listName = { hashed_string( "b0" ), hashed_string( "b1" ), hashed_string( "b2" ), hashed_string( "b3" ), hashed_string( "b4" ), hashed_string( "b5" ) };

    static constexpr uint32 kJointCount = 7; // 관절 6 은 본 배열 밖이다
    AppearanceGeometry      geometry;
    geometry._listGroupName = { hashed_string( "painted" ), hashed_string( "other" ) };
    for ( uint32 vertex = 0; vertex < 3u * kJointCount * kJointCount; ++vertex )
    {
        geometry._listPosition.push_back( float3{ static_cast<float32>( vertex ), 0.0f, 0.0f } );
        geometry._listVertexGroup.push_back( vertex % 3u == 2u ? AppearanceGeometry::kNoGroup : static_cast<uint16>( vertex % 3u ) );
        const bool     bZeroFirst                                 = vertex % 4u == 0u;
        const float32  arrWeight[MeshSkinVertex::kMaxInfluence] = { bZeroFirst ? 0.0f : 0.4f, bZeroFirst ? 0.5f : 0.3f, bZeroFirst ? 0.5f : 0.2f, bZeroFirst ? 0.0f : 0.1f };
        const uint32   arrJoint[MeshSkinVertex::kMaxInfluence]  = { vertex, vertex / kJointCount, vertex / 3u, vertex * 5u };
        MeshSkinVertex influence;
        for ( uint32 slot = 0; slot < MeshSkinVertex::kMaxInfluence; ++slot )
        {
            influence._arrJoint[slot]  = static_cast<uint16>( arrJoint[slot] % kJointCount );
            influence._arrWeight[slot] = arrWeight[slot];
        }
        geometry._listSkin.push_back( influence );
    }

    vector<uint16> listRegion;
    tables.assignRegions( geometry, bones, listRegion );
    SW_EXPECT_TRUE( listRegion == Internal::assignRegionsPerRegion( tables, geometry, bones ) );
    {
        const ScopedParallelForWrapper wrapper{ &ParallelForTestUtil::runOnWorkers };
        vector<uint16>                 listParallelRegion;
        tables.assignRegions( geometry, bones, listParallelRegion ); // 정점을 워커에 나눠도 같다
        SW_EXPECT_TRUE( listParallelRegion == listRegion );
    }
    // 음성 대조: 입력이 이길 수 있는 영역과 영역 없음을 모두 밟아야 비교가 뜻이 있다.
    for ( const uint16 expectedRegion : { uint16( 0 ), uint16( 1 ), uint16( 2 ), uint16( 4 ), uint16( 6 ), AppearanceGeometry::kNoGroup } )
    {
        SW_EXPECT_TRUE( VectorUtil::contains( listRegion, expectedRegion ) );
    }

    AppearanceGeometry unpainted = geometry;
    unpainted._listVertexGroup.clear();
    tables.assignRegions( unpainted, bones, listRegion );
    SW_EXPECT_TRUE( listRegion == Internal::assignRegionsPerRegion( tables, unpainted, bones ) );
    AppearanceGeometry rigid = geometry;
    rigid._listSkin.clear();
    tables.assignRegions( rigid, bones, listRegion );
    SW_EXPECT_TRUE( listRegion == Internal::assignRegionsPerRegion( tables, rigid, bones ) );
}

SW_TEST_FILE_END()
