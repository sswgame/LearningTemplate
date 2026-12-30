// 시각화 도형 값 목록 — 상자 12 모서리 · 닫힌 꺾은선 · 물리 선 출구의 통계 칸 · 비우기(그리는 쪽이 값만 받는다) · 한 박자 늦어도 되는 시각화의 도형 다시 쓰기(내비메시 시각화의 입력 요약 포함).
#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/AABB.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/IClock.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/Visualizer/EditorVisualizerDrawList.h"

#include "Engine/World/Navigation/INavMesh.h"
#include "Engine/World/Navigation/NavMeshGeometry.h"
#include "Engine/World/Navigation/NavMeshSettings.h"
#include "Engine/World/Navigation/Scene/NavGeometryContribution.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneDocument.h"

#include "Framework/ScopedGlobalVariableValue.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Viewport/Model/Visualizer/EditorVisualizerDrawListTestAccess.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/World/Navigation/NavTestSettings.h"
#include "Unit/Engine/World/Navigation/Scene/SceneNavigationSubsystemTestAccess.h"
#include "Unit/Engine/World/Scene/SceneTestNode.h"

SW_TEST_FILE_BEGIN( TestEditorVisualizerDrawList )

SW_TEST_CASE( EditorVisualizerDrawListTest, BoxAddsTwelveEdgesWithPrototypeStyle )
{
    sw::editor::EditorVisualizerDrawList drawList;
    sw::editor::EditorVisualizerLine     prototype{};
    prototype._thickness = 2.0f;
    prototype._colorRole = sw::editor::EditorVisualizerColorRole::SelectionOutline;
    drawList.addBox( sw::AABB{
                         sw::float3{0.0f, 0.0f, 0.0f},
                         sw::float3{1.0f, 2.0f, 3.0f}
    },
                     prototype );

    SW_REQUIRE_EQUAL( size_t{ 12 }, drawList._listLine.size() );
    for ( const sw::editor::EditorVisualizerLine& line : drawList._listLine )
    {
        SW_EXPECT_EQUAL( 2.0f, line._thickness );
        SW_EXPECT_TRUE( line._colorRole == sw::editor::EditorVisualizerColorRole::SelectionOutline );
        // 모서리는 한 축만 바뀐다.
        const uint32 changedAxes = ( line._from._x != line._to._x ? 1u : 0u ) + ( line._from._y != line._to._y ? 1u : 0u ) + ( line._from._z != line._to._z ? 1u : 0u );
        SW_EXPECT_EQUAL( 1u, changedAxes );
    }
}

SW_TEST_CASE( EditorVisualizerDrawListTest, LoopClosesBackToFirstPoint )
{
    sw::editor::EditorVisualizerDrawList drawList;
    const sw::float3                     arrPoint[3] = {
        sw::float3{0.0f, 0.0f, 0.0f},
        sw::float3{1.0f, 0.0f, 0.0f},
        sw::float3{0.0f, 1.0f, 0.0f}
    };
    drawList.addLoop( arrPoint, 3, sw::editor::EditorVisualizerLine{} );

    SW_REQUIRE_EQUAL( size_t{ 3 }, drawList._listLine.size() );
    SW_EXPECT_EQUAL( 0.0f, drawList._listLine[2]._to._x );
    SW_EXPECT_EQUAL( 0.0f, drawList._listLine[2]._to._y );
    SW_EXPECT_EQUAL( 1.0f, drawList._listLine[2]._from._y );

    drawList.addLoop( arrPoint, 1, sw::editor::EditorVisualizerLine{} ); // 점 하나는 선이 없다
    SW_EXPECT_EQUAL( size_t{ 3 }, drawList._listLine.size() );
}

SW_TEST_CASE( EditorVisualizerDrawListTest, LineSinkTagsStatSlotAndClearResets )
{
    sw::editor::EditorVisualizerDrawList drawList;
    {
        sw::editor::EditorVisualizerLineSink sink{ drawList, sw::editor::EditorVisualizerStatSlot::NavMesh };
        sink.drawLine( sw::float3{ 0.0f, 0.0f, 0.0f }, sw::float3{ 0.0f, 0.0f, 1.0f }, sw::float4{ 1.0f, 0.0f, 0.0f, 1.0f } );
    }
    SW_REQUIRE_EQUAL( size_t{ 1 }, drawList._listLine.size() );
    SW_EXPECT_TRUE( drawList._listLine[0]._statSlot == sw::editor::EditorVisualizerStatSlot::NavMesh );
    SW_EXPECT_TRUE( drawList._listLine[0]._colorRole == sw::editor::EditorVisualizerColorRole::Explicit );
    SW_EXPECT_EQUAL( 1.0f, drawList._listLine[0]._color._x );

    drawList._bDebugDrawGathered = true;
    sw::editor::EditorVisualizerDrawListTestAccess::clear( drawList );
    SW_EXPECT_TRUE( drawList._listLine.empty() );
    SW_EXPECT_FALSE( drawList._bDebugDrawGathered );
}

