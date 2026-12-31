/**
 * @file TestRenderDebuggerViewModel.cpp
 * @brief 렌더 디버거 창 모델 테스트 — 그래프 배치(노드 수 = 패스 수, 열 = 레벨, 쓴 → 읽은 링크), 버퍼 표 풀이, ViewModel 의 프레임 디버거 단계 · 그래프 · 버퍼 · 보이는 것 · 머티리얼 변경 흐름(가짜 렌더 스레드).
 */
#include "pch.h"

#include "Core/Memory/Memory.h"

#include "Dev/Tools/Diagnostics/StateChangeHistorySubsystem.h"

#include "Editor/Panels/Diagnostics/RenderDebugger/Model/RenderDebuggerViewModel.h"

#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionData.h"
#include "Dev/Tools/Client/Render/RenderDebugRegistrySubsystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestRenderDebuggerViewModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @brief A 가 Color 를 쓰고 B · C 가 읽는 그래프의 사본입니다(레벨 2). */
    RenderGraphSnapshot makeThreePassSnapshot()
    {
        RenderGraph graph;
        graph.addPass( hashed_string( "A" ), { RenderGraphRenderTarget{ hashed_string( "Color" ) } } );
        graph.addPass( hashed_string( "B" ), { RenderGraphTextureSRV{ hashed_string( "Color" ) }, RenderGraphRenderTarget{ hashed_string( "Blur" ) } } );
        graph.addPass( hashed_string( "C" ), { RenderGraphTextureSRV{ hashed_string( "Color" ) }, RenderGraphRenderTarget{ hashed_string( "UI" ) } } );
        (void)graph.compile();
        return RenderGraphSnapshot::capture( graph, "view" );
    }
} // namespace

SW_TEST_CASE( RenderGraphLayoutTest, NodesMatchPassesAndColumnsMatchLevels )
{
    const RenderGraphSnapshot snapshot = makeThreePassSnapshot();
    SW_REQUIRE_EQUAL( size_t{ 3 }, snapshot._listPass.size() );
    const RenderDebuggerState::GraphLayout layout = RenderDebuggerState::GraphLayout::make( snapshot );
    SW_EXPECT_EQUAL( snapshot._listPass.size(), layout._listNode.size() );
    SW_EXPECT_EQUAL( snapshot._levelCount, layout._columnCount );
    SW_EXPECT_EQUAL( 0u, layout._listNode[0]._column );
    SW_EXPECT_EQUAL( 1u, layout._listNode[1]._column );
    SW_EXPECT_EQUAL( 1u, layout._listNode[2]._row ); // B 와 C 는 같은 레벨의 두 행
    SW_EXPECT_NEAR( RenderDebuggerState::GraphLayout::kColumnSpacing, layout._listNode[1]._position._x, 1.0e-4f );
    // 쓴 A → 읽은 B · C, 두 링크
    SW_REQUIRE_EQUAL( size_t{ 2 }, layout._listLink.size() );
    SW_EXPECT_EQUAL( 0u, layout._listLink[0]._fromPass );
    SW_EXPECT_EQUAL( 1u, layout._listLink[0]._toPass );
    SW_EXPECT_EQUAL( 2u, layout._listLink[1]._toPass );
    // id 는 노드 · 핀 · 링크가 겹치지 않는다
    SW_EXPECT_TRUE( RenderDebuggerState::GraphLayout::makeOutputPinID( 0 ) != RenderDebuggerState::GraphLayout::makeInputPinID( 1 ) );
    SW_EXPECT_TRUE( RenderDebuggerState::GraphLayout::makeLinkID( 1 ) < RenderDebuggerState::GraphLayout::getNodeID( 0 ) );
}

SW_TEST_CASE( BufferViewLayoutTest, RowsFollowStrideAndScalar )
{
    // float2 원소 둘(HZB 최소 · 최대 깊이 꼴): (0.25, 1), (0.5, 0.75)
    const float32 arrValue[4]{ 0.25f, 1.0f, 0.5f, 0.75f };
    vector<uint8> bytes( sizeof( arrValue ) );
    Memory::copy( bytes.data(), arrValue, sizeof( arrValue ) );

    RenderDebuggerState::BufferViewLayout layout = RenderDebuggerState::BufferViewLayout::make( 8, BufferViewScalar::Float );
    SW_EXPECT_EQUAL( 2u, layout._columnCount );
    SW_EXPECT_EQUAL( 2u, layout.getRowCount( bytes.size() ) );
    vector<string> listCell;
    SW_REQUIRE_TRUE( layout.formatRow( bytes, 1, listCell ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listCell.size() );
    SW_EXPECT_EQUAL( string( "0.5" ), listCell[0] );
    SW_EXPECT_EQUAL( string( "0.75" ), listCell[1] );
    SW_EXPECT_FALSE( layout.formatRow( bytes, 2, listCell ) ); // 바이트 밖

    layout = RenderDebuggerState::BufferViewLayout::make( 8, BufferViewScalar::Hex );
    SW_REQUIRE_TRUE( layout.formatRow( bytes, 0, listCell ) );
    SW_EXPECT_EQUAL( string( "0x3F800000" ), listCell[1] ); // 1.0f
    SW_EXPECT_EQUAL( 0u, RenderDebuggerState::BufferViewLayout::make( 0, BufferViewScalar::Uint ).getRowCount( bytes.size() ) );
    SW_EXPECT_EQUAL( RenderDebuggerState::BufferViewLayout::kMaxColumnCount, RenderDebuggerState::BufferViewLayout::make( 256, BufferViewScalar::Uint )._columnCount );
}

SW_TEST_CASE( BufferViewLayoutTest, ShaderMembersNameAndTypeTheColumns )
{
    const vector<RenderBufferEntry::Member> listMember{
        RenderBufferEntry::Member{"_center", ShaderScalarType::Float,  0, 12},
        RenderBufferEntry::Member{ "_count",  ShaderScalarType::Uint, 12,  4},
    };
    const RenderDebuggerState::BufferViewLayout layout = RenderDebuggerState::BufferViewLayout::make( 20, BufferViewScalar::Shader, listMember );
    SW_REQUIRE_EQUAL( size_t{ 5 }, layout._listColumnName.size() );
    SW_EXPECT_EQUAL( string( "_center[1]" ), layout._listColumnName[1] );
    SW_EXPECT_EQUAL( string( "_count" ), layout._listColumnName[3] );
    SW_EXPECT_EQUAL( string( "+16" ), layout._listColumnName[4] ); // 셰이더가 선언하지 않은 칸은 오프셋과 16 진수다

    vector<uint8> bytes( 20 );
    const float32 center = 0.5f;
    const uint32  count  = 7;
    Memory::copy( bytes.data() + 4, &center, sizeof( center ) );
    Memory::copy( bytes.data() + 12, &count, sizeof( count ) );
    vector<string> listCell;
    SW_REQUIRE_TRUE( layout.formatRow( bytes, 0, listCell ) );
    SW_EXPECT_EQUAL( string( "0.5" ), listCell[1] );
    SW_EXPECT_EQUAL( string( "7" ), listCell[3] );
    SW_EXPECT_EQUAL( string( "0x00000000" ), listCell[4] );
}

// 칸 해석은 리플렉션의 수 종류에서 온다. 4 바이트로 못 읽는 성분(double · 16 비트)은 16 진수, bool 은 부호 없는 정수다.
SW_TEST_CASE( BufferViewLayoutTest, ShaderScalarTypePicksTheColumnScalar )
{
    const vector<RenderBufferEntry::Member> listMember{
        RenderBufferEntry::Member{ "_offset",     ShaderScalarType::Int, 0, 4},
        RenderBufferEntry::Member{"_visible",    ShaderScalarType::Bool, 4, 4},
        RenderBufferEntry::Member{ "_weight", ShaderScalarType::Unknown, 8, 8},
    };
    const RenderDebuggerState::BufferViewLayout layout = RenderDebuggerState::BufferViewLayout::make( 16, BufferViewScalar::Shader, listMember );
    SW_REQUIRE_EQUAL( size_t{ 4 }, layout._listColumnScalar.size() );
    SW_EXPECT_TRUE( layout._listColumnScalar[0] == BufferViewScalar::Int );
    SW_EXPECT_TRUE( layout._listColumnScalar[1] == BufferViewScalar::Uint );
    SW_EXPECT_TRUE( layout._listColumnScalar[2] == BufferViewScalar::Hex );
    SW_EXPECT_TRUE( layout._listColumnScalar[3] == BufferViewScalar::Hex );
}

SW_TEST_CASE( RenderDebuggerViewModelTest, FrameDebuggerStepsThroughRecordedDraws )
{
    RenderDebugRegistrySubsystem     registry;
    RenderDebuggerViewModel          viewModel;
    RenderDebuggerViewModel::Sources sources{};
    sources._pRegistry = &registry;
    (void)viewModel.gather( sources );

    // 켜면 전체 프레임을 기록한다 — 렌더 스레드 한 프레임을 흉내 낸다.
    viewModel.setFrameDebuggerEnabled( true );
    const hashed_string gbuffer( "GBuffer" );
    const auto          renderFrame = [&registry, &gbuffer]()
    {
        registry.beginFrame( { gbuffer } );
        for ( uint32 draw = 0; draw < 3; ++draw )
        {
            (void)registry.recordDraw( gbuffer, 1, nullptr, 6, 1, 2 );
        }
        registry.endFrame();
    };
    renderFrame();
    const RenderDebuggerState& state = viewModel.gather( sources );
    SW_REQUIRE_EQUAL( size_t{ 3 }, state._listEvent.size() );
    SW_EXPECT_FALSE( state._stopEvent.has_value() ); // 전체 프레임

    // 세 번 넘기면 마지막 드로우에 선다(첫 넘김이 첫 드로우).
    viewModel.stepFrameDebugger( 1 );
    viewModel.stepFrameDebugger( 1 );
    viewModel.stepFrameDebugger( 1 );
    renderFrame();
    (void)viewModel.gather( sources );
    SW_REQUIRE_TRUE( state._stopEvent.has_value() );
    SW_EXPECT_EQUAL( 2u, *state._stopEvent );
    SW_EXPECT_EQUAL( string( "GBuffer" ), registry.getFrameDebugger()._stopPass );

    viewModel.selectEvent( 0 );
    renderFrame();
    (void)viewModel.gather( sources );
    SW_REQUIRE_TRUE( state._stopEvent.has_value() );
    SW_EXPECT_EQUAL( 0u, *state._stopEvent );
    SW_EXPECT_TRUE( state._listEvent[1]._bSkipped != SW_FALSE ); // 멈춤 뒤는 건너뛴다

    viewModel.setFrameDebuggerEnabled( false );
    SW_EXPECT_TRUE( registry.getFrameDebugger()._bEnabled == SW_FALSE );
}

// 창이 닫히거나 다른 탭 뒤로 가려지면 켜 둔 프레임 디버거를 끈다. 보이지 않는 창이 멈춤 지점을 쥐면 게임 뷰의 씬 드로우가 계속 빠진다.
SW_TEST_CASE( RenderDebuggerViewModelTest, HidingTheViewTurnsTheFrameDebuggerOff )
{
    RenderDebugRegistrySubsystem     registry;
    RenderDebuggerViewModel          viewModel;
    RenderDebuggerViewModel::Sources sources{};
    sources._pRegistry = &registry;
    (void)viewModel.gather( sources );

    viewModel.hideView(); // 꺼져 있으면 아무것도 쓰지 않는다
    SW_EXPECT_TRUE( registry.getFrameDebugger()._bEnabled == SW_FALSE );

    viewModel.setFrameDebuggerEnabled( true );
    (void)viewModel.gather( sources );
    viewModel.hideView();
    SW_EXPECT_TRUE( registry.getFrameDebugger()._bEnabled == SW_FALSE );
}

SW_TEST_CASE( RenderDebuggerViewModelTest, GraphTabRequestsCaptureAndBufferTabReadsTheSelectedBuffer )
{
    RenderDebugRegistrySubsystem     registry;
    RenderDebuggerViewModel          viewModel;
    RenderDebuggerViewModel::Sources sources{};
    sources._pRegistry = &registry;
    (void)viewModel.gather( sources );

    viewModel.selectTab( RenderDebuggerTab::RenderGraph );
    SW_REQUIRE_TRUE( registry.getGraphCaptureRequest().take() );
    registry.publishGraphs( { makeThreePassSnapshot() } );
    const RenderDebuggerState& state = viewModel.gather( sources );
    SW_EXPECT_EQUAL( size_t{ 3 }, state._graphLayout._listNode.size() );
    SW_EXPECT_EQUAL( size_t{ 3 }, state._listPassMilliseconds.size() ); // 프로파일러가 없으면 음수(재지 않음)
    SW_EXPECT_TRUE( state._listPassMilliseconds[0] < 0.0f );

    viewModel.selectTab( RenderDebuggerTab::Buffers );
    SW_REQUIRE_TRUE( registry.getBufferListRequest().take() );
    registry.publishBufferList( {
        RenderBufferEntry{ "OcclusionTiles", 0, 4, 2, {} }
    } );
    (void)viewModel.gather( sources );
    SW_REQUIRE_EQUAL( size_t{ 1 }, state._listBuffer.size() );
    viewModel.selectBuffer( 0 );
    (void)viewModel.gather( sources );
    SW_EXPECT_TRUE( state._bBufferReading != SW_FALSE );

    string name;
    uint32 slot   = 0;
    uint32 serial = 0;
    SW_REQUIRE_TRUE( registry.takeBufferReadRequest( name, slot, serial ) );
    SW_EXPECT_EQUAL( string( "OcclusionTiles" ), name );
    const float32 arrDepth[2]{ 0.5f, 1.0f };
    vector<uint8> bytes( sizeof( arrDepth ) );
    Memory::copy( bytes.data(), arrDepth, sizeof( arrDepth ) );
    registry.publishBufferContent( RenderBufferContent{
        RenderBufferEntry{ name, slot, 4, 2, {} },
        bytes, serial
    } );
    (void)viewModel.gather( sources );
    SW_EXPECT_TRUE( state._bBufferReading == SW_FALSE );
    SW_EXPECT_EQUAL( 2u, state._bufferLayout.getRowCount( state._bufferContent._bytes.size() ) );
}

// 보이는 메시 · 머티리얼은 그 탭을 보는 동안만 렌더러에 세 달라고 한다. 변이: 탭을 가리지 않고 요청하면 첫 단언이 진다.
SW_TEST_CASE( RenderDebuggerViewModelTest, VisibleTabRequestsStatsOnlyWhileShown )
{
    RenderDebugRegistrySubsystem     registry;
    RenderDebuggerViewModel          viewModel;
    RenderDebuggerViewModel::Sources sources{};
    sources._pRegistry = &registry;
    sources._listCullView.push_back( RenderViewCullStats{ RenderCullViewType::SunCascade, 2, 7, 4, 0 } );
    const RenderDebuggerState& state = viewModel.gather( sources );
    SW_REQUIRE_EQUAL( size_t{ 1 }, state._listCullView.size() );
    SW_EXPECT_EQUAL( 7u, state._listCullView[0]._visibleInstances );

    const hashed_string gbuffer( "GBuffer" );
    registry.beginFrame( { gbuffer } );
    SW_EXPECT_FALSE( registry.isRecording() );
    registry.endFrame();

    viewModel.selectTab( RenderDebuggerTab::VisibleScene );
    (void)viewModel.gather( sources );
    registry.beginFrame( { gbuffer } );
    SW_REQUIRE_TRUE( registry.isRecording() );
    SW_EXPECT_TRUE( registry.recordDraw( gbuffer, 1, nullptr, 6, 1, 2 ) );
    registry.recordBatch( 11, "wall.mesh", "Brick", 2 );
    registry.endFrame();
    (void)viewModel.gather( sources );
    SW_REQUIRE_EQUAL( size_t{ 1 }, state._stats._listMesh.size() );
    SW_EXPECT_EQUAL( string( "wall.mesh" ), state._stats._listMesh[0]._name );
    SW_REQUIRE_EQUAL( size_t{ 1 }, state._stats._listMaterial.size() );
    SW_EXPECT_EQUAL( string( "Brick" ), state._stats._listMaterial[0]._name );
}

SW_TEST_CASE( RenderDebuggerViewModelTest, MaterialChangesTabListsTheRecordedValues )
{
    StateChangeHistorySubsystem   history;
    RenderDebuggerViewModel          viewModel;
    RenderDebuggerViewModel::Sources sources{};
    sources._pMaterialChange = &history;
    (void)viewModel.gather( sources );
    viewModel.setMaterialRecording( true );
    SW_EXPECT_TRUE( history.isRecording( StateChangeType::Parameter ) );
    SW_EXPECT_TRUE( history.isRecording( StateChangeType::Material ) );
    SW_EXPECT_FALSE( history.isRecording( StateChangeType::Action ) ); // 이 창이 보이지 않는 종류는 켜지 않는다

    StateChange change{};
    change._pOwner    = &history;
    change._ownerName = "Brick";
    change._name      = hashed_string( "_roughness" );
    change._previous  = "1";
    change._current   = "0.5";
    history.getStateChangeListener().recordStateChange( change );
    change._type = StateChangeType::Blackboard; // 머티리얼이 아닌 줄은 이 탭에 나오지 않는다
    history.getStateChangeListener().recordStateChange( change );

    viewModel.selectTab( RenderDebuggerTab::MaterialChanges );
    const RenderDebuggerState& state = viewModel.gather( sources );
    SW_REQUIRE_EQUAL( size_t{ 1 }, state._listMaterialChange.size() );
    SW_EXPECT_EQUAL( string( "Brick  _roughness" ), state._listMaterialChange[0]._target );
    SW_EXPECT_EQUAL( string( "1" ), state._listMaterialChange[0]._previous );
    SW_EXPECT_EQUAL( string( "0.5" ), state._listMaterialChange[0]._current );

    viewModel.clearMaterialChanges();
    (void)viewModel.gather( sources );
    SW_EXPECT_TRUE( state._listMaterialChange.empty() );
}

SW_TEST_FILE_END()