namespace
{
    struct EditorVisualizerDrawListTestInternal
    {
        static constexpr float32 kMarkThickness = 3.0f;
        /** @brief 예산 1 us 는 모으기 천 번 안에 반드시 찬다(한 번이 1 ns 이상을 쓴다 — 보통 몇 번에 찬다). */
        static constexpr uint32 kMaxGatherCountUntilSpent = 1001;

        /**
         * @brief 다시 쓰기를 청하는 모으기입니다. 새로 모을 때마다 선 하나 · 글자 하나를 내고 인자의 통계 칸(`_debugDraw._segmentCount`)을 하나 올립니다(테스트가 호출 수로 읽는다).
         *        입력 요약은 `_debugDraw._textCount` 다(테스트가 바꿔 입력이 바뀐 것을 흉내 낸다).
         */
        static void gatherRetained( const sw::editor::EditorViewportVisualizerArgs& args, sw::editor::EditorVisualizerDrawList& outDrawList )
        {
            if ( outDrawList.tryReuseGathered( args._pStats->_debugDraw._textCount ) )
                return;
            ++args._pStats->_debugDraw._segmentCount;
            sw::editor::EditorVisualizerLine line{};
            line._thickness = kMarkThickness;
            outDrawList.addLine( line );
            outDrawList._listText.push_back( sw::editor::EditorVisualizerDrawList::Text{} );
        }

        /** @brief 뷰포트의 한 프레임처럼 비우고 0 번 칸의 모으기를 한 번 돌린 뒤, 지금까지 새로 모은 횟수를 돌려줍니다. */
        static uint32 gatherFrame( sw::editor::EditorVisualizerDrawList& drawList, const sw::editor::EditorViewportVisualizerArgs& args )
        {
            sw::editor::EditorVisualizerDrawListTestAccess::clear( drawList );
            sw::editor::EditorVisualizerDrawListTestAccess::gatherOne( drawList, 0, &gatherRetained, args );
            return args._pStats->_debugDraw._segmentCount;
        }

        /** @brief 등록된 시각화 @p visualizerID 의 모으기 함수입니다. 없으면 nullptr 입니다. */
        static sw::editor::EditorVisualizerDrawList::RetainedShapes::GatherFunction findGather( sw::string_view visualizerID )
        {
            const uint32 count = sw::editor::EditorViewportVisualizer::getCount();
            for ( uint32 index = 0; index < count; ++index )
            {
                const sw::editor::EditorVisualizerRegistration& registration = sw::editor::EditorViewportVisualizer::getAt( index );
                if ( sw::string_view{ registration._pID } == visualizerID )
                    return registration._pGather;
            }
            return nullptr;
        }
    };

    /** @brief 원점에 놓인 16 m × 16 m 바닥 상자 하나를 내는 내비 기하입니다. */
    class EditorVisualizerTestFloorSource final : public sw::INavGeometrySource
    {
    public:
        explicit EditorVisualizerTestFloorSource( const sw::GameObject* pOwner )
            : _pOwner{ pOwner }
        {
        }

        const sw::GameObject* getNavGeometryOwner() const override { return _pOwner; }
        bool                  shouldOverrideOwnerGeometry() const override { return true; }
        void                  collectNavGeometry( sw::NavMeshGeometry& outGeometry, uint8 area ) const override
        {
            SW_EXPECT_TRUE( outGeometry.addBox( sw::float3{ 8.0f, 0.5f, 8.0f }, sw::float4x4::makeTranslation( sw::float3{} ), area ) );
        }

    private:
        const sw::GameObject* _pOwner;
    };
} // namespace

/**
 * @brief [EditorVisualizerDrawListTest] 다시 쓰기를 청한 시각화는 창 예산이 찬 동안 지난 도형을 그대로 싣고, 입력이 바뀌거나 창이 지나면 다시 모은다 — 예산 안에서 결국 전부 처리한다
 */
SW_TEST_CASE( EditorVisualizerDrawListTest, RetainedGatherReusesShapesUntilInputChangesOrWindowRolls )
{
    using Internal = EditorVisualizerDrawListTestInternal;
    const sw::test::ScopedDeterministicRunPolicy wallClock{ false };
    sw::GlobalVariableManager&                   variables = sw::editor::EditorSubsystem::getSubsystem<sw::GlobalVariableManager>();
    sw::GlobalVariableInfo* const                pWindow   = variables.findVariable( "gv_editorRefreshWindowMilliseconds" );
    sw::GlobalVariableInfo* const                pBudget   = variables.findVariable( "gv_editorRefreshBudgetMicroseconds" );
    SW_REQUIRE_NOT_NULL( pWindow );
    SW_REQUIRE_NOT_NULL( pBudget );
    const sw::test::ScopedGlobalVariableValue window{ *pWindow, "100" };
    const sw::test::ScopedGlobalVariableValue budget{ *pBudget, "1" };
    SW_REQUIRE_TRUE( window.isApplied() );
    SW_REQUIRE_TRUE( budget.isApplied() );

    sw::ManualClock                      clock{ sw::MonotonicMilliseconds{ 0 } };
    sw::editor::EditorVisualizerDrawList drawList;
    drawList._clock = clock;
    sw::editor::EditorVisualizerStats        stats{};
    sw::editor::EditorViewportVisualizerArgs args{};
    args._pStats = &stats;

    // 예산이 남은 동안은 매번 새로 모으고, 차면 지난 도형을 다시 쓴다
    uint32 gatherCount = 0;
    bool   bReused     = false;
    for ( uint32 frame = 0; frame < Internal::kMaxGatherCountUntilSpent && bReused == false; ++frame )
    {
        const uint32 countAfter = Internal::gatherFrame( drawList, args );
        bReused                 = countAfter == gatherCount;
        gatherCount             = countAfter;
    }
    SW_REQUIRE_TRUE( bReused );
    SW_REQUIRE_TRUE( gatherCount >= 1u );
    SW_REQUIRE_EQUAL( size_t{ 1 }, drawList._listLine.size() ); // 다시 쓴 프레임에도 도형은 그대로 실린다
    SW_EXPECT_EQUAL( Internal::kMarkThickness, drawList._listLine[0]._thickness );
    SW_EXPECT_EQUAL( size_t{ 1 }, drawList._listText.size() );

    // 입력이 바뀌면 찬 예산이어도 그 프레임에 다시 모으고, 그 뒤는 다시 쓴다
    stats._debugDraw._textCount = 7;
    SW_EXPECT_EQUAL( gatherCount + 1u, Internal::gatherFrame( drawList, args ) );
    SW_EXPECT_EQUAL( gatherCount + 1u, Internal::gatherFrame( drawList, args ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, drawList._listLine.size() );

    // 창이 지나면 예산이 다시 차 다시 모은다 — 낡은 도형이 창 길이보다 오래 남지 않는다
    clock.advance( sw::Duration::fromMilliseconds( 100 ) );
    SW_EXPECT_EQUAL( gatherCount + 2u, Internal::gatherFrame( drawList, args ) );
}

/**
 * @brief [EditorVisualizerDrawListTest] 결정적 실행은 다시 쓰기를 청한 시각화도 매 프레임 새로 모으고 사본을 간직하지 않는다
 */
SW_TEST_CASE( EditorVisualizerDrawListTest, DeterministicRunGathersRetainedVisualizerEveryFrame )
{
    using Internal = EditorVisualizerDrawListTestInternal;
    const sw::test::ScopedDeterministicRunPolicy deterministic{ true };
    sw::ManualClock                              clock{ sw::MonotonicMilliseconds{ 0 } };
    sw::editor::EditorVisualizerDrawList         drawList;
    drawList._clock = clock;
    sw::editor::EditorVisualizerStats        stats{};
    sw::editor::EditorViewportVisualizerArgs args{};
    args._pStats = &stats;

    for ( uint32 frame = 1; frame <= 3u; ++frame )
    {
        SW_EXPECT_EQUAL( frame, Internal::gatherFrame( drawList, args ) );
        SW_EXPECT_EQUAL( size_t{ 1 }, drawList._listLine.size() );
    }
    SW_REQUIRE_EQUAL( size_t{ 1 }, drawList._listRetained.size() );
    SW_EXPECT_TRUE( drawList._listRetained[0]._listLine.empty() );
}

/**
 * @brief [EditorVisualizerDrawListTest] 내비메시 시각화는 창 예산이 찬 동안에도 베이크로 내비메시가 서면 그 프레임에 다시 모은다 — 입력 요약에 마련한 내비메시의 판이 든다.
 *        요약이 씬뿐이면 지난번(내비메시 없음)의 빈 도형을 다시 써 선이 나오지 않는다
 */
SW_TEST_CASE( EditorVisualizerDrawListTest, NavMeshGatherRefreshesAtOnceWhenNavMeshIsBaked )
{
    using Internal = EditorVisualizerDrawListTestInternal;
    const sw::test::ScopedDeterministicRunPolicy wallClock{ false };
    sw::GlobalVariableInfo* const                pBudget = sw::editor::EditorSubsystem::getSubsystem<sw::GlobalVariableManager>().findVariable( "gv_editorRefreshBudgetMicroseconds" );
    SW_REQUIRE_NOT_NULL( pBudget );
    const sw::test::ScopedGlobalVariableValue budget{ *pBudget, "1" };
    SW_REQUIRE_TRUE( budget.isApplied() );
    const sw::editor::EditorVisualizerDrawList::RetainedShapes::GatherFunction pGather = Internal::findGather( "navmesh" );
    SW_REQUIRE_TRUE( pGather != nullptr );

    const sw::NavMeshSettings navMeshDef = sw::test::NavTestSettings::makeSingleAgent();
    const sw::hashed_string   agentName  = navMeshDef._listAgentType[0]._name;
    sw::SceneDocument         document{};
    document._name   = "NavVisualizer";
    document._bValid = true;
    document._listGameObjectNode.push_back( sw::test::SceneTestNode::make( 1, "Ground", "0,0,0", {}, "<NavMeshSurfaceComponent _geometrySource=\"Both\" />" ) );
    sw::Scene scene{ "NavVisualizer" };
    SW_REQUIRE_TRUE( scene.instantiate( document ) );
    sw::GameObjectManager&          objects    = *scene.getObjectManager();
    sw::SceneNavigationSubsystem&   navigation = objects.getSubsystem<sw::SceneNavigationSubsystem>();
    EditorVisualizerTestFloorSource floor{ objects.findGameObjectByName( sw::hashed_string{ "Ground" } ) };
    const sw::Subscription          floorSubscription = navigation.registerGeometrySource( &floor );
    navigation.setSettings( navMeshDef );

    sw::ManualClock                      clock{ sw::MonotonicMilliseconds{ 0 } }; // 밀지 않는다 — 창이 넘어가 예산이 다시 차는 일이 없다
    sw::editor::EditorVisualizerDrawList drawList;
    drawList._clock = clock;
    sw::editor::EditorViewportVisualizerArgs args{};
    args._pObjectManager = &objects;

    // 내비메시가 없는 동안 예산을 채운다(빈 모으기도 1 ns 이상을 쓴다)
    sw::editor::EditorVisualizerDrawListTestAccess::gatherOne( drawList, 0, pGather, args );
    SW_REQUIRE_EQUAL( size_t{ 1 }, drawList._listRetained.size() );
    sw::FrameTimeBudget& refreshBudget = drawList._listRetained[0]._refreshBudget.getBudget();
    for ( uint32 frame = 1; frame < Internal::kMaxGatherCountUntilSpent && refreshBudget.isExhausted() == false; ++frame )
    {
        sw::editor::EditorVisualizerDrawListTestAccess::clear( drawList );
        sw::editor::EditorVisualizerDrawListTestAccess::gatherOne( drawList, 0, pGather, args );
    }
    SW_REQUIRE_TRUE( refreshBudget.isExhausted() );
    SW_EXPECT_TRUE( drawList._listLine.empty() );

    SW_REQUIRE_NOT_NULL( sw::SceneNavigationSubsystemTestAccess::ensureNavMesh( navigation, agentName ) );
    sw::editor::EditorVisualizerDrawListTestAccess::clear( drawList );
    sw::editor::EditorVisualizerDrawListTestAccess::gatherOne( drawList, 0, pGather, args );
    const size_t bakedLineCount = drawList._listLine.size();
    SW_EXPECT_TRUE( bakedLineCount > 0 );

    // 내비메시가 그대로면 찬 예산 동안 지난 선을 다시 싣는다
    sw::editor::EditorVisualizerDrawListTestAccess::clear( drawList );
    sw::editor::EditorVisualizerDrawListTestAccess::gatherOne( drawList, 0, pGather, args );
    SW_EXPECT_EQUAL( bakedLineCount, drawList._listLine.size() );
}

SW_TEST_FILE_END()
