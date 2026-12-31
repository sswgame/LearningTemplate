/**
 * @file TestRenderGraph.cpp
 * @brief 렌더 그래프(`RenderGraph`) 테스트 — 바뀐 배리어만 추론, 읽고-쓰는 자원의 수명, 레벨 순서, 순환 보고, 병렬 기록(가짜 디바이스)입니다.
 */
#include "pch.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/thread.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/IClock.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraph.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraphImportedResourceTable.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/HeldWorkers.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"
#include "Unit/Engine/Rendering/Renderer/Graph/RenderGraphTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestRenderGraph )

using namespace sw;

namespace
{
    /** @struct RenderGraphImportedResourceTableTestAccess @brief `RenderGraphImportedResourceTable` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RenderGraphImportedResourceTableTestAccess
    {
        static constexpr const utf8* kFindEntryBySlot = "findEntryBySlot";

        static const RenderGraphImportedResourceTable::Entry* findEntry( const RenderGraphImportedResourceTable& self, const hashed_string& name, uint32 slot ) { return test::ReflectedMethod<const RenderGraphImportedResourceTable::Entry*( const hashed_string&, uint32 )>::call( self, kFindEntryBySlot, name, slot ); }
    };

    /** @brief 패스마다 몇 번 돌았는지 세고, 받은 가짜 리스트에 자기 이름을 적는 콜백을 만듭니다. */
    RenderGraphPassExecuteFunction makeCountingPass( atomic<int32>& callCount )
    {
        return SW_DELEGATE_LAMBDA( RenderGraphPassExecuteFunction, [&callCount]( const RenderGraphPassContext& context )
        {
            callCount.fetch_add( 1 );
            if ( context.getCommandList() != nullptr )
                static_cast<test::FakeRHICommandList*>( context.getCommandList() )->_passName = context._passName;
        } );
    }

    /** @brief A · C 는 레벨 0, A 의 출력을 읽는 B 는 레벨 1 인 그래프를 짓습니다. */
    void addLevelGraph( RenderGraph& graph, atomic<int32>& countA, atomic<int32>& countB, atomic<int32>& countC )
    {
        graph.addPass( hashed_string( "A" ), { RenderGraphRenderTarget{ hashed_string( "OutA" ) } }, makeCountingPass( countA ) );
        graph.addPass( hashed_string( "B" ), { RenderGraphTextureSRV{ hashed_string( "OutA" ) }, RenderGraphRenderTarget{ hashed_string( "OutB" ) } }, makeCountingPass( countB ) );
        graph.addPass( hashed_string( "C" ), { RenderGraphRenderTarget{ hashed_string( "OutC" ) } }, makeCountingPass( countC ) );
    }

    /**
     * @brief 프레임 그래프 모양의 큐 시험 그래프입니다. 실행 순서는 Depth, Light, Anim, Occl, Probe, Cull 이다(레벨 0: Depth · Light · Anim, 1: Occl · Probe, 2: Cull).
     * @details Light · Occl · Probe 가 AsyncCompute 다. Probe 는 Light 를 읽고(둘 다 컴퓨트 큐), Cull(그래픽스)은 Occl 을 읽는다. Light · Probe 의 결과는 그래프 안의 그래픽스 패스가 읽지 않는다.
     */
    void addQueueGraph( RenderGraph& graph, atomic<int32>& callCount )
    {
        graph.addPass( hashed_string( "Depth" ), { RenderGraphRenderTarget{ hashed_string( "DepthHistory" ) } }, makeCountingPass( callCount ) );
        graph.addPass( hashed_string( "Light" ), { RenderGraphBufferUAV{ hashed_string( "LightGrid" ) } }, makeCountingPass( callCount ), RHIQueueType::AsyncCompute );
        graph.addPass( hashed_string( "Anim" ), { RenderGraphBufferUAV{ hashed_string( "InstanceBuffer" ) } }, makeCountingPass( callCount ) );
        graph.addPass( hashed_string( "Occl" ), { RenderGraphTextureSRV{ hashed_string( "DepthHistory" ) }, RenderGraphBufferUAV{ hashed_string( "OcclusionTiles" ) } }, makeCountingPass( callCount ), RHIQueueType::AsyncCompute );
        graph.addPass( hashed_string( "Probe" ), { RenderGraphBufferSRV{ hashed_string( "LightGrid" ) }, RenderGraphBufferUAV{ hashed_string( "ProbeIrradiance" ) } }, makeCountingPass( callCount ), RHIQueueType::AsyncCompute );
        graph.addPass( hashed_string( "Cull" ), { RenderGraphBufferSRV{ hashed_string( "InstanceBuffer" ) }, RenderGraphBufferSRV{ hashed_string( "OcclusionTiles" ) }, RenderGraphBufferUAV{ hashed_string( "CullResults" ) } }, makeCountingPass( callCount ) );
    }

    /** @brief 고른 실행 계획의 패스마다의 큐를 실행 차례로 모읍니다. */
    vector<RHIQueueType> collectPlannedQueues( const RenderGraph& graph )
    {
        vector<RHIQueueType> listQueue;
        graph.forEachActivePlanPass( [&listQueue]( const RenderGraph::Node&, const vector<RenderGraphResourceAccess>&, RHIQueueType queue )
        { listQueue.push_back( queue ); } );
        return listQueue;
    }

    /** @brief 큐 사건의 종류를 차례로 이은 글입니다(G 그래픽스 제출 · F 비동기 제출 · J 대기). */
    string joinQueueTypes( const test::FakeRHIDevice& device )
    {
        string arrType;
        for ( const auto& queueEvent : device._listQueueEvent )
        {
            arrType.push_back( queueEvent._type );
        }
        return arrType;
    }

    /** @brief 패스가 돌 때 앞 그래프의 비동기 묶음이 아직 남았는지 적는 콜백입니다. */
    RenderGraphPassExecuteFunction makePendingProbe( const RenderGraph& producer, bool& outbPending )
    {
        return SW_DELEGATE_LAMBDA( RenderGraphPassExecuteFunction, [&producer, &outbPending]( const RenderGraphPassContext& )
        {
            outbPending = RenderGraphTestAccess::hasPendingAsync( producer );
        } );
    }

    /** @brief 레벨 콜백이 받은 배리어를 모두 모으게 합니다. */
    void collectIssuedBarriers( RenderGraph& graph, vector<RenderGraphBarrier>& outListBarrier )
    {
        graph.setLevelPrologue( RenderGraphLevelPrologueFunction( [&outListBarrier]( const RenderGraphLevelContext& levelContext )
        {
            if ( levelContext._pListBarrier == nullptr )
                return;
            for ( const RenderGraphBarrier& barrier : *levelContext._pListBarrier )
            {
                outListBarrier.push_back( barrier );
            }
        } ) );
    }

    /** @brief @p resource 의 배리어만 고릅니다. */
    vector<RenderGraphBarrier> findBarriersFor( const vector<RenderGraphBarrier>& listBarrier, const hashed_string& resource )
    {
        vector<RenderGraphBarrier> listFound;
        for ( const RenderGraphBarrier& barrier : listBarrier )
        {
            if ( barrier._resource == resource )
                listFound.push_back( barrier );
        }
        return listFound;
    }

    /** @brief 그래프 @p graph 의 레벨 콜백이 받은 전이를 @p outListBarrier 에 모읍니다. */
    void collectBarriers( RenderGraph& graph, vector<RenderGraphBarrier>& outListBarrier )
    {
        graph.setLevelPrologue( RenderGraphLevelPrologueFunction( [&outListBarrier]( const RenderGraphLevelContext& levelContext )
        {
            if ( levelContext._pListBarrier == nullptr )
                return;
            outListBarrier.insert( outListBarrier.end(), levelContext._pListBarrier->begin(), levelContext._pListBarrier->end() );
        } ) );
    }

    /** @brief @p barriers 에서 자원 @p resource 를 접근 @p access 로 옮기는 전이가 있으면 true 입니다. */
    bool hasBarrier( const vector<RenderGraphBarrier>& listBarrier, const hashed_string& resource, RenderGraphAccess access )
    {
        for ( const RenderGraphBarrier& barrier : listBarrier )
        {
            if ( barrier._resource == resource && barrier._access == access )
                return true;
        }
        return false;
    }

    /// 조각을 나누는 고정 비용보다 훨씬 긴 패스 하나의 기록 시간입니다(잰 값이 이만하면 패스마다 조각이 된다).
    constexpr Duration kLongPassCost = Duration::fromNanoseconds( 1000000 );

    /** @brief 받은 가짜 리스트에 제 이름과 선언한 자원을 적고, 기록에 @p passCost 가 걸린 것처럼 손시계를 미는 콜백입니다. 워커가 부르므로 바깥은 읽기만 하고 시계는 원자다. */
    RenderGraphPassExecuteFunction makeTimedPass( ManualClock& clock, const Duration& passCost )
    {
        return SW_DELEGATE_LAMBDA( RenderGraphPassExecuteFunction, [&clock, &passCost]( const RenderGraphPassContext& context )
        {
            test::FakeRHICommandList* const pList = static_cast<test::FakeRHICommandList*>( context.getCommandList() );
            for ( const RenderGraphResourceAccess& access : *context._pListAccess )
            {
                pList->_listNote.push_back( test::FakeCommandNote{ context._passName, access._resource, static_cast<uint32>( access._access ) } );
            }
            clock.advance( passCost );
        } );
    }

    /** @brief 레벨 콜백이 받은 배리어를 그 배리어를 기록할 가짜 리스트에 적게 합니다(리스트는 한 스레드만 기록해 병렬 기록에서도 안전하다). */
    void recordIssuedBarriers( RenderGraph& graph )
    {
        graph.setLevelPrologue( RenderGraphLevelPrologueFunction( []( const RenderGraphLevelContext& levelContext )
        {
            test::FakeRHICommandList* const pList = static_cast<test::FakeRHICommandList*>( levelContext._pCommandList );
            for ( const RenderGraphBarrier& barrier : *levelContext._pListBarrier )
            {
                pList->_listNote.push_back( test::FakeCommandNote{ hashed_string{}, barrier._resource, static_cast<uint32>( barrier._access ) } );
            }
        } ) );
    }

    /** @struct ObservedUse @brief 패스 하나가 자원 하나를 쓸 때 GPU 가 보는 것입니다 — 그때의 접근 상태와 그 자원이 그때까지 받은 배리어 수. */
    struct ObservedUse
    {
        hashed_string _pass; ///< 그래프가 끝난 뒤의 상태면 빈 이름
        hashed_string _resource;
        uint32        _access;
        uint32        _barrierCount;
    };

    /**
     * @brief 제출 순서로 이은 기록 @p listNote 를 재생해 패스마다 자원마다의 상태를 모읍니다. 끝에 @p imported 의 마지막 상태를 더합니다.
     * @details 이미 그 접근인 자원을 다시 요구한 배리어는 세지 않는다 — 앞 조각을 모르는 조각은 첫 사용마다 전이를 요구하고 RHI 가 제출할 때 거른다(`RHIListTrackedState::publish`). UAV 는 앞 쓰기를 기다리는 배리어라 센다.
     */
    vector<ObservedUse> replayNotes( const vector<test::FakeCommandNote>& listNote, const hashed_string& imported, RenderGraphAccess importedAccess )
    {
        vector<ObservedUse> listState{ ObservedUse{ hashed_string{}, imported, static_cast<uint32>( importedAccess ), 0u } };
        vector<ObservedUse> listUse;
        for ( const test::FakeCommandNote& note : listNote )
        {
            ObservedUse* const pState = VectorUtil::findIf( listState, [&note]( const ObservedUse& state )
            { return state._resource == note._resource; } );
            if ( note._pass.empty() == false )
            {
                const bool bReady = pState != nullptr && pState->_access == note._access;
                SW_EXPECT_TRUE( bReady ); // 배리어가 앞서 나가 선언한 접근 그대로 본다
                if ( bReady )
                    listUse.push_back( ObservedUse{ note._pass, note._resource, note._access, pState->_barrierCount } );
                continue;
            }
            if ( pState == nullptr )
            {
                listState.push_back( ObservedUse{ hashed_string{}, note._resource, note._access, 1u } );
                continue;
            }
            const bool bUAV = note._access == static_cast<uint32>( RenderGraphAccess::UnorderedAccess );
            if ( pState->_access != note._access || bUAV )
                ++pState->_barrierCount;
            pState->_access = note._access;
        }
        listUse.push_back( listState[0] );
        return listUse;
    }

    /** @struct RecordedView @brief 그래프를 부른 쪽의 상태(`RenderGraphExecutionContext::_pUserData`) 자리에 싣는 뷰입니다. 콜백은 이것으로만 제 뷰를 안다. */
    struct RecordedView
    {
        hashed_string       _name;
        const RecordedView* _pWaitFor{ nullptr }; ///< 이 뷰의 첫 패스가 기록이 끝나기를 기다릴 뷰(직렬이면 nullptr)
        atomic<bool>        _bRecorded{ false };
    };

    /** @struct RecordedViewRun @brief 뷰 하나를 굳힌 실행으로 제 리스트에 기록하는 일감입니다(`FrameGraphExecutor::ViewRecord` 와 같은 모양). */
    struct RecordedViewRun
    {
        const RenderGraph*          _pGraph{ nullptr };
        RecordedView*               _pView{ nullptr };
        RenderGraph::PreparedRun    _run;
        RenderGraphExecutionContext _context;
        unique_ptr<IRHICommandList> _pList;
        RHIClosedCommandList        _closed{};

        void record()
        {
            _pList->beginCommandList();
            _pGraph->recordRun( _run, _context, *_pList );
            _closed = _pList->closeCommandList();
            _pView->_bRecorded.store( true );
        }
    };
} // namespace

/**
 * @brief [RenderGraphTest] 그래프가 상태를 들고 있다가 바뀌는 전이만 낸다
 * @details 레벨이 읽고 쓰는 자원 이름을 전부 넘기면 같은 자원을 세 패스가 읽을 때 읽기 전이를 세 번 걸고, 이미 그 상태인 것도 다시 건다.
 *          그래프가 원본이다 — 여기서는 그 추론만 커맨드 리스트 없이 본다.
 */
SW_TEST_CASE( RenderGraphTest, RenderGraphInfersOnlyChangedBarriers )
{
    RenderGraph         graph;
    const hashed_string colorBuffer( "ColorBuffer" );
    const hashed_string blurBuffer( "BlurBuffer" );
    const hashed_string uiBuffer( "UIBuffer" );

    graph.addPass( hashed_string( "PassA_Write" ), { RenderGraphRenderTarget{ colorBuffer } } );
    graph.addPass( hashed_string( "PassB_Read" ), { RenderGraphTextureSRV{ colorBuffer }, RenderGraphRenderTarget{ blurBuffer } } );
    graph.addPass( hashed_string( "PassC_ReadSame" ), { RenderGraphTextureSRV{ colorBuffer }, RenderGraphRenderTarget{ uiBuffer } } );
    SW_REQUIRE_TRUE( graph.compile() );

    vector<RenderGraphBarrier> listIssuedBarrier;
    graph.setLevelPrologue( RenderGraphLevelPrologueFunction( [&listIssuedBarrier]( const RenderGraphLevelContext& levelContext )
    {
        if ( levelContext._pListBarrier == nullptr )
            return;
        for ( const RenderGraphBarrier& barrier : *levelContext._pListBarrier )
        {
            listIssuedBarrier.push_back( barrier );
        }
    } ) );

    auto countFor = [&listIssuedBarrier]( const hashed_string& resource ) -> uint32
    {
        uint32 count{ 0 };
        for ( const RenderGraphBarrier& barrier : listIssuedBarrier )
        {
            if ( barrier._resource == resource )
                ++count;
        }
        return count;
    };

    // 첫 프레임: 전부 처음 보는 자원이다. PassB 가 ColorBuffer 를 읽기로 바꿔 놓았으므로 PassC 는 낼 것이 없다.
    RenderGraphExecutionContext context;
    SW_REQUIRE_TRUE( graph.execute( context ) );
    SW_EXPECT_EQUAL( 2u, countFor( colorBuffer ) );
    SW_EXPECT_EQUAL( 1u, countFor( blurBuffer ) );
    SW_EXPECT_EQUAL( 1u, countFor( uiBuffer ) );

    // 첫 전이는 앞 접근 없이 시작하고, 그다음이 쓰기 → 읽기다.
    SW_REQUIRE_TRUE( listIssuedBarrier.size() >= 2 );
    SW_EXPECT_TRUE( listIssuedBarrier[0]._resource == colorBuffer );
    SW_EXPECT_FALSE( listIssuedBarrier[0]._before.has_value() );
    SW_EXPECT_TRUE( RenderGraphResourceAccess::isRenderGraphWriteAccess( listIssuedBarrier[0]._access ) );

    // 두 번째 프레임: 똑같이 나와야 한다. 그래프는 프레임 시작에 일부러 잊는다 — 전이는 그래프 밖에서도 일어나므로
    // 지난 프레임의 믿음을 이어 가면 필요한 배리어를 건너뛴다. 버는 것은 한 프레임 안의 중복이다.
    const size_t firstFrameCount = listIssuedBarrier.size();
    listIssuedBarrier.clear();
    SW_REQUIRE_TRUE( graph.execute( context ) );
    SW_EXPECT_EQUAL( 2u, countFor( colorBuffer ) );
    SW_EXPECT_EQUAL( 1u, countFor( blurBuffer ) );
    SW_EXPECT_EQUAL( 1u, countFor( uiBuffer ) );
    SW_EXPECT_TRUE_MSG( listIssuedBarrier.size() == firstFrameCount, "barriers differ between frames - the graph carries state across frames" );

    // 수명도 컴파일 산출물이다 — ColorBuffer 는 0 번 패스에서 나서 2 번 패스까지 산다.
    const RenderGraph::ResourceLifetime* pLife = graph.findResourceLifetime( colorBuffer );
    SW_REQUIRE_NOT_NULL( pLife );
    SW_EXPECT_EQUAL( size_t( 0 ), pLife->_firstPassIndex );
    SW_EXPECT_EQUAL( size_t( 2 ), pLife->_lastPassIndex );
    SW_EXPECT_TRUE( pLife->_bWritten );
    SW_EXPECT_TRUE( pLife->_bRead );
}

/**
 * @brief [RenderGraphTest] 패스 앞 함수를 걸면 패스마다 그 앞에 한 번씩 불리고(전역 장벽 하나씩), 걸지 않으면 하나도 나가지 않는다
 * @details 장벽 누락 찾기 스위치(`-gv_serializePasses`)의 그래프 쪽이다. 직렬 · 병렬 · 큐 실행이 함께 쓰는 패스 기록 함수(`recordPassBody`)가 부른다.
 */
SW_TEST_CASE( RenderGraphTest, PassBarrierRunsBeforeEachPass )
{
    RenderGraph   graph;
    atomic<int32> countA{ 0 };
    atomic<int32> countB{ 0 };
    atomic<int32> countC{ 0 };
    addLevelGraph( graph, countA, countB, countC );
    SW_REQUIRE_TRUE( graph.compile() );

    RenderGraphExecutionContext context;
    test::FakeRHICommandList    cmd( 0 );
    SW_REQUIRE_TRUE( graph.execute( context, &cmd ) );
    SW_EXPECT_EQUAL( uint32{ 0 }, cmd._fullBarrierCount );

    graph.setPassBarrier( []( IRHICommandList& list )
    { list.fullBarrier(); } );
    SW_REQUIRE_TRUE( graph.execute( context, &cmd ) );
    SW_EXPECT_EQUAL( uint32{ 3 }, cmd._fullBarrierCount );
}

/**
 * @brief [RenderGraphTest] 읽고-쓰는(Read-Modify-Write) 패스는 선언 순서대로 줄을 서고, 자원 수명은 compile 이 계산해 둔다
 */
SW_TEST_CASE( RenderGraphTest, RenderGraphReadModifyWriteAndLifetimes )
{
    RenderGraph graph;
    graph.addPass( hashed_string( "PassA_Geometry" ), { RenderGraphRenderTarget{ hashed_string( "ColorBuffer" ) } } );
    graph.addPass( hashed_string( "PassB_PostProcess" ), { RenderGraphTextureUAV{ hashed_string( "ColorBuffer" ) } } );
    graph.addPass( hashed_string( "PassC_UIOverlay" ), { RenderGraphTextureSRV{ hashed_string( "ColorBuffer" ) }, RenderGraphRenderTarget{ hashed_string( "FinalOutput" ) } } );
    SW_REQUIRE_TRUE( graph.compile() );

    const vector<hashed_string>& listOrder = graph.getExecutionOrder();
    SW_REQUIRE_EQUAL( size_t( 3 ), listOrder.size() );
    SW_EXPECT_EQUAL( string( "PassA_Geometry" ), string( listOrder[0].c_str() ) );
    SW_EXPECT_EQUAL( string( "PassB_PostProcess" ), string( listOrder[1].c_str() ) );
    SW_EXPECT_EQUAL( string( "PassC_UIOverlay" ), string( listOrder[2].c_str() ) );

    // 수명은 compile() 이 계산해 둔다 — 실행 순서가 정해지기 전에 세면 뜻이 없는 값이 나온다.
    const RenderGraph::ResourceLifetime* pLife = graph.findResourceLifetime( hashed_string( "ColorBuffer" ) );
    SW_REQUIRE_NOT_NULL( pLife );
    SW_EXPECT_EQUAL( size_t( 0 ), pLife->_firstPassIndex );
    SW_EXPECT_EQUAL( size_t( 2 ), pLife->_lastPassIndex );
    SW_EXPECT_TRUE( pLife->_bWritten );
    SW_EXPECT_TRUE( pLife->_bRead );
    SW_EXPECT_FALSE( graph.getResourceLifetimes().empty() );
}

/**
 * @brief [RenderGraphTest] 읽은 자원을 뒤에서 다시 쓰는 패스는 그 읽기 뒤에 돈다(Write-after-Read)
 * @details W 가 쓰고 A 가 읽고 B 가 다시 쓸 때 간선이 W→B(쓰기 사슬) · W→A(읽기)뿐이면 A 와 B 가 같은 레벨이 되어 B 가 먼저
 *          줄을 설 수 있다 — A 가 B 의 출력을 읽는다. UI · 오버레이가 블룸이 읽은 SceneColor 를 다시 쓰는 모양이 그렇다.
 */
SW_TEST_CASE( RenderGraphTest, ReaderRunsBeforeTheNextWriterOfItsInput )
{
    RenderGraph         graph;
    const hashed_string sceneColor( "SceneColor" );
    graph.addPass( hashed_string( "W_Geometry" ), { RenderGraphRenderTarget{ sceneColor } } );
    graph.addPass( hashed_string( "A_Bloom" ), { RenderGraphTextureSRV{ sceneColor }, RenderGraphRenderTarget{ hashed_string( "BloomOut" ) } } );
    graph.addPass( hashed_string( "B_Overlay" ), { RenderGraphRenderTarget{ sceneColor } } );
    SW_REQUIRE_TRUE( graph.compile() );

    const vector<hashed_string>& listOrder = graph.getExecutionOrder();
    SW_REQUIRE_EQUAL( size_t( 3 ), listOrder.size() );
    SW_EXPECT_EQUAL( string( "W_Geometry" ), string( listOrder[0].c_str() ) );
    SW_EXPECT_EQUAL( string( "A_Bloom" ), string( listOrder[1].c_str() ) );
    SW_EXPECT_EQUAL( string( "B_Overlay" ), string( listOrder[2].c_str() ) );
    SW_EXPECT_EQUAL( size_t( 3 ), graph.getExecutionLevels().size() ); // 같은 레벨이면 병렬 기록에서 둘이 겨룬다

    // 소비자를 먼저 선언해도 된다(앞에 쓰는 이가 없으면 첫 쓰기가 생산자). 그 다음 쓰기만 소비자 뒤로 간다 — 선언 순서로 고르면
    // 생산자 자신을 골라 순환이 된다.
    RenderGraph earlyConsumer;
    earlyConsumer.addPass( hashed_string( "C_Reads" ), { RenderGraphTextureSRV{ sceneColor }, RenderGraphRenderTarget{ hashed_string( "COut" ) } } );
    earlyConsumer.addPass( hashed_string( "W1_Writes" ), { RenderGraphRenderTarget{ sceneColor } } );
    earlyConsumer.addPass( hashed_string( "W2_Writes" ), { RenderGraphRenderTarget{ sceneColor } } );
    SW_REQUIRE_TRUE( earlyConsumer.compile() );
    const vector<hashed_string>& listEarlyOrder = earlyConsumer.getExecutionOrder();
    SW_REQUIRE_EQUAL( size_t( 3 ), listEarlyOrder.size() );
    SW_EXPECT_EQUAL( string( "W1_Writes" ), string( listEarlyOrder[0].c_str() ) );
    SW_EXPECT_EQUAL( string( "C_Reads" ), string( listEarlyOrder[1].c_str() ) );
    SW_EXPECT_EQUAL( string( "W2_Writes" ), string( listEarlyOrder[2].c_str() ) );
}

/**
 * @brief [RenderGraphTest] 같은 이름의 패스는 두 번째를 버린다 — 한 패스가 두 번 돌고 다른 하나가 안 도는 일이 없다
 */
SW_TEST_CASE( RenderGraphTest, DuplicatePassNameIsRejected )
{
    SW_EXPECT_LOG( "Renderer.GraphDuplicatePass" );
    RenderGraph graph;
    uint32      firstCount{ 0 };
    uint32      secondCount{ 0 };
    SW_EXPECT_TRUE( graph.addPass( hashed_string( "Dup" ), { RenderGraphRenderTarget{ hashed_string( "Out" ) } },
                                   SW_DELEGATE_LAMBDA( RenderGraphPassExecuteFunction, [&firstCount]( const RenderGraphPassContext& )
    { ++firstCount; } ) ) );
    SW_EXPECT_FALSE( graph.addPass( hashed_string( "Dup" ), { RenderGraphRenderTarget{ hashed_string( "Out2" ) } },
                                    SW_DELEGATE_LAMBDA( RenderGraphPassExecuteFunction, [&secondCount]( const RenderGraphPassContext& )
    { ++secondCount; } ) ) );
    SW_REQUIRE_TRUE( graph.compile() );
    SW_EXPECT_EQUAL( size_t( 1 ), graph.getExecutionOrder().size() );

    RenderGraphExecutionContext context;
    SW_REQUIRE_TRUE( graph.execute( context ) );
    SW_EXPECT_EQUAL( 1u, firstCount );
    SW_EXPECT_EQUAL( 0u, secondCount );
}

/**
 * @brief [RenderGraphTest] 순환이면 서로 기다리는 패스를 이름으로 말한다 — "몇 개 중 몇 개" 가 아니라
 * @details A 가 X 를 읽고 Y 를 쓰고, B 가 Y 를 읽고 X 를 쓰면 둘은 서로를 기다린다. 경고가 개수만 말하면 파이프라인 XML 의 입출력을 손으로 따라가야 한다.
 */
SW_TEST_CASE( RenderGraphTest, CycleNamesThePassesThatWaitOnEachOther )
{
    SW_EXPECT_LOG( "Renderer.GraphCycle" );
    RenderGraph         graph;
    const hashed_string resourceX( "CycleX" );
    const hashed_string resourceY( "CycleY" );
    graph.addPass( hashed_string( "Free" ), { RenderGraphRenderTarget{ hashed_string( "FreeOut" ) } } );
    graph.addPass( hashed_string( "LoopA" ), { RenderGraphTextureSRV{ resourceX }, RenderGraphRenderTarget{ resourceY } } );
    graph.addPass( hashed_string( "LoopB" ), { RenderGraphTextureSRV{ resourceY }, RenderGraphRenderTarget{ resourceX } } );

    SW_EXPECT_FALSE( graph.compile() );
    SW_EXPECT_TRUE( graph.getExecutionLevels().empty() ); // 진 컴파일은 순서를 남기지 않는다
}

/**
 * @brief [RenderGraphTest] 처음 도는 실행은 잰 값이 없어 모든 패스를 리스트 하나에 레벨 순서로 이어 기록한다 — 패스마다 한 번이다(가짜 디바이스, GPU 불필요)
 */
SW_TEST_CASE( RenderGraphTest, FirstParallelExecutionRecordsOneListInLevelOrder )
{
    atomic<int32> countA{ 0 };
    atomic<int32> countB{ 0 };
    atomic<int32> countC{ 0 };
    RenderGraph   graph;
    addLevelGraph( graph, countA, countB, countC );
    SW_REQUIRE_TRUE( graph.compile() );

    test::FakeRHIDevice         device;
    RenderGraphExecutionContext context;
    SW_REQUIRE_TRUE( graph.executeParallel( context, engine::EngineScopeUtil::getSubsystem<TaskSubsystem>(), device ) );

    SW_EXPECT_EQUAL( 1, countA.load() );
    SW_EXPECT_EQUAL( 1, countB.load() );
    SW_EXPECT_EQUAL( 1, countC.load() );
    SW_REQUIRE_EQUAL( size_t( 1 ), device._listExecuted.size() );
    const test::FakeRHICommandList& list = *device._listExecuted[0];
    SW_EXPECT_TRUE( list._passName == hashed_string( "B" ) ); // 레벨 0 의 둘 다음
    SW_EXPECT_EQUAL( 1u, list._beginCount );
    SW_EXPECT_EQUAL( 1u, list._endCount );
    SW_EXPECT_TRUE( list._bOpen == SW_FALSE );
}

/**
 * @brief [RenderGraphTest] 다음 패스와 리스트를 나눠 쓴다고 적은 패스(`keepListWithNextPass`) 뒤에서는 조각을 가르지 않는다
 * @details 렌더 패스를 멈춰 둔 채 다음 패스가 잇는 자리(타일 GPU 의 메모리 없는 첨부)라, 리스트가 갈리면 첨부 내용이 사라진다. 변이: `splitEntries` 가 표시를 보지 않으면 리스트 수와 같은 리스트 단언이 진다.
 */
SW_TEST_CASE( RenderGraphTest, ChunksKeepPassesThatShareAList )
{
    const hashed_string arrPass[] = { hashed_string( "A" ), hashed_string( "B" ), hashed_string( "C" ), hashed_string( "D" ) };
    ManualClock         clock{ MonotonicMilliseconds{ 0 } };
    RenderGraph         graph;
    for ( const hashed_string& pass : arrPass )
    {
        SW_REQUIRE_TRUE( graph.addPass( pass, { RenderGraphRenderTarget{ hashed_string( "Color" ) } }, makeTimedPass( clock, kLongPassCost ) ) );
    }
    graph.keepListWithNextPass( arrPass[1] );
    SW_REQUIRE_TRUE( graph.compile() );

    TaskSubsystem taskManager;
    SW_REQUIRE_TRUE( taskManager.initialize( 4 ) );
    test::FakeRHIDevice         device;
    RenderGraphExecutionContext context;
    SW_REQUIRE_TRUE( graph.executeParallel( context, taskManager, device, clock ) ); // 재기만 한다
    device._listExecuted.clear();
    SW_REQUIRE_TRUE( graph.executeParallel( context, taskManager, device, clock ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), device._listExecuted.size() ); // A | B C | D
    for ( const test::FakeRHICommandList* pList : device._listExecuted )
    {
        const auto hasPass = [pList]( const hashed_string& pass ) -> bool
        {
            return ContainerUtil::containsIf( pList->_listNote, [&pass]( const test::FakeCommandNote& note )
            { return note._pass == pass; } );
        };
        SW_EXPECT_TRUE( hasPass( arrPass[1] ) == hasPass( arrPass[2] ) );
    }
}

/**
 * @brief [RenderGraphTest] 조각의 커맨드 리스트를 다 만들 수 없으면 병렬 기록은 아무것도 기록 · 제출하지 않고 실패한다 — 앞 조각을 두 번 돌리지 않는다
 * @details 기록하며 리스트를 만들다 실패할 때 직렬 `execute` 로 넘어가면, 앞 조각은 이미 기록 · 제출된 뒤라 그 패스들이 두 번 돌고(같은
 *          프레임에 두 번 그린다), 직렬 경로는 리스트 없이 기록한다(부르는 쪽은 프레임 리스트를 이미 닫았다).
 */
SW_TEST_CASE( RenderGraphTest, ParallelExecutionSubmitsNothingWhenACommandListCannotBeMade )
{
    SW_EXPECT_LOG( "Renderer.GraphCommandListUnavailable" );
    ManualClock clock{ MonotonicMilliseconds{ 0 } };
    RenderGraph graph;
    for ( const hashed_string& pass : { hashed_string( "A" ), hashed_string( "B" ), hashed_string( "C" ) } )
    {
        SW_REQUIRE_TRUE( graph.addPass( pass, { RenderGraphRenderTarget{ hashed_string( "Color" ) } }, makeTimedPass( clock, kLongPassCost ) ) );
    }
    SW_REQUIRE_TRUE( graph.compile() );

    TaskSubsystem taskManager;
    SW_REQUIRE_TRUE( taskManager.initialize( 4 ) );
    test::FakeRHIDevice device;
    device._maxCreatable = 2; // 이어 기록하는 첫 실행은 되고, 패스마다 조각이 되는 둘째 실행은 셋째 리스트에서 실패한다
    RenderGraphExecutionContext context;
    SW_REQUIRE_TRUE( graph.executeParallel( context, taskManager, device, clock ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), device._listExecuted.size() );
    const MonotonicNanoseconds before = clock.now();
    SW_EXPECT_FALSE( graph.executeParallel( context, taskManager, device, clock ) );
    SW_EXPECT_EQUAL( size_t( 1 ), device._listExecuted.size() );
    SW_EXPECT_TRUE( clock.now() == before ); // 패스 몸통이 하나도 돌지 않았다
}

/**
 * @brief [RenderGraphTest] 워커가 없으면(내린 풀) 잰 값이 커도 렌더 스레드가 리스트 하나에 이어 기록한다 — 기록 없이 제출하지 않는다
 */
SW_TEST_CASE( RenderGraphTest, ParallelExecutionRecordsOneListWithoutWorkers )
{
    ManualClock clock{ MonotonicMilliseconds{ 0 } };
    RenderGraph graph;
    for ( const hashed_string& pass : { hashed_string( "A" ), hashed_string( "B" ), hashed_string( "C" ) } )
    {
        SW_REQUIRE_TRUE( graph.addPass( pass, { RenderGraphRenderTarget{ hashed_string( "Color" ) } }, makeTimedPass( clock, kLongPassCost ) ) );
    }
    SW_REQUIRE_TRUE( graph.compile() );

    TaskSubsystem stoppedTaskManager;
    SW_REQUIRE_TRUE( stoppedTaskManager.initialize( 1 ) );
    stoppedTaskManager.shutdown();
    test::FakeRHIDevice         device;
    RenderGraphExecutionContext context;
    for ( size_t run = 1; run <= 2; ++run ) // 둘째 실행은 잰 값이 있다
    {
        device._listSubmittedNote.clear();
        SW_REQUIRE_TRUE( graph.executeParallel( context, stoppedTaskManager, device, clock ) );
        SW_EXPECT_EQUAL( run, device._listExecuted.size() );
        SW_EXPECT_EQUAL( size_t( 3 ), device._listSubmittedNote.size() );
    }
}

/**
 * @brief [RenderGraphTest] 같은 출력(Swapchain)을 쓰는 두 패스는 선언 순서대로 다른 레벨에 놓인다 — Canvas 가 Present 앞으로 가거나 같은 레벨에서 겨루지 않는다
 */
SW_TEST_CASE( RenderGraphTest, TwoSwapchainWritersKeepDeclaredOrder )
{
    RenderGraph         graph;
    const hashed_string sceneColor( "SceneColor" );
    const hashed_string swapchain( "Swapchain" );
    graph.addPass( hashed_string( "Geometry" ), { RenderGraphRenderTarget{ sceneColor } } );
    graph.addPass( hashed_string( "Present" ), { RenderGraphTextureSRV{ sceneColor }, RenderGraphRenderTarget{ swapchain } } );
    graph.addPass( hashed_string( "Canvas" ), { RenderGraphRenderTarget{ swapchain } } );
    SW_REQUIRE_TRUE( graph.compile() );

    const vector<hashed_string>& listOrder = graph.getExecutionOrder();
    SW_REQUIRE_EQUAL( size_t( 3 ), listOrder.size() );
    SW_EXPECT_EQUAL( string( "Geometry" ), string( listOrder[0].c_str() ) );
    SW_EXPECT_EQUAL( string( "Present" ), string( listOrder[1].c_str() ) );
    SW_EXPECT_EQUAL( string( "Canvas" ), string( listOrder[2].c_str() ) );
    SW_EXPECT_EQUAL( size_t( 3 ), graph.getExecutionLevels().size() );
}

/**
 * @brief [RenderGraphTest] 프레임을 넘는 자원(Persistent · External)은 수명이 그래프 전체라 메모리를 나눌 후보가 아니고, 트랜지언트는 쓰는 패스부터 읽는 패스까지다
 * @details 히스토리를 트랜지언트처럼 첫 · 마지막 사용 사이만 산다고 보면 앞뒤 빈 구간에 다른 자원이 같은 메모리를 쓰고 다음 프레임이 깨진 히스토리를 읽는다.
 */
SW_TEST_CASE( RenderGraphTest, PersistentAndExternalResourcesLiveForTheWholeGraph )
{
    RenderGraph         graph;
    const hashed_string history( "DepthHistory" );
    const hashed_string lightBuffer( "LightBuffer" );
    const hashed_string scratch( "Scratch" );
    graph.declareResource( history, RenderGraphResourceType::Persistent );
    graph.declareResource( lightBuffer, RenderGraphResourceType::External );
    graph.addPass( hashed_string( "A" ), { RenderGraphRenderTarget{ hashed_string( "OutA" ) } } );
    graph.addPass( hashed_string( "B" ), { RenderGraphTextureSRV{ hashed_string( "OutA" ) }, RenderGraphRenderTarget{ scratch } } );
    graph.addPass( hashed_string( "C" ), { RenderGraphTextureSRV{ scratch }, RenderGraphTextureSRV{ history }, RenderGraphRenderTarget{ hashed_string( "OutC" ) } } ); // 히스토리를 쓰기 전에 읽는다 — 지난 프레임 값
    graph.addPass( hashed_string( "D" ), { RenderGraphTextureSRV{ hashed_string( "OutC" ) }, RenderGraphTextureSRV{ lightBuffer }, RenderGraphRenderTarget{ history } } );
    SW_REQUIRE_TRUE( graph.compile() );

    const RenderGraph::ResourceLifetime* pHistory = graph.findResourceLifetime( history );
    SW_REQUIRE_TRUE( pHistory != nullptr );
    SW_EXPECT_TRUE( pHistory->_type == RenderGraphResourceType::Persistent );
    SW_EXPECT_EQUAL( size_t( 0 ), pHistory->_firstPassIndex );
    SW_EXPECT_EQUAL( size_t( 3 ), pHistory->_lastPassIndex );

    const RenderGraph::ResourceLifetime* pLight = graph.findResourceLifetime( lightBuffer );
    SW_REQUIRE_TRUE( pLight != nullptr );
    SW_EXPECT_TRUE( pLight->_type == RenderGraphResourceType::External );
    SW_EXPECT_EQUAL( size_t( 0 ), pLight->_firstPassIndex );
    SW_EXPECT_EQUAL( size_t( 3 ), pLight->_lastPassIndex );

    const RenderGraph::ResourceLifetime* pScratch = graph.findResourceLifetime( scratch );
    SW_REQUIRE_TRUE( pScratch != nullptr );
    SW_EXPECT_TRUE( pScratch->_type == RenderGraphResourceType::Transient );
    SW_EXPECT_EQUAL( size_t( 1 ), pScratch->_firstPassIndex );
    SW_EXPECT_EQUAL( size_t( 2 ), pScratch->_lastPassIndex );

    // 선언은 clear 와 함께 잊는다 — 다음 파이프라인의 같은 이름은 다시 선언해야 한다.
    graph.clear();
    SW_EXPECT_TRUE( RenderGraphTestAccess::getResourceType( graph, history ) == RenderGraphResourceType::Transient );
}

/**
 * @brief [RenderGraphTest] 비동기 큐 계획 — 그래프 안의 뒤 그래픽스 패스와 자원을 나누지 않는 비동기 패스만 컴퓨트 큐에 남고, 나누는 패스는 그래픽스 큐로 내려간다
 * @details 변이: 내리지 않으면 Occl 이 컴퓨트 큐에 남아 그래프 끝에서 포크한 묶음보다 Cull 이 먼저 돌며 아직 쓰지 않은 타일을 읽는다.
 */
SW_TEST_CASE( RenderGraphTest, AsyncComputePlanKeepsOnlyPassesUnreadByGraphics )
{
    RenderGraph   graph;
    atomic<int32> callCount{ 0 };
    addQueueGraph( graph, callCount );
    graph.setAsyncComputeSupported( true );
    SW_REQUIRE_TRUE( graph.compile() );

    const vector<hashed_string>& listOrder = graph.getExecutionOrder();
    SW_REQUIRE_EQUAL( size_t( 6 ), listOrder.size() );
    SW_EXPECT_EQUAL( string( "Light" ), string( listOrder[1].c_str() ) );
    SW_EXPECT_EQUAL( string( "Occl" ), string( listOrder[3].c_str() ) );
    SW_EXPECT_EQUAL( string( "Probe" ), string( listOrder[4].c_str() ) );

    const vector<RHIQueueType> listQueue = collectPlannedQueues( graph );
    SW_REQUIRE_EQUAL( size_t( 6 ), listQueue.size() );
    SW_EXPECT_TRUE( graph.hasAsyncBatch() );
    SW_EXPECT_TRUE( listQueue[0] == RHIQueueType::Graphics );
    SW_EXPECT_TRUE( listQueue[1] == RHIQueueType::AsyncCompute ); // Light — 읽는 쪽(Probe)도 컴퓨트 큐다
    SW_EXPECT_TRUE( listQueue[2] == RHIQueueType::Graphics );
    SW_EXPECT_TRUE( listQueue[3] == RHIQueueType::Graphics ); // Occl — Cull 이 읽는다
    SW_EXPECT_TRUE( listQueue[4] == RHIQueueType::AsyncCompute );
    SW_EXPECT_TRUE( listQueue[5] == RHIQueueType::Graphics );
}

/**
 * @brief [RenderGraphTest] 비동기 큐가 없는 디바이스는 AsyncCompute 로 선언한 패스도 그래픽스로 계획한다 — 같은 순서, 묶음 없음(능력 표가 정한 길)
 */
SW_TEST_CASE( RenderGraphTest, AsyncComputeWithoutCapabilityRunsOnGraphics )
{
    RenderGraph   graph;
    atomic<int32> callCount{ 0 };
    addQueueGraph( graph, callCount );
    SW_REQUIRE_TRUE( graph.compile() ); // 기본은 지원하지 않음
    SW_EXPECT_FALSE( graph.hasAsyncBatch() );
    const vector<RHIQueueType> listQueue = collectPlannedQueues( graph );
    SW_EXPECT_EQUAL( size_t( 6 ), listQueue.size() );
    for ( const RHIQueueType queue : listQueue )
    {
        SW_EXPECT_TRUE( queue == RHIQueueType::Graphics );
    }
}

/**
 * @brief [RenderGraphTest] 그래프 안에서 아무도 읽지 않는 비동기 패스는 컴퓨트 큐에 남는다 — 결과를 읽는 쪽(뷰 그래프)이 그래프 밖이다
 */
SW_TEST_CASE( RenderGraphTest, UnreadAsyncPassStaysOnTheComputeQueue )
{
    RenderGraph graph;
    graph.addPass( hashed_string( "Anim" ), { RenderGraphBufferUAV{ hashed_string( "InstanceBuffer" ) } } );
    graph.addPass( hashed_string( "Probe" ), { RenderGraphBufferUAV{ hashed_string( "ProbeIrradiance" ) } }, {}, RHIQueueType::AsyncCompute );
    graph.setAsyncComputeSupported( true );
    SW_REQUIRE_TRUE( graph.compile() );
    SW_EXPECT_TRUE( graph.hasAsyncBatch() );
    const vector<RHIQueueType> listQueue = collectPlannedQueues( graph );
    SW_REQUIRE_EQUAL( size_t( 2 ), listQueue.size() );
    SW_EXPECT_TRUE( listQueue[1] == RHIQueueType::AsyncCompute );
}

/**
 * @brief [RenderGraphTest] 그래픽스로 내려간 패스가 읽는 앞 비동기 패스도 함께 내려간다 — 내린 패스는 그래프 끝의 묶음보다 먼저 돌아 묶음이 쓸 값을 읽을 수 없다
 * @details 변이: 한 번만 훑으면 Sim 이 컴퓨트 큐에 남아 Sort(그래픽스)가 아직 쓰지 않은 입자를 읽는다.
 */
SW_TEST_CASE( RenderGraphTest, LoweredAsyncPassLowersItsAsyncProducers )
{
    RenderGraph graph;
    graph.addPass( hashed_string( "Sim" ), { RenderGraphBufferUAV{ hashed_string( "Particles" ) } }, {}, RHIQueueType::AsyncCompute );
    graph.addPass( hashed_string( "Sort" ), { RenderGraphBufferSRV{ hashed_string( "Particles" ) }, RenderGraphBufferUAV{ hashed_string( "ParticleOrder" ) } }, {}, RHIQueueType::AsyncCompute );
    graph.addPass( hashed_string( "Draw" ), { RenderGraphBufferSRV{ hashed_string( "ParticleOrder" ) }, RenderGraphRenderTarget{ hashed_string( "SceneColor" ) } } );
    graph.addPass( hashed_string( "Probe" ), { RenderGraphBufferUAV{ hashed_string( "ProbeIrradiance" ) } }, {}, RHIQueueType::AsyncCompute );
    graph.setAsyncComputeSupported( true );
    SW_REQUIRE_TRUE( graph.compile() );

    const vector<hashed_string>& listOrder = graph.getExecutionOrder();
    const vector<RHIQueueType>   listQueue = collectPlannedQueues( graph );
    SW_REQUIRE_EQUAL( size_t( 4 ), listOrder.size() );
    SW_REQUIRE_EQUAL( size_t( 4 ), listQueue.size() );
    const hashed_string probe( "Probe" );
    for ( size_t orderIndex = 0; orderIndex < listOrder.size(); ++orderIndex )
    {
        const RHIQueueType expected = listOrder[orderIndex] == probe ? RHIQueueType::AsyncCompute : RHIQueueType::Graphics;
        SW_EXPECT_TRUE( listQueue[orderIndex] == expected );
    }
    SW_EXPECT_TRUE( graph.hasAsyncBatch() );
}

/**
 * @brief [RenderGraphTest] 비동기 패스가 그래프 직후에 읽히는 자원에 닿으면 그 프레임은 모두 그래픽스 큐로 계획하고, 목록에서 빠지면 다시 컴퓨트 큐로 돌아간다(전체 계획 · 부분 계획 모두)
 * @details 변이: 목록을 보지 않으면 포크 직후 조인하는 묶음이 남고, 닿은 패스만 내리면 Probe 가 남는다. 계획을 패스 상태로만 다시 쓰면 앞 프레임의 큐가 남아 목록이 바뀐 줄에서 진다.
 */
SW_TEST_CASE( RenderGraphTest, ReadsAfterGraphKeepThePlanOnGraphics )
{
    atomic<int32>       callCount{ 0 };
    RenderGraph         graph;
    const hashed_string arrName[] = { hashed_string( "LightBuffer" ), hashed_string( "ProbeIrradiance" ), hashed_string( "CullResults" ) };
    for ( const hashed_string& name : arrName )
    {
        graph.declareResource( name, RenderGraphResourceType::Persistent );
    }
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Particles" ), { RenderGraphBufferUAV{ arrName[0] } }, makeCountingPass( callCount ), RHIQueueType::AsyncCompute, 0 ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Probe" ), { RenderGraphBufferUAV{ arrName[1] } }, makeCountingPass( callCount ), RHIQueueType::AsyncCompute, 1 ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Cull" ), { RenderGraphBufferUAV{ arrName[2] } }, makeCountingPass( callCount ), RHIQueueType::Graphics, 2 ) );
    graph.setAsyncComputeSupported( true );
    SW_REQUIRE_TRUE( graph.compile() );

    test::FakeRHIDevice device;
    device._bAsyncCompute                 = SW_TRUE;
    unique_ptr<IRHICommandList> pGraphics = device.createCommandList();
    pGraphics->beginCommandList();
    RHIStructuredBuffer buffer{};
    buffer._buffer           = RHIBufferHandle{ 1 };
    buffer._elementSize      = 8;
    buffer._capacityElements = 16;
    RenderGraphExecutionContext context;
    for ( const size_t registeredCount : { size_t( 3 ), size_t( 2 ) } ) // 셋이면 전체 계획, 둘이면 Cull 이 빠진 부분 계획
    {
        RenderGraphImportedResourceTable table;
        for ( size_t nameIndex = 0; nameIndex < registeredCount; ++nameIndex )
        {
            table.registerBuffer( arrName[nameIndex], 0, buffer, RenderGraphAccess::ShaderRead );
        }
        graph.setReadsAfterGraph( {} );
        graph.selectPlanForRegistered( table );
        SW_EXPECT_TRUE( graph.hasAsyncBatch() );

        graph.setReadsAfterGraph( { arrName[0] } );
        graph.selectPlanForRegistered( table );
        SW_EXPECT_FALSE( graph.hasAsyncBatch() );
        const vector<RHIQueueType> listQueue = collectPlannedQueues( graph );
        SW_EXPECT_EQUAL( registeredCount, listQueue.size() );
        for ( const RHIQueueType queue : listQueue )
        {
            SW_EXPECT_TRUE( queue == RHIQueueType::Graphics );
        }
        SW_REQUIRE_TRUE( graph.executeOnQueues( context, device, *pGraphics, nullptr, RenderGraphFinalJoin::Deferred ) );
        SW_EXPECT_TRUE( device._listQueueEvent.empty() );
        SW_EXPECT_FALSE( RenderGraphTestAccess::hasPendingAsync( graph ) );

        graph.setReadsAfterGraph( { arrName[2] } ); // 비동기 패스가 선언하지 않은 자원은 겹침을 막지 않는다
        graph.selectPlanForRegistered( table );
        SW_EXPECT_TRUE( graph.hasAsyncBatch() );
    }
    SW_EXPECT_EQUAL( 5, callCount.load() );
}

/**
 * @brief [RenderGraphTest] 비동기 묶음이 지난 프레임에 디스패치한 스레드 수가 문턱보다 적으면 그래픽스 큐에서 돌고, 닿으면 컴퓨트 큐로 가며, 줄면 돌아온다. 도는 계획이 바뀌어도 잰 값은 패스에 남는다
 * @details 변이: 묶음이 없는 프레임을 재지 않으면 셋째 줄이 그래픽스에 머물고, 패스마다 문턱을 보면(합이 아니라) 셋째 줄에서 묶음이 없다. 후보가 아닌 Cull 의 일을 세면 첫 줄 뒤가 컴퓨트 큐다.
 */
SW_TEST_CASE( RenderGraphTest, SmallAsyncBatchStaysOnGraphics )
{
    const hashed_string arrName[] = { hashed_string( "LightGrid" ), hashed_string( "ProbeIrradiance" ), hashed_string( "CullResults" ) };
    uint32              arrThreadCount[] = { 256u, 256u, 100000u }; // 패스 번호마다 이번 프레임의 디스패치 스레드 수
    RenderGraph         graph;
    for ( uint32 passIndex = 0; passIndex < 3u; ++passIndex )
    {
        graph.declareResource( arrName[passIndex], RenderGraphResourceType::Persistent );
        const RenderGraphPassExecuteFunction record = SW_DELEGATE_LAMBDA( RenderGraphPassExecuteFunction, [&arrThreadCount]( const RenderGraphPassContext& context )
        { context.getCommandList()->dispatchThreads( arrThreadCount[context._payload], 1, 1 ); } );
        SW_REQUIRE_TRUE( graph.addPass( arrName[passIndex], { RenderGraphBufferUAV{ arrName[passIndex] } }, record, passIndex < 2u ? RHIQueueType::AsyncCompute : RHIQueueType::Graphics, passIndex ) );
    }
    graph.setAsyncComputeSupported( true );
    graph.setMinAsyncThreadCount( 4096 );
    SW_REQUIRE_TRUE( graph.compile() );

    test::FakeRHIDevice device;
    device._bAsyncCompute                 = SW_TRUE;
    unique_ptr<IRHICommandList> pGraphics = device.createCommandList();
    unique_ptr<IRHICommandList> pAsync    = device.createAsyncComputeCommandList();
    pGraphics->beginCommandList();
    RHIStructuredBuffer buffer{};
    buffer._buffer           = RHIBufferHandle{ 1 };
    buffer._elementSize      = 8;
    buffer._capacityElements = 16;
    RenderGraphExecutionContext context;
    const auto                  runFrame = [&]( uint32 lightThreads, uint32 probeThreads, size_t registeredCount )
    {
        arrThreadCount[0] = lightThreads;
        arrThreadCount[1] = probeThreads;
        RenderGraphImportedResourceTable table;
        for ( size_t nameIndex = 0; nameIndex < registeredCount; ++nameIndex )
        {
            table.registerBuffer( arrName[nameIndex], 0, buffer, RenderGraphAccess::ShaderRead );
        }
        graph.selectPlanForRegistered( table );
        device._listQueueEvent.clear();
        SW_EXPECT_TRUE( graph.executeOnQueues( context, device, *pGraphics, pAsync.get() ) );
        return joinQueueTypes( device );
    };
    SW_EXPECT_EQUAL( string(), runFrame( 256, 256, 3 ) );        // 아직 재지 않았다
    SW_EXPECT_EQUAL( string(), runFrame( 2048, 2048, 3 ) );      // 지난 프레임은 512
    SW_EXPECT_EQUAL( string( "GFGJ" ), runFrame( 256, 256, 3 ) ); // 지난 프레임의 합이 문턱이다 — 하나만으로는 모자란다
    SW_EXPECT_EQUAL( string(), runFrame( 4096, 256, 3 ) );       // 컴퓨트 큐에서 잰 값도 이어진다
    SW_EXPECT_EQUAL( string( "GFGJ" ), runFrame( 256, 256, 2 ) ); // Cull 이 빠진 새 계획도 패스에 적힌 값으로 고른다
    SW_EXPECT_EQUAL( string(), runFrame( 256, 256, 2 ) );
}

/**
 * @brief [RenderGraphTest] 켜짐 조합이 계획 상한을 넘게 지나가도 계속 고르는 조합의 계획은 남는다(가장 오래 고르지 않은 것부터 버린다)
 * @details 변이: 상한에서 전체 계획만 남기고 비우면 자주 쓰는 조합도 `selectPlan` 이 false 라 다시 짓고, 고른 계획을 뒤로 옮기지 않으면 먼저 지은 순서로 버려진다.
 */
SW_TEST_CASE( RenderGraphTest, FrequentPlanSurvivesThePlanCacheLimit )
{
    constexpr uint32 kPassCount = 7; // 조합 2^7 = 128 — 계획 상한(64)을 넘는다
    const utf8*      arrPass[]  = { "P0", "P1", "P2", "P3", "P4", "P5", "P6" };
    atomic<int32>    callCount{ 0 };
    RenderGraph      graph;
    for ( uint32 passIndex = 0; passIndex < kPassCount; ++passIndex )
    {
        SW_REQUIRE_TRUE( graph.addPass( hashed_string( arrPass[passIndex] ), { RenderGraphRenderTarget{ hashed_string( "Color" ) } }, makeCountingPass( callCount ), RHIQueueType::Graphics, passIndex ) );
    }
    SW_REQUIRE_TRUE( graph.compile() );
    const auto makeState = []( uint32 mask )
    {
        vector<uint8> listState( kPassCount, uint8{ 0 } );
        for ( uint32 passIndex = 0; passIndex < kPassCount; ++passIndex )
        {
            listState[passIndex] = static_cast<uint8>( ( mask >> passIndex ) & 1u );
        }
        return listState;
    };
    graph.addPlan( makeState( 1u ), {} ); // 0 번 패스만 빠진 계획 — 프레임마다 고르는 조합이다
    for ( uint32 mask = 2; mask < ( 1u << kPassCount ); ++mask )
    {
        SW_REQUIRE_FALSE( graph.selectPlan( makeState( mask ) ) );
        graph.addPlan( makeState( mask ), {} );
        SW_REQUIRE_TRUE( graph.selectPlan( makeState( 1u ) ) );
        SW_REQUIRE_EQUAL( size_t{ kPassCount - 1u }, collectPlannedQueues( graph ).size() ); // 고른 것이 그 계획이다
    }
    SW_EXPECT_FALSE( graph.selectPlan( makeState( 2u ) ) ); // 다시 고르지 않은 조합은 버렸다
}

/**
 * @brief [RenderGraphTest] 큐 계획대로 기록하면 비동기 패스를 리스트 하나에 모아 마지막 패스 뒤에 한 번 포크하고, 조인 앞에서 그래픽스를 넘긴 뒤 기다린다 — 큐 사건 순서와 기록한 리스트를 본다
 * @details 변이: 비동기 패스마다 포크하면 F 가 둘이다. 마지막 비동기 패스(Probe) 바로 뒤에 내면 사건 순서는 같지만, 맨 뒤 그래픽스 패스(Last)가 기록될 때 이미 사건이 있다.
 */
SW_TEST_CASE( RenderGraphTest, ExecuteOnQueuesForksOnceAfterTheLastPass )
{
    test::FakeRHIDevice device;
    RenderGraph         graph;
    atomic<int32>       callCount{ 0 };
    addQueueGraph( graph, callCount );
    bool bForkedBeforeLast = true;
    graph.addPass( hashed_string( "Last" ), { RenderGraphBufferSRV{ hashed_string( "CullResults" ) }, RenderGraphRenderTarget{ hashed_string( "SceneColor" ) } },
                   SW_DELEGATE_LAMBDA( RenderGraphPassExecuteFunction, [&device, &bForkedBeforeLast]( const RenderGraphPassContext& )
    { bForkedBeforeLast = device._listQueueEvent.empty() == false; } ) );
    graph.setAsyncComputeSupported( true );
    SW_REQUIRE_TRUE( graph.compile() );

    device._bAsyncCompute                 = SW_TRUE;
    unique_ptr<IRHICommandList> pGraphics = device.createCommandList();
    unique_ptr<IRHICommandList> pAsync    = device.createAsyncComputeCommandList();
    RenderGraphExecutionContext context;
    pGraphics->beginCommandList();
    SW_REQUIRE_TRUE( graph.executeOnQueues( context, device, *pGraphics, pAsync.get() ) );
    SW_EXPECT_EQUAL( 6, callCount.load() );
    SW_EXPECT_FALSE( bForkedBeforeLast );
    SW_EXPECT_TRUE( static_cast<test::FakeRHICommandList*>( pGraphics.get() )->_bOpen == SW_TRUE ); // 열린 채로 돌려준다

    // G F1 G J1 — 그래프의 그래픽스 패스를 모두 넘긴 뒤 묶음을 내고, 조인에서 넘긴 뒤 기다린다.
    const char   arrType[]  = { 'G', 'F', 'G', 'J' };
    const uint64 arrValue[] = { 0, 1, 0, 1 };
    SW_REQUIRE_EQUAL( size_t( 4 ), device._listQueueEvent.size() );
    for ( size_t eventIndex = 0; eventIndex < device._listQueueEvent.size(); ++eventIndex )
    {
        SW_EXPECT_EQUAL( arrType[eventIndex], device._listQueueEvent[eventIndex]._type );
        SW_EXPECT_EQUAL( arrValue[eventIndex], device._listQueueEvent[eventIndex]._value );
    }
    // 비동기 리스트는 한 번 열고 닫았다(Light · Probe 가 한 묶음).
    SW_EXPECT_EQUAL( uint32( 1 ), static_cast<test::FakeRHICommandList*>( pAsync.get() )->_beginCount );
    SW_EXPECT_EQUAL( uint32( 1 ), static_cast<test::FakeRHICommandList*>( pAsync.get() )->_endCount );
}

/**
 * @brief [RenderGraphTest] 쓰는 자원이 등록되지 않은 패스는 빠지고, 도는 패스가 없는 비동기 묶음은 포크 · 조인이 없다
 */
SW_TEST_CASE( RenderGraphTest, UnregisteredPassesSkipTheAsyncBatch )
{
    RenderGraph         graph;
    atomic<int32>       callCount{ 0 };
    const hashed_string arrName[] = { hashed_string( "A" ), hashed_string( "B" ), hashed_string( "C" ) };
    for ( const hashed_string& name : arrName )
    {
        graph.declareResource( name, RenderGraphResourceType::Persistent );
    }
    SW_REQUIRE_TRUE( graph.addPass( arrName[0], { RenderGraphBufferUAV{ arrName[0] } }, makeCountingPass( callCount ), RHIQueueType::AsyncCompute, 0 ) );
    SW_REQUIRE_TRUE( graph.addPass( arrName[1], { RenderGraphBufferUAV{ arrName[1] } }, makeCountingPass( callCount ), RHIQueueType::AsyncCompute, 1 ) );
    SW_REQUIRE_TRUE( graph.addPass( arrName[2], { RenderGraphBufferUAV{ arrName[2] } }, makeCountingPass( callCount ), RHIQueueType::Graphics, 2 ) );
    graph.setAsyncComputeSupported( true );
    SW_REQUIRE_TRUE( graph.compile() );

    test::FakeRHIDevice device;
    device._bAsyncCompute                      = SW_TRUE;
    unique_ptr<IRHICommandList>      pGraphics = device.createCommandList();
    unique_ptr<IRHICommandList>      pAsync    = device.createAsyncComputeCommandList();
    RenderGraphImportedResourceTable table;
    RHIStructuredBuffer              buffer{};
    buffer._buffer           = RHIBufferHandle{ 1 };
    buffer._elementSize      = 8;
    buffer._capacityElements = 16;
    table.registerBuffer( arrName[2], 0, buffer, RenderGraphAccess::ShaderRead );
    graph.selectPlanForRegistered( table );
    RenderGraphExecutionContext context;
    pGraphics->beginCommandList();
    SW_REQUIRE_TRUE( graph.executeOnQueues( context, device, *pGraphics, pAsync.get() ) );
    SW_EXPECT_EQUAL( 1, callCount.load() );
    SW_EXPECT_TRUE( device._listQueueEvent.empty() );

    // 묶음의 첫 패스만 빠지면 포크 · 조인은 한 번씩이다.
    table.registerBuffer( arrName[1], 0, buffer, RenderGraphAccess::ShaderRead );
    graph.selectPlanForRegistered( table );
    SW_REQUIRE_TRUE( graph.executeOnQueues( context, device, *pGraphics, pAsync.get() ) );
    SW_EXPECT_EQUAL( 3, callCount.load() );
    SW_EXPECT_EQUAL( uint32( 1 ), static_cast<test::FakeRHICommandList*>( pAsync.get() )->_beginCount );
    SW_EXPECT_EQUAL( uint32( 1 ), static_cast<test::FakeRHICommandList*>( pAsync.get() )->_endCount );
    int32 submitCount = 0;
    int32 joinCount   = 0;
    for ( const auto& queueEvent : device._listQueueEvent )
    {
        submitCount += queueEvent._type == 'F' ? 1 : 0;
        joinCount += queueEvent._type == 'J' ? 1 : 0;
    }
    SW_EXPECT_EQUAL( 1, submitCount );
    SW_EXPECT_EQUAL( 1, joinCount );
}

/**
 * @brief [RenderGraphTest] 끝 조인을 미루면 그래프는 기다리지 않고, 다음 그래프의 겹침을 허락하지 않은 첫 패스 앞에서 조인한다. 들인 자원의 되돌림 전이도 조인 뒤에 나간다
 * @details 변이: 조인이 그래프 끝에 남으면 J 가 `executeOnQueues` 안에 있고, 되돌림 전이를 미루지 않으면 컴퓨트가 쓰는 버퍼를 그래픽스가 옮긴다.
 */
SW_TEST_CASE( RenderGraphTest, DeferredJoinWaitsForTheFirstConsumer )
{
    const hashed_string lightGrid( "LightGrid" );
    atomic<int32>       callCount{ 0 };
    RenderGraph         frame;
    RenderGraphTestAccess::importResource( frame, lightGrid, RHIViewableType::Buffer, RenderGraphAccess::ShaderRead );
    frame.addPass( hashed_string( "Light" ), { RenderGraphBufferUAV{ lightGrid } }, makeCountingPass( callCount ), RHIQueueType::AsyncCompute );
    frame.setAsyncComputeSupported( true );
    vector<RenderGraphAccess> listLightGridAccess;
    frame.setLevelPrologue( RenderGraphLevelPrologueFunction( [&listLightGridAccess, lightGrid]( const RenderGraphLevelContext& levelContext )
    {
        for ( const RenderGraphBarrier& barrier : *levelContext._pListBarrier )
        {
            if ( barrier._resource == lightGrid )
                listLightGridAccess.push_back( barrier._access );
        }
    } ) );
    SW_REQUIRE_TRUE( frame.compile() );

    bool        bPendingAtShadow = false;
    bool        bPendingAtOpaque = true;
    RenderGraph view;
    view.addPass( hashed_string( "Shadow" ), { RenderGraphRenderTarget{ hashed_string( "ShadowMap" ) } }, makePendingProbe( frame, bPendingAtShadow ) );
    view.addPass( hashed_string( "Opaque" ), { RenderGraphTextureSRV{ hashed_string( "ShadowMap" ) }, RenderGraphRenderTarget{ hashed_string( "SceneColor" ) } }, makePendingProbe( frame, bPendingAtOpaque ) );
    view.allowAsyncOverlap( hashed_string( "Shadow" ) );
    view.setAsyncProducer( &frame );
    SW_REQUIRE_TRUE( view.compile() );

    test::FakeRHIDevice device;
    device._bAsyncCompute                 = SW_TRUE;
    unique_ptr<IRHICommandList> pGraphics = device.createCommandList();
    unique_ptr<IRHICommandList> pAsync    = device.createAsyncComputeCommandList();
    RenderGraphExecutionContext frameContext;
    pGraphics->beginCommandList();
    SW_REQUIRE_TRUE( frame.executeOnQueues( frameContext, device, *pGraphics, pAsync.get(), RenderGraphFinalJoin::Deferred ) );
    SW_EXPECT_EQUAL( string( "GF" ), joinQueueTypes( device ) );
    SW_EXPECT_TRUE( RenderGraphTestAccess::hasPendingAsync( frame ) );
    SW_EXPECT_TRUE( RenderGraphTestAccess::isPendingResource( frame, lightGrid ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), listLightGridAccess.size() ); // UAV 로 옮긴 것만
    SW_EXPECT_TRUE( listLightGridAccess[0] == RenderGraphAccess::UnorderedAccess );

    RenderGraphExecutionContext viewContext;
    SW_REQUIRE_TRUE( view.execute( viewContext, pGraphics.get() ) );
    SW_EXPECT_TRUE( bPendingAtShadow );
    SW_EXPECT_FALSE( bPendingAtOpaque );
    SW_EXPECT_EQUAL( string( "GFGJ" ), joinQueueTypes( device ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), listLightGridAccess.size() );
    SW_EXPECT_TRUE( listLightGridAccess[1] == RenderGraphAccess::ShaderRead );
    frame.joinPendingAsync( nullptr ); // 남은 것이 없으면 아무것도 하지 않는다
    SW_EXPECT_EQUAL( string( "GFGJ" ), joinQueueTypes( device ) );
}

/**
 * @brief [RenderGraphTest] 겹침을 허락한 패스도 남은 묶음의 자원을 선언해 부딪치면 앞에서 조인한다 — 이어 기록하면 열린 리스트를 잘라서, 조각으로 나누면 그 레벨 앞에서 갈라 앞 그래프의 리스트로
 * @details 변이: 조인하는 자리에서 조각을 가르지 않으면 둘째 실행의 큐 차례 단언이 진다(읽는 패스가 기다리지 않은 리스트에 든다).
 */
SW_TEST_CASE( RenderGraphTest, DeferredJoinFollowsDeclaredHazardsInParallelExecution )
{
    const hashed_string lightGrid( "LightGrid" );
    atomic<int32>       callCount{ 0 };
    RenderGraph         frame;
    frame.addPass( hashed_string( "Light" ), { RenderGraphBufferUAV{ lightGrid } }, makeCountingPass( callCount ), RHIQueueType::AsyncCompute );
    frame.setAsyncComputeSupported( true );
    SW_REQUIRE_TRUE( frame.compile() );

    bool        bPendingAtShadow = false;
    bool        bPendingAtReader = true;
    RenderGraph view;
    view.addPass( hashed_string( "Shadow" ), { RenderGraphRenderTarget{ hashed_string( "ShadowMap" ) } }, makePendingProbe( frame, bPendingAtShadow ) );
    view.addPass( hashed_string( "Reader" ), { RenderGraphTextureSRV{ hashed_string( "ShadowMap" ) }, RenderGraphBufferSRV{ lightGrid }, RenderGraphRenderTarget{ hashed_string( "SceneColor" ) } }, makePendingProbe( frame, bPendingAtReader ) );
    view.allowAsyncOverlap( hashed_string( "Shadow" ) );
    view.allowAsyncOverlap( hashed_string( "Reader" ) );
    view.setAsyncProducer( &frame );
    view.declareResource( lightGrid, RenderGraphResourceType::External ); // 앞 그래프가 채운다 — 뷰 그래프에서는 읽기만 한다
    SW_REQUIRE_TRUE( view.compile() );

    test::FakeRHIDevice device;
    device._bAsyncCompute                 = SW_TRUE;
    unique_ptr<IRHICommandList> pGraphics = device.createCommandList();
    unique_ptr<IRHICommandList> pAsync    = device.createAsyncComputeCommandList();
    RenderGraphExecutionContext frameContext;
    pGraphics->beginCommandList();
    SW_REQUIRE_TRUE( frame.executeOnQueues( frameContext, device, *pGraphics, pAsync.get(), RenderGraphFinalJoin::Deferred ) );

    RenderGraphExecutionContext viewContext;
    SW_REQUIRE_TRUE( view.executeParallel( viewContext, engine::EngineScopeUtil::getSubsystem<TaskSubsystem>(), device ) );
    SW_EXPECT_TRUE( bPendingAtShadow );
    SW_EXPECT_FALSE( bPendingAtReader );
    // 프레임 G F, 그림자까지 이어 기록한 리스트 G, 조인 J, 같은 리스트에 이어 기록한 읽는 패스 G — 조인이 따로 낸 빈 리스트가 없다.
    SW_EXPECT_EQUAL( string( "GFGJG" ), joinQueueTypes( device ) );

    // 잰 값이 큰 그래프는 조각으로 나눈다.
    ManualClock clock{ MonotonicMilliseconds{ 0 } };
    RenderGraph chunkView;
    chunkView.addPass( hashed_string( "Shadow" ), { RenderGraphRenderTarget{ hashed_string( "ShadowMap" ) } }, makeTimedPass( clock, kLongPassCost ) );
    chunkView.addPass( hashed_string( "Reader" ), { RenderGraphTextureSRV{ hashed_string( "ShadowMap" ) }, RenderGraphBufferSRV{ lightGrid }, RenderGraphRenderTarget{ hashed_string( "SceneColor" ) } }, makeTimedPass( clock, kLongPassCost ) );
    chunkView.allowAsyncOverlap( hashed_string( "Shadow" ) );
    chunkView.allowAsyncOverlap( hashed_string( "Reader" ) );
    chunkView.setAsyncProducer( &frame );
    chunkView.declareResource( lightGrid, RenderGraphResourceType::External );
    SW_REQUIRE_TRUE( chunkView.compile() );
    TaskSubsystem taskManager;
    SW_REQUIRE_TRUE( taskManager.initialize( 2 ) );
    // 첫 실행은 이어 기록하며 잰다. 둘째는 그림자 조각 G, 앞 그래프의 리스트로 낸 조인 G J G, 읽는 조각 G 다.
    for ( const utf8* const pExpected : { "GFGJG", "GFGGJGG" } )
    {
        device._listQueueEvent.clear();
        SW_REQUIRE_TRUE( frame.executeOnQueues( frameContext, device, *pGraphics, pAsync.get(), RenderGraphFinalJoin::Deferred ) );
        SW_REQUIRE_TRUE( chunkView.executeParallel( viewContext, taskManager, device, clock ) );
        SW_EXPECT_EQUAL( string( pExpected ), joinQueueTypes( device ) );
        SW_EXPECT_FALSE( RenderGraphTestAccess::hasPendingAsync( frame ) );
    }
}

/**
 * @brief [RenderGraphTest] 큐 계획은 도는 패스로 짠다 — 비동기 결과를 읽는 그래픽스 패스가 빠지면 컴퓨트 큐에 남고, 돌면 그래픽스 큐로 내려가 포크 · 조인이 없다
 */
SW_TEST_CASE( RenderGraphTest, SkippedConsumerKeepsTheAsyncPassOnTheComputeQueue )
{
    atomic<int32>       callCount{ 0 };
    RenderGraph         graph;
    const hashed_string arrName[] = { hashed_string( "A" ), hashed_string( "C" ) };
    for ( const hashed_string& name : arrName )
    {
        graph.declareResource( name, RenderGraphResourceType::Persistent );
    }
    SW_REQUIRE_TRUE( graph.addPass( arrName[0], { RenderGraphBufferUAV{ arrName[0] } }, makeCountingPass( callCount ), RHIQueueType::AsyncCompute, 0 ) );
    SW_REQUIRE_TRUE( graph.addPass( arrName[1], { RenderGraphBufferSRV{ arrName[0] }, RenderGraphBufferUAV{ arrName[1] } }, makeCountingPass( callCount ), RHIQueueType::Graphics, 1 ) );
    graph.setAsyncComputeSupported( true );
    SW_REQUIRE_TRUE( graph.compile() );

    test::FakeRHIDevice device;
    device._bAsyncCompute                      = SW_TRUE;
    unique_ptr<IRHICommandList>      pGraphics = device.createCommandList();
    unique_ptr<IRHICommandList>      pAsync    = device.createAsyncComputeCommandList();
    RenderGraphImportedResourceTable table;
    RHIStructuredBuffer              buffer{};
    buffer._buffer           = RHIBufferHandle{ 1 };
    buffer._elementSize      = 8;
    buffer._capacityElements = 16;
    table.registerBuffer( arrName[0], 0, buffer, RenderGraphAccess::ShaderRead );
    graph.selectPlanForRegistered( table );
    RenderGraphExecutionContext context;
    pGraphics->beginCommandList();
    SW_REQUIRE_TRUE( graph.executeOnQueues( context, device, *pGraphics, pAsync.get(), RenderGraphFinalJoin::Deferred ) );
    SW_EXPECT_EQUAL( string( "GF" ), joinQueueTypes( device ) );
    SW_EXPECT_TRUE( RenderGraphTestAccess::hasPendingAsync( graph ) );
    graph.joinPendingAsync( pGraphics.get() );
    SW_EXPECT_EQUAL( string( "GFGJ" ), joinQueueTypes( device ) );

    // 읽는 패스가 돌면 비동기 패스가 그래픽스 큐로 내려간다 — 큐 사건이 더 생기지 않고 남는 것이 없다.
    table.registerBuffer( arrName[1], 0, buffer, RenderGraphAccess::ShaderRead );
    graph.selectPlanForRegistered( table );
    SW_EXPECT_FALSE( graph.hasAsyncBatch() );
    SW_REQUIRE_TRUE( graph.executeOnQueues( context, device, *pGraphics, pAsync.get(), RenderGraphFinalJoin::Deferred ) );
    SW_EXPECT_EQUAL( 3, callCount.load() );
    SW_EXPECT_EQUAL( string( "GFGJ" ), joinQueueTypes( device ) );
    SW_EXPECT_FALSE( RenderGraphTestAccess::hasPendingAsync( graph ) );
}

/**
 * @brief [RenderGraphTest] 접근 핸들 — UAV 로 쓴 버퍼를 다음 레벨 둘이 SRV 로 읽으면 전이는 UAV 하나 · SRV 하나뿐이고(같은 레벨 읽기 여럿은 한 번), 간접 인자는 따로 옮긴다.
 *        결함이면 버퍼 전이를 패스 몸통이 손으로 내야 하고(빠뜨리면 DX12 · Vulkan 에서만 지난 내용을 읽는다), 같은 레벨 읽기마다 전이가 겹친다
 */
SW_TEST_CASE( RenderGraphTest, AccessHandlesInferBufferTransitions )
{
    RenderGraph         graph;
    const hashed_string culled( "CulledInstances" );
    const hashed_string args( "DrawArgs" );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Cull" ), { RenderGraphBufferUAV{ culled }, RenderGraphBufferUAV{ args } } ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "ShadeA" ), { RenderGraphBufferSRV{ culled }, RenderGraphIndirectArgs{ args } } ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "ShadeB" ), { RenderGraphBufferSRV{ culled }, RenderGraphRenderTarget{ hashed_string( "Color" ) } } ) );
    SW_REQUIRE_TRUE( graph.compile() );
    SW_REQUIRE_EQUAL( size_t{ 2 }, graph.getExecutionLevels().size() ); // Cull, 그리고 ShadeA · ShadeB 가 한 레벨

    vector<RenderGraphBarrier> listBarrier;
    collectIssuedBarriers( graph, listBarrier );
    RenderGraphExecutionContext context;
    SW_REQUIRE_TRUE( graph.execute( context ) );

    const vector<RenderGraphBarrier> listCulled = findBarriersFor( listBarrier, culled );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listCulled.size() );
    SW_EXPECT_TRUE( listCulled[0]._access == RenderGraphAccess::UnorderedAccess );
    SW_EXPECT_TRUE( listCulled[0]._viewable == RHIViewableType::Buffer );
    SW_EXPECT_TRUE( listCulled[1]._access == RenderGraphAccess::ShaderRead );
    SW_EXPECT_TRUE( listCulled[1]._before == RenderGraphAccess::UnorderedAccess );
    const vector<RenderGraphBarrier> listArgsBarrier = findBarriersFor( listBarrier, args );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listArgsBarrier.size() );
    SW_EXPECT_TRUE( listArgsBarrier[1]._access == RenderGraphAccess::IndirectArgs );
    SW_EXPECT_TRUE( context.findAccess( culled ) == RenderGraphAccess::ShaderRead );
}

/**
 * @brief [RenderGraphTest] UAV 를 레벨을 건너 잇따라 쓰면 상태는 그대로 UAV 이고 UAV 배리어 하나가 든다 — HZB 밉 사슬 · 컬링 → 정렬 자리.
 *        결함이면 둘째 디스패치가 첫째의 쓰기를 기다리지 않는다
 */
SW_TEST_CASE( RenderGraphTest, ChainedUnorderedAccessGetsUAVBarrier )
{
    RenderGraph         graph;
    const hashed_string keys( "SortKeys" );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Build" ), { RenderGraphBufferUAV{ keys } } ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Sort" ), { RenderGraphBufferUAV{ keys } } ) );
    SW_REQUIRE_TRUE( graph.compile() );

    vector<RenderGraphBarrier> listBarrier;
    collectIssuedBarriers( graph, listBarrier );
    RenderGraphExecutionContext context;
    SW_REQUIRE_TRUE( graph.execute( context ) );
    const vector<RenderGraphBarrier> listKeyBarrier = findBarriersFor( listBarrier, keys );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listKeyBarrier.size() );
    SW_EXPECT_EQUAL( uint8{ 0 }, listKeyBarrier[0]._bUAVBarrier ); // 처음 보는 자원 — 전이
    SW_EXPECT_EQUAL( uint8{ 1 }, listKeyBarrier[1]._bUAVBarrier );
    SW_EXPECT_TRUE( listKeyBarrier[1]._access == RenderGraphAccess::UnorderedAccess );
}

/**
 * @brief [RenderGraphTest] 들인 버퍼(`importResource`)는 처음 접근에서 시작해 그 접근으로 끝난다 — 같은 접근으로 읽으면 전이가 없고, 다른 접근이면 첫 사용과 끝에 전이 하나씩이다(언리얼 RegisterExternalBuffer · 끝 접근).
 *        결함이면 그래프 밖 버퍼가 프레임마다 첫 사용에서 쓸데없는 전이를 받거나, 다음 사용자가 끝 상태를 모른다
 */
SW_TEST_CASE( RenderGraphTest, ImportedResourceStartsInItsInitialAccess )
{
    RenderGraph         graph;
    const hashed_string grid( "LightGrid" );
    const hashed_string args( "CullArgs" );
    RenderGraphTestAccess::importResource( graph, grid, RHIViewableType::Buffer, RenderGraphAccess::ShaderRead );
    RenderGraphTestAccess::importResource( graph, args, RHIViewableType::Buffer, RenderGraphAccess::ShaderRead );
    SW_EXPECT_TRUE( RenderGraphTestAccess::getResourceType( graph, grid ) == RenderGraphResourceType::External );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Lighting" ), { RenderGraphBufferSRV{ grid }, RenderGraphIndirectArgs{ args } } ) );
    SW_REQUIRE_TRUE( graph.compile() );

    vector<RenderGraphBarrier> listBarrier;
    collectIssuedBarriers( graph, listBarrier );
    RenderGraphExecutionContext context;
    SW_REQUIRE_TRUE( graph.execute( context ) );
    SW_EXPECT_EQUAL( size_t{ 0 }, findBarriersFor( listBarrier, grid ).size() ); // 이미 그 접근
    const vector<RenderGraphBarrier> listArgsBarrier = findBarriersFor( listBarrier, args );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listArgsBarrier.size() );
    SW_EXPECT_TRUE( listArgsBarrier[0]._before == RenderGraphAccess::ShaderRead );
    SW_EXPECT_TRUE( listArgsBarrier[0]._access == RenderGraphAccess::IndirectArgs );
    SW_EXPECT_TRUE( listArgsBarrier[1]._access == RenderGraphAccess::ShaderRead ); // 끝에 들인 접근으로 되돌린다
    SW_EXPECT_TRUE( context.findAccess( grid ) == RenderGraphAccess::ShaderRead );
    SW_EXPECT_TRUE( context.findAccess( args ) == RenderGraphAccess::ShaderRead );

    // 다음 프레임도 들인 접근에서 다시 시작한다.
    listBarrier.clear();
    SW_REQUIRE_TRUE( graph.execute( context ) );
    SW_EXPECT_EQUAL( size_t{ 2 }, findBarriersFor( listBarrier, args ).size() );
}

/**
 * @brief [RenderGraphTest] 들인 텍스처의 첫 사용은 처음 접근과 같아도 전이를 요구한다 — 새로 만든 텍스처의 레이아웃은 백엔드만 안다. UAV 로 이어지는 들인 버퍼의 첫 사용은 UAV 배리어다
 * @details 결함이면 자동 노출 기록처럼 막 만든 텍스처를 DX12 COMMON · Vulkan UNDEFINED 그대로 읽거나, 프레임 그래프가 쓴 차례 표시를 뷰 그래프의 뒤 단계가 쓰기를 기다리지 않고 읽는다
 *          (같은 상태의 버퍼 전이는 백엔드가 건너뛴다). 변이: 텍스처도 심으면 첫 단언이, 버퍼를 심지 않으면 UAV 배리어 단언이 진다.
 */
SW_TEST_CASE( RenderGraphTest, ImportedTextureAlwaysTransitionsAndBufferChainsUAV )
{
    RenderGraph         graph;
    const hashed_string history( "AutoExposureHistory" );
    const hashed_string orders( "OccludedOrders" );
    RenderGraphTestAccess::importResource( graph, history, RHIViewableType::Texture, RenderGraphAccess::ShaderRead );
    RenderGraphTestAccess::importResource( graph, orders, RHIViewableType::Buffer, RenderGraphAccess::UnorderedAccess );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Tonemap" ), { RenderGraphTextureSRV{ history }, RenderGraphBufferUAV{ orders } } ) );
    SW_REQUIRE_TRUE( graph.compile() );

    vector<RenderGraphBarrier> listBarrier;
    collectIssuedBarriers( graph, listBarrier );
    RenderGraphExecutionContext context;
    SW_REQUIRE_TRUE( graph.execute( context ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, findBarriersFor( listBarrier, history ).size() );
    const vector<RenderGraphBarrier> listOrder = findBarriersFor( listBarrier, orders );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listOrder.size() );
    SW_EXPECT_EQUAL( uint8{ 1 }, listOrder[0]._bUAVBarrier );
}

/**
 * @brief [RenderGraphTest] 패스 안 전이의 끝 접근이 그래프의 추적 상태가 된다 — 다음 패스는 선언 접근이 아니라 남긴 접근에서 이어지고, 끝 접근이 들인 접근과 같으면 되돌림이 없다(직렬 · 병렬 · 이어 기록 같음)
 * @details 2 단계 가림의 뒤 단계가 HZB 를 셰이더 읽기로 남기고 화면 공간 반사가 다시 UAV 로 짓는 모양이다. 결함이면 그래프는 HZB 가 아직 UAV 라고 믿어 전이 대신 UAV 배리어만 내고,
 *          반사의 디스패치가 셰이더 읽기 상태의 버퍼에 쓴다(DX12 검증 오류). 변이: `recordPassBody` 가 끝 접근을 잇지 않으면 두 실행 모두 UAV 전이 단언이 진다.
 */
SW_TEST_CASE( RenderGraphTest, InPassTransitionBecomesTheTrackedAccess )
{
    const hashed_string hzb( "HZB" );
    RHIStructuredBuffer buffer{};
    buffer._buffer           = RHIBufferHandle{ 11 };
    buffer._elementSize      = 8;
    buffer._capacityElements = 16;
    RenderGraphImportedResourceTable table;
    table.registerBuffer( hzb, 0, buffer, RenderGraphAccess::ShaderRead );

    for ( const bool bParallel : { false, true } )
    {
        RenderGraph                          graph;
        const RenderGraphPassExecuteFunction buildAndRead = SW_DELEGATE_LAMBDA( RenderGraphPassExecuteFunction, [&table, &hzb]( const RenderGraphPassContext& context )
        {
            RenderGraphPassContext passContext = context;
            passContext._pResourceTable        = &table;
            passContext.transition( RenderGraphBufferUAV{ hzb }, RenderGraphAccess::ShaderRead );
        } );
        SW_REQUIRE_TRUE( graph.addPass( hashed_string( "LateOcclusion" ), { RenderGraphBufferUAV{ hzb } }, buildAndRead ) );
        SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Reflection" ), { RenderGraphBufferUAV{ hzb } }, buildAndRead ) );
        graph.importResources( table );
        SW_REQUIRE_TRUE( graph.compile() );
        vector<RenderGraphBarrier> listBarrier;
        collectIssuedBarriers( graph, listBarrier );
        RenderGraphExecutionContext context;
        test::FakeRHIDevice         device;
        test::FakeRHICommandList    cmd( 0 );
        SW_REQUIRE_TRUE( bParallel ? graph.executeParallel( context, engine::EngineScopeUtil::getSubsystem<TaskSubsystem>(), device ) : graph.execute( context, &cmd ) );
        const vector<RenderGraphBarrier> listHZB = findBarriersFor( listBarrier, hzb );
        SW_REQUIRE_EQUAL( size_t{ 2 }, listHZB.size() ); // 짓기마다 전이 하나 — 끝 접근이 등록 접근이라 되돌림이 없다
        for ( const RenderGraphBarrier& barrier : listHZB )
        {
            SW_EXPECT_TRUE( barrier._access == RenderGraphAccess::UnorderedAccess );
            SW_EXPECT_EQUAL( uint8{ 0 }, barrier._bUAVBarrier );
        }
        SW_EXPECT_TRUE( context.findAccess( hzb ) == RenderGraphAccess::ShaderRead );
    }
}

/**
 * @brief [RenderGraphTest] 조각으로 나눠 기록하면 들인 자원의 되돌림은 첫 조각의 리스트를 다시 열어 마지막에 낸다 — 첨부 등록(`registerAttachment`)은 들이지 않아 되돌리지 않는다
 * @details 결함이면 되돌림 전이가 이미 닫은 리스트에 들어가거나(기록 오류) 사라져 다음 프레임의 사용자가 다른 상태를 본다.
 *          변이: 되돌림 리스트를 제출하지 않으면 제출 수 단언이, 첨부를 들이면 되돌림 수 단언이 진다.
 */
SW_TEST_CASE( RenderGraphTest, ParallelExecutionReturnsImportsAfterTheLastChunk )
{
    const hashed_string grid( "LightGrid" );
    const hashed_string depth( "SceneDepth" );
    RHIStructuredBuffer buffer{};
    buffer._buffer           = RHIBufferHandle{ 21 };
    buffer._elementSize      = 8;
    buffer._capacityElements = 16;
    RenderGraphImportedResourceTable table;
    table.registerBuffer( grid, 0, buffer, RenderGraphAccess::ShaderRead );
    table.registerAttachment( depth, RHITextureHandle{ 22 } );

    ManualClock clock{ MonotonicMilliseconds{ 0 } };
    RenderGraph graph;
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "A" ), { RenderGraphBufferUAV{ grid }, RenderGraphDepthWrite{ depth } }, makeTimedPass( clock, kLongPassCost ) ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "B" ), { RenderGraphRenderTarget{ hashed_string( "OutB" ) } }, makeTimedPass( clock, kLongPassCost ) ) );
    graph.importResources( table );
    SW_REQUIRE_TRUE( graph.compile() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, graph.getExecutionLevels().size() );
    recordIssuedBarriers( graph );
    TaskSubsystem taskManager;
    SW_REQUIRE_TRUE( taskManager.initialize( 2 ) );
    test::FakeRHIDevice         device;
    RenderGraphExecutionContext context;
    SW_REQUIRE_TRUE( graph.executeParallel( context, taskManager, device, clock ) );
    SW_EXPECT_EQUAL( size_t( 1 ), device._listExecuted.size() ); // 이어 기록 — 되돌림도 같은 리스트다
    device._listExecuted.clear();
    device._listSubmittedNote.clear();
    SW_REQUIRE_TRUE( graph.executeParallel( context, taskManager, device, clock ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), device._listExecuted.size() ); // A · B · 되돌림
    SW_EXPECT_TRUE( device._listExecuted[2] == device._listExecuted[0] );
    vector<uint32> listGridAccess;
    uint32         depthBarrierCount = 0;
    for ( const test::FakeCommandNote& note : device._listSubmittedNote )
    {
        if ( note._pass.empty() && note._resource == grid )
            listGridAccess.push_back( note._access );
        if ( note._pass.empty() && note._resource == depth )
            ++depthBarrierCount;
    }
    SW_REQUIRE_EQUAL( size_t{ 2 }, listGridAccess.size() );
    SW_EXPECT_EQUAL( static_cast<uint32>( RenderGraphAccess::ShaderRead ), listGridAccess[1] );
    SW_EXPECT_TRUE( device._listSubmittedNote.back()._resource == grid ); // 되돌림이 맨 뒤다
    SW_EXPECT_EQUAL( 1u, depthBarrierCount );                             // 첨부 — 첫 쓰기만
    for ( const test::FakeRHICommandList* pList : device._listExecuted )
    {
        SW_EXPECT_TRUE( pList->_bOpen == SW_FALSE );
    }
}

/**
 * @brief [RenderGraphTest] 병렬 기록을 못 하는 디바이스도 `executeParallel` 이 모든 패스를 리스트 하나에 이어 기록해 낸다 — 패스가 리스트 없이 돌지 않는다
 * @details 예전에는 리스트 없는 `execute` 로 빠져 패스 몸통이 nullptr 리스트를 받고 조용히 아무것도 그리지 않았다.
 *          변이: 리스트 없이 부르면 이름을 적은 리스트가 없어 제출 수 단언이 진다.
 */
SW_TEST_CASE( RenderGraphTest, ExecuteParallelWithoutParallelRecordingChainsOneList )
{
    atomic<int32> countA{ 0 };
    atomic<int32> countB{ 0 };
    atomic<int32> countC{ 0 };
    RenderGraph   graph;
    addLevelGraph( graph, countA, countB, countC );
    SW_REQUIRE_TRUE( graph.compile() );
    test::FakeRHIDevice device;
    device._bParallelRecording = SW_FALSE;
    RenderGraphExecutionContext context;
    SW_REQUIRE_TRUE( graph.executeParallel( context, engine::EngineScopeUtil::getSubsystem<TaskSubsystem>(), device ) );
    SW_EXPECT_EQUAL( 1, countA.load() );
    SW_EXPECT_EQUAL( 1, countB.load() );
    SW_EXPECT_EQUAL( 1, countC.load() );
    SW_REQUIRE_EQUAL( size_t( 1 ), device._listExecuted.size() );
    SW_EXPECT_TRUE( device._listExecuted[0]->_passName == hashed_string( "B" ) );
    SW_EXPECT_TRUE( device._listExecuted[0]->_bOpen == SW_FALSE );
}

/**
 * @brief [RenderGraphTest] 일이 작으면 한 리스트에 이어 기록하고, 크면 레벨을 넘는 조각으로 나눠 병렬로 기록한다 — 어느 쪽이든 제출한 패스 차례와, 패스마다 앞서 나간 배리어 · 자원 상태가 같다
 * @details 조각 수는 지난 실행이 잰 기록 시간이 정한다. 시간은 패스 콜백이 손시계를 밀어 정하고, 견주는 기준은 첫 실행(이어 기록)이다. 들인 버퍼의 UAV 사슬(A → B → E)과 끝의 되돌림, 한 레벨이 조각 사이에서 갈리는 자리(B | C)가 함께 든다.
 *          변이: 마지막에 잰 값만 보면 한 번 튄 뒤의 조각 수 단언이, 둘째 조각부터 앞 조각의 끝 상태로 심지 않은 채 "이미 그 상태" 로 보면(첫 사용의 전이를 빼면) 배리어 단언이, 끝난 차례대로 제출하면 패스 차례 단언이 진다.
 */
SW_TEST_CASE( RenderGraphTest, ParallelExecutionFollowsMeasuredCostAndKeepsSubmitOrder )
{
    const hashed_string grid( "LightGrid" );
    RHIStructuredBuffer buffer{};
    buffer._buffer           = RHIBufferHandle{ 31 };
    buffer._elementSize      = 8;
    buffer._capacityElements = 16;
    RenderGraphImportedResourceTable table;
    table.registerBuffer( grid, 0, buffer, RenderGraphAccess::ShaderRead );

    ManualClock clock{ MonotonicMilliseconds{ 0 } };
    Duration    passCost = Duration::fromNanoseconds( 1000 );
    RenderGraph graph;
    const auto  addTimedPass = [&graph, &clock, &passCost]( const utf8* pName, vector<RenderGraphResourceAccess> listAccess )
    {
        SW_EXPECT_TRUE( graph.addPass( hashed_string( pName ), std::move( listAccess ), makeTimedPass( clock, passCost ) ) );
    };
    // 레벨 0 { A } → 레벨 1 { B, C } → 레벨 2 { D } → 레벨 3 { E }
    addTimedPass( "A", { RenderGraphRenderTarget{ hashed_string( "OutA" ) }, RenderGraphBufferUAV{ grid } } );
    addTimedPass( "B", { RenderGraphTextureSRV{ hashed_string( "OutA" ) }, RenderGraphBufferUAV{ grid }, RenderGraphRenderTarget{ hashed_string( "OutB" ) } } );
    addTimedPass( "C", { RenderGraphTextureSRV{ hashed_string( "OutA" ) }, RenderGraphRenderTarget{ hashed_string( "OutC" ) } } );
    addTimedPass( "D", { RenderGraphTextureSRV{ hashed_string( "OutB" ) }, RenderGraphTextureSRV{ hashed_string( "OutC" ) }, RenderGraphBufferSRV{ grid }, RenderGraphRenderTarget{ hashed_string( "OutD" ) } } );
    addTimedPass( "E", { RenderGraphTextureSRV{ hashed_string( "OutD" ) }, RenderGraphBufferUAV{ grid }, RenderGraphRenderTarget{ hashed_string( "OutA" ) } } );
    graph.importResources( table );
    SW_REQUIRE_TRUE( graph.compile() );
    SW_REQUIRE_EQUAL( size_t{ 4 }, graph.getExecutionLevels().size() );
    recordIssuedBarriers( graph );

    TaskSubsystem taskManager;
    SW_REQUIRE_TRUE( taskManager.initialize( 4 ) );
    test::FakeRHIDevice         device;
    RenderGraphExecutionContext context;
    vector<ObservedUse>         listFirstUse;
    // 한 실행의 제출 수를 견주고, 제출 차례로 재생한 패스 차례 · 배리어가 첫 실행과 같은지 본다.
    const auto runAndCheck = [&]( size_t expectedListCount )
    {
        device._listExecuted.clear();
        device._listSubmittedNote.clear();
        SW_REQUIRE_TRUE( graph.executeParallel( context, taskManager, device, clock ) );
        SW_EXPECT_EQUAL( expectedListCount, device._listExecuted.size() );
        const vector<ObservedUse> listUse = replayNotes( device._listSubmittedNote, grid, RenderGraphAccess::ShaderRead );
        SW_REQUIRE_EQUAL( size_t{ 15 }, listUse.size() ); // 패스의 접근 14 + 들인 버퍼의 마지막 상태
        SW_EXPECT_EQUAL( static_cast<uint32>( RenderGraphAccess::ShaderRead ), listUse.back()._access );
        SW_EXPECT_TRUE( context.findAccess( grid ) == RenderGraphAccess::ShaderRead );
        if ( listFirstUse.empty() )
            listFirstUse = listUse;
        for ( size_t index = 0; index < listUse.size(); ++index )
        {
            SW_EXPECT_TRUE( listFirstUse[index]._pass == listUse[index]._pass );
            SW_EXPECT_TRUE( listFirstUse[index]._resource == listUse[index]._resource );
            SW_EXPECT_EQUAL( listFirstUse[index]._access, listUse[index]._access );
            SW_EXPECT_EQUAL( listFirstUse[index]._barrierCount, listUse[index]._barrierCount );
        }
    };

    runAndCheck( 1 ); // 잰 값이 없다
    runAndCheck( 1 ); // 1 us 패스 다섯은 고정 비용보다 적게 줄인다
    passCost = kLongPassCost;
    runAndCheck( 1 ); // 판정은 지난 값(1 us)이고 이번에 1 ms 를 잰다
    passCost = Duration::fromNanoseconds( 1000 );
    runAndCheck( 1 ); // 한 번만 튄 값(첫 생성 · 스레드 멈춤)으로는 나누지 않는다
    passCost = kLongPassCost;
    runAndCheck( 1 );
    runAndCheck( 1 ); // 판정은 1 us · 1 ms 가운데 작은 쪽이고 이번에 1 ms 가 두 번 이어진다
    passCost = Duration::fromNanoseconds( 1000 );
    runAndCheck( 6 ); // 1 ms 패스 다섯 — 패스마다 조각이고 되돌림 하나
    runAndCheck( 1 ); // 다시 1 us(겹친 워커의 몫이 섞여도 고정 비용 아래다)
}

/**
 * @brief [RenderGraphTest] 같은 레벨의 두 패스가 한 자원을 다른 읽기(셰이더 읽기 · 간접 인자)로 읽으면 컴파일이 거절한다 — 레벨 배리어는 자원마다 하나다.
 *        결함이면 앞 접근만 GPU 에 나가고 추적은 뒤 접근을 믿어 DX12 · Vulkan 검증 층이 상태 불일치를 낸다
 */
SW_TEST_CASE( RenderGraphTest, MixedReadAccessInOneLevelIsRefused )
{
    RenderGraph         graph;
    const hashed_string args( "DrawArgs" );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Fill" ), { RenderGraphBufferUAV{ args } } ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Inspect" ), { RenderGraphBufferSRV{ args } } ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Draw" ), { RenderGraphIndirectArgs{ args } } ) );
    SW_EXPECT_LOG( "Renderer.GraphMixedReadAccess" );
    SW_EXPECT_FALSE( graph.compile() );
}

/**
 * @brief [RenderGraphTest] 첨부 접근을 적은 비동기 컴퓨트 패스와 같은 자원을 두 번 적은 패스는 거절한다.
 *        결함이면 컴퓨트 큐에 렌더 타깃 상태를 요구해 DX12 · Vulkan 검증 층이 오류를 낸다
 */
SW_TEST_CASE( RenderGraphTest, AsyncAttachmentAndDuplicateAccessAreRefused )
{
    const hashed_string particles( "Particles" );
    RenderGraph         graph;
    SW_EXPECT_LOG( "Renderer.GraphAsyncAttachment" );
    SW_EXPECT_FALSE( graph.addPass( hashed_string( "Bad" ), { RenderGraphRenderTarget{ hashed_string( "Color" ) } }, {}, RHIQueueType::AsyncCompute ) );
    SW_EXPECT_LOG( "Renderer.GraphDuplicateAccess" );
    SW_EXPECT_FALSE( graph.addPass( hashed_string( "Twice" ), { RenderGraphBufferSRV{ particles }, RenderGraphBufferUAV{ particles } } ) );
    SW_EXPECT_EQUAL( 0u, graph.getNodeCount() );
}

/**
 * @brief [RenderGraphTest] 직렬 `execute` 도 패스 문맥에 그 리스트와 패스 번호(`addPass` 의 payload)를 싣는다 — 병렬 · 큐 실행과 같은 문맥이다
 * @details 결함이면 직렬 경로(추가 뷰 · 병렬 기록이 없는 백엔드)에서 `uavBarrier` · `transition` 이 리스트가 없어 조용히 아무것도 내지 않고, 받는 쪽이 이름 해시로 서술을 다시 찾는다.
 *          변이: `execute` 가 문맥을 따로 만들며 리스트를 빠뜨리면(예전 사본) 리스트 단언이, payload 를 싣지 않으면 번호 단언이 진다.
 */
SW_TEST_CASE( RenderGraphTest, SerialExecuteCarriesCommandListAndPayload )
{
    RenderGraph                          graph;
    test::FakeRHICommandList             cmd( 0 );
    vector<uint32>           listPayload;
    uint32                               listMismatchCount = 0;
    const RenderGraphPassExecuteFunction record            = SW_DELEGATE_LAMBDA( RenderGraphPassExecuteFunction, [&]( const RenderGraphPassContext& context )
    {
        listPayload.push_back( context._payload );
        listMismatchCount += context.getCommandList() == &cmd ? 0u : 1u;
    } );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Writer" ), { RenderGraphRenderTarget{ hashed_string( "Color" ) } }, record, RHIQueueType::Graphics, 7 ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Reader" ), { RenderGraphTextureSRV{ hashed_string( "Color" ) } }, record, RHIQueueType::Graphics, 3 ) );
    SW_REQUIRE_TRUE( graph.compile() );
    RenderGraphExecutionContext context;
    SW_REQUIRE_TRUE( graph.execute( context, &cmd ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listPayload.size() );
    SW_EXPECT_EQUAL( 7u, listPayload[0] );
    SW_EXPECT_EQUAL( 3u, listPayload[1] );
    SW_EXPECT_EQUAL( 0u, listMismatchCount );
}

/**
 * @brief [RenderGraphTest] 패스 안 왕복을 쓰기로 선언한 자원(깊이 프리패스 뒤 2 단계 가림처럼 장면 깊이를 깊이 쓰기로 적는 패스)은 같은 자원의 앞 · 뒤 쓰기 사이 레벨에 놓인다
 * @details `LateOcclusion` 이 장면 깊이를 깊이 쓰기로 선언하는 까닭 — 앞 쓰기(깊이 프리패스)와 같은 레벨에서 다른 패스가 그 깊이를 읽거나 쓰지 않고, 뒤 쓰기(G버퍼) 앞에 끝난다.
 *          변이: 셰이더 읽기로 선언하면 읽는 패스(데칼)와 같은 레벨에 들어가 데칼 단언이 진다.
 */
SW_TEST_CASE( RenderGraphTest, InPassRoundTripWriteSitsBetweenWriters )
{
    const hashed_string depth( "SceneDepth" );
    RenderGraph         graph;
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "DepthPrepass" ), { RenderGraphDepthWrite{ depth } } ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "LateOcclusion" ), { RenderGraphDepthWrite{ depth }, RenderGraphBufferUAV{ hashed_string( "CullArgs" ) } } ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Decal" ), { RenderGraphTextureSRV{ depth } } ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "GBuffer" ), { RenderGraphDepthWrite{ depth } } ) );
    SW_REQUIRE_TRUE( graph.compile() );
    const vector<vector<hashed_string>>& listLevel = graph.getExecutionLevels();
    SW_REQUIRE_EQUAL( size_t{ 4 }, listLevel.size() );
    SW_EXPECT_TRUE( listLevel[0][0] == hashed_string( "DepthPrepass" ) );
    SW_EXPECT_TRUE( listLevel[1][0] == hashed_string( "LateOcclusion" ) );
    SW_EXPECT_TRUE( listLevel[2][0] == hashed_string( "Decal" ) );
    SW_EXPECT_TRUE( listLevel[3][0] == hashed_string( "GBuffer" ) );
}

/**
 * @brief [RenderGraphTest] 몸통이 돌지 않은 선언(HZB UAV · 깊이 사본 렌더 타깃)이 남긴 끝 상태를 다음 프레임의 소비자는 믿지 않고 다시 옮긴다(들이지 않은 그래프 — 등록 조건이 빠진 자원)
 * @details 안전은 "다음 소비자가 선언대로 다시 옮긴다" 에 기댄다: 프레임 그래프는 프레임마다 등록 접근을 새로 심고(HZB 셰이더 읽기,
 *          깊이 사본 RW 텍스처) 짓기(HZB UAV)와 컴퓨트 읽기(깊이 사본 UAV 읽기)마다 전이를 낸다. 뷰 그래프 쪽도 다음 실행은 처음 사용마다 전이를 낸다.
 *          변이: 실행 문맥이 지난 실행의 상태를 이어 가면(초기화를 빼면) 다음 프레임 짓기의 HZB UAV 전이가 사라져 진다.
 */
SW_TEST_CASE( RenderGraphTest, DisabledReflectionLeftoverStateIsRetransitionedByNextConsumers )
{
    const hashed_string hzb( "HZB" );
    const hashed_string history( "DepthHistory" );
    const hashed_string depth( "SceneDepth" );

    // 뷰 그래프 — 뒤 단계가 짓고 셰이더 읽기로 돌린 뒤, 꺼진 반사 패스(몸통 없음)의 선언이 HZB 를 UAV, 깊이 사본을 렌더 타깃으로 옮긴다.
    RenderGraph viewGraph;
    SW_REQUIRE_TRUE( viewGraph.addPass( hashed_string( "DepthPrepass" ), { RenderGraphDepthWrite{ depth } } ) );
    SW_REQUIRE_TRUE( viewGraph.addPass( hashed_string( "LateOcclusion" ), { RenderGraphDepthWrite{ depth }, RenderGraphRenderTarget{ history }, RenderGraphBufferUAV{ hzb } } ) );
    SW_REQUIRE_TRUE( viewGraph.addPass( hashed_string( "ScreenSpaceReflection" ), { RenderGraphTextureSRV{ depth }, RenderGraphRenderTarget{ history }, RenderGraphBufferUAV{ hzb } } ) );
    SW_REQUIRE_TRUE( viewGraph.compile() );
    vector<RenderGraphBarrier> listViewBarrier;
    collectBarriers( viewGraph, listViewBarrier );
    RenderGraphExecutionContext viewContext;
    SW_REQUIRE_TRUE( viewGraph.execute( viewContext ) );
    SW_REQUIRE_TRUE( viewContext.findAccess( hzb ).has_value() );
    SW_EXPECT_TRUE( *viewContext.findAccess( hzb ) == RenderGraphAccess::UnorderedAccess );  // 꺼진 반사의 선언이 남긴 끝 상태
    SW_EXPECT_TRUE( *viewContext.findAccess( history ) == RenderGraphAccess::RenderTarget ); // 같다

    // 다음 프레임의 프레임 그래프 — 등록 접근을 새로 심는다(남은 UAV · 렌더 타깃을 믿지 않는다). 깊이 사본 패스 · 짓기 · 컴퓨트 읽기가 각자 전이를 받는다.
    RenderGraph frameGraph;
    RenderGraphTestAccess::importResource( frameGraph, hzb, RHIViewableType::Buffer, RenderGraphAccess::ShaderRead );
    RenderGraphTestAccess::importResource( frameGraph, history, RHIViewableType::Texture, RenderGraphAccess::UnorderedAccess );
    SW_REQUIRE_TRUE( frameGraph.addPass( hashed_string( "DepthHistory" ), { RenderGraphRenderTarget{ history } } ) );
    SW_REQUIRE_TRUE( frameGraph.addPass( hashed_string( "HZBBuild" ), { RenderGraphTextureUAVRead{ history }, RenderGraphBufferUAV{ hzb } } ) );
    SW_REQUIRE_TRUE( frameGraph.addPass( hashed_string( "GPUCull" ), { RenderGraphBufferSRV{ hzb } } ) );
    SW_REQUIRE_TRUE( frameGraph.compile() );
    vector<RenderGraphBarrier> listFrameBarrier;
    collectBarriers( frameGraph, listFrameBarrier );
    RenderGraphExecutionContext frameContext;
    SW_REQUIRE_TRUE( frameGraph.execute( frameContext ) );
    SW_EXPECT_TRUE( hasBarrier( listFrameBarrier, history, RenderGraphAccess::RenderTarget ) );        // 사본 그리기
    SW_EXPECT_TRUE( hasBarrier( listFrameBarrier, history, RenderGraphAccess::UnorderedAccessRead ) ); // 짓기가 RW 텍스처로 읽는다
    SW_EXPECT_TRUE( hasBarrier( listFrameBarrier, hzb, RenderGraphAccess::UnorderedAccess ) );         // 짓기 — 남은 UAV 를 믿지 않는다
    SW_EXPECT_TRUE( hasBarrier( listFrameBarrier, hzb, RenderGraphAccess::ShaderRead ) );              // 컬링이 읽는다

    // 같은 뷰 그래프를 다시 돌려도 처음 사용마다 전이가 난다 — 지난 실행의 끝 상태(UAV)를 잇지 않는다.
    listViewBarrier.clear();
    SW_REQUIRE_TRUE( viewGraph.execute( viewContext ) );
    SW_EXPECT_TRUE( hasBarrier( listViewBarrier, hzb, RenderGraphAccess::UnorderedAccess ) );
    SW_EXPECT_TRUE( hasBarrier( listViewBarrier, history, RenderGraphAccess::RenderTarget ) );
}

/**
 * @brief [RenderGraphTest] 실행 계획 — 빠진 패스는 기록도 전이도 없고, 꺼진 효과의 출력을 읽던 패스는 원본을 읽는 전이를 받는다(직렬 · 병렬 같음). 같은 상태는 계획을 다시 쓴다
 * @details 결함이면 꺼진 블룸이 안 쓰는 타깃에 전이를 내고, 그 패스를 빼기만 하면 원본의 읽기 전이가 사라져 톤맵이 렌더 타깃 상태의 장면 색을 읽는다(DX12 · Vulkan 검증 오류).
 *          변이: `addPlan` 의 이름 바꾸기를 빼면 장면 색 읽기 단언이, 빠진 패스를 남기면 블룸 전이 단언이 진다.
 */
SW_TEST_CASE( RenderGraphTest, PlanOmitsDisabledPassesAndReadsTheForwardedSource )
{
    const hashed_string color( "SceneColor" );
    const hashed_string bloom( "BloomColor" );
    const hashed_string ao( "AOColor" );
    atomic<int32>       lightingCount{ 0 };
    atomic<int32>       bloomCount{ 0 };
    atomic<int32>       tonemapCount{ 0 };
    RenderGraph         graph;
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Lighting" ), { RenderGraphRenderTarget{ color }, RenderGraphRenderTarget{ ao } }, makeCountingPass( lightingCount ), RHIQueueType::Graphics, 0 ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Bloom" ), { RenderGraphTextureSRV{ color }, RenderGraphRenderTarget{ bloom } }, makeCountingPass( bloomCount ), RHIQueueType::Graphics, 1 ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Tonemap" ), { RenderGraphTextureSRV{ bloom }, RenderGraphTextureSRV{ ao }, RenderGraphRenderTarget{ hashed_string( "Swapchain" ) } },
                                    makeCountingPass( tonemapCount ), RHIQueueType::Graphics, 2 ) );
    SW_REQUIRE_TRUE( graph.compile() );

    const vector<uint8> listState{ 0, 1, 0 };
    SW_EXPECT_TRUE( graph.selectPlan( { 0, 0, 0 } ) ); // 전체 계획은 컴파일이 만든다
    SW_REQUIRE_FALSE( graph.selectPlan( listState ) );
    graph.addPlan( listState, {
                               {bloom,           color},
                               {   ao, hashed_string{}}
    } );
    SW_EXPECT_TRUE( graph.selectPlan( listState ) ); // 두 번째부터 다시 쓴다

    vector<RenderGraphBarrier> listBarrier; // 그래프의 콜백이 쥔다 — 마지막 실행까지 산다
    collectBarriers( graph, listBarrier );
    // 직렬 · 병렬 · 큐 실행(`executeOnQueues`)이 모두 고른 계획을 돈다 — 큐 실행만 전체 순서를 돌면 블룸이 기록되고 톤맵의 원본 읽기 전이가 빠진다.
    for ( const uint32 mode : { 0u, 1u, 2u } )
    {
        listBarrier.clear();
        RenderGraphExecutionContext context;
        test::FakeRHIDevice         device;
        test::FakeRHICommandList    cmd( 0 );
        if ( mode == 2u )
            cmd.beginCommandList(); // 큐 실행은 열린 그래픽스 리스트를 받는다
        const bool bExecuted = mode == 0u ? graph.execute( context, &cmd )
                             : mode == 1u ? graph.executeParallel( context, engine::EngineScopeUtil::getSubsystem<TaskSubsystem>(), device )
                                          : graph.executeOnQueues( context, device, cmd, nullptr );
        SW_REQUIRE_TRUE( bExecuted );
        SW_EXPECT_TRUE( hasBarrier( listBarrier, color, RenderGraphAccess::RenderTarget ) );
        SW_EXPECT_TRUE( hasBarrier( listBarrier, color, RenderGraphAccess::ShaderRead ) ); // 톤맵이 블룸 대신 읽는다
        SW_EXPECT_FALSE( hasBarrier( listBarrier, bloom, RenderGraphAccess::RenderTarget ) );
        SW_EXPECT_FALSE( hasBarrier( listBarrier, bloom, RenderGraphAccess::ShaderRead ) );
        SW_EXPECT_FALSE( hasBarrier( listBarrier, ao, RenderGraphAccess::ShaderRead ) ); // 이번 뷰에 없는 출력 — 읽기가 빠진다
    }
    SW_EXPECT_EQUAL( 3, lightingCount.load() );
    SW_EXPECT_EQUAL( 0, bloomCount.load() );
    SW_EXPECT_EQUAL( 3, tonemapCount.load() );

    // 전체 계획으로 돌아오면 블룸이 다시 돈다.
    SW_REQUIRE_TRUE( graph.selectPlan( { 0, 0, 0 } ) );
    RenderGraphExecutionContext context;
    test::FakeRHICommandList    cmd( 0 );
    SW_REQUIRE_TRUE( graph.execute( context, &cmd ) );
    SW_EXPECT_EQUAL( 1, bloomCount.load() );
}

/**
 * @brief [RenderGraphTest] 첫 쓰기는 계획이 정한다 — 자원마다 한 패스이고, 그 패스가 빠진 계획에서는 다음 쓰기가 첫 쓰기다. 패스 문맥과 배리어가 같은 답을 받는다
 * @details 첨부의 첫 로드 동작과 겹쳐 놓은 메모리의 넘겨받기가 이 값을 본다. 기록하는 차례로 정하면 병렬 기록에서 뒤 패스가 먼저 지운다.
 *          변이: `addPlan` 이 첫 쓰기를 다시 정하지 않으면 둘째 실행의 단언이 진다.
 */
SW_TEST_CASE( RenderGraphTest, FirstWriteFollowsThePlan )
{
    const hashed_string                  color( "SceneColor" );
    RenderGraph                          graph;
    vector<uint32>                       listFirstWriter;
    const RenderGraphPassExecuteFunction record = SW_DELEGATE_LAMBDA( RenderGraphPassExecuteFunction, [&]( const RenderGraphPassContext& context )
    {
        if ( context.isFirstWriter( color ) )
            listFirstWriter.push_back( context._payload );
    } );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Clear" ), { RenderGraphRenderTarget{ color } }, record, RHIQueueType::Graphics, 0 ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Read" ), { RenderGraphTextureSRV{ color }, RenderGraphRenderTarget{ hashed_string( "Other" ) } }, record, RHIQueueType::Graphics, 1 ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Blend" ), { RenderGraphRenderTarget{ color } }, record, RHIQueueType::Graphics, 2 ) );
    SW_REQUIRE_TRUE( graph.compile() );
    vector<RenderGraphBarrier> listBarrier;
    collectBarriers( graph, listBarrier );

    const vector<uint8> arrPassState[]          = { { 0, 0, 0 }, { 1, 0, 0 } }; // 전체 계획, 첫 쓰기가 빠진 계획
    const uint32        arrExpectedFirstWriter[] = { 0u, 2u };
    for ( size_t planIndex = 0; planIndex < 2; ++planIndex )
    {
        if ( graph.selectPlan( arrPassState[planIndex] ) == false )
            graph.addPlan( arrPassState[planIndex], {} );
        listFirstWriter.clear();
        listBarrier.clear();
        RenderGraphExecutionContext context;
        SW_REQUIRE_TRUE( graph.execute( context ) );
        SW_REQUIRE_EQUAL( size_t{ 1 }, listFirstWriter.size() );
        SW_EXPECT_EQUAL( arrExpectedFirstWriter[planIndex], listFirstWriter[0] );

        uint32 firstWriteCount = 0;
        for ( const RenderGraphBarrier& barrier : findBarriersFor( listBarrier, color ) )
        {
            if ( barrier._bFirstWrite == 0 )
                continue;
            ++firstWriteCount;
            SW_EXPECT_TRUE( barrier._access == RenderGraphAccess::RenderTarget );
        }
        SW_EXPECT_EQUAL( 1u, firstWriteCount );
    }
}

/**
 * @brief [RenderGraphTest] 같은 그래프를 뷰마다 굳혀(`prepareRun`) 워커가 동시에 기록하고 뷰 차례로 낸 결과가, 뷰를 하나씩 `execute` 로 이어 기록해 낸 것과 명령 하나까지 같다
 * @details 뷰마다 계획(블룸이 빠진 뷰)과 들인 자원이 다르고, 콜백은 제 뷰를 문맥의 `_pUserData` 로만 안다. 첫 뷰는 마지막 뷰의 기록을 기다려, 기록이 끝나는
 *          차례가 제출 차례와 늘 어긋난다. 변이: 끝난 차례대로 내면 뷰 차례가, 굳히지 않고 그래프의 고른 계획 · 들인 자원 · 배리어 묶음을 함께 쓰면 패스 · 전이가, `_pUserData` 를 싣지 않으면 자원 이름이 다르다.
 */
SW_TEST_CASE( RenderGraphTest, ViewsRecordedOnWorkersSubmitTheSameCommandsAsInOrder )
{
    constexpr size_t    kViewCount = 4;
    const hashed_string color( "SceneColor" );
    const hashed_string bloom( "BloomColor" );
    const hashed_string grid( "LightGrid" );
    RenderGraph         graph;
    // 패스마다 뷰 이름을 적는 표시를 함께 남긴다 — 어느 뷰의 문맥을 받았는지가 제출 기록에 든다.
    const RenderGraphPassExecuteFunction record = SW_DELEGATE_LAMBDA( RenderGraphPassExecuteFunction, []( const RenderGraphPassContext& context )
    {
        const RecordedView& view = *static_cast<const RecordedView*>( context._pUserData );
        const bool bWaits = context._payload == 0u && view._pWaitFor != nullptr;
        while ( bWaits && view._pWaitFor->_bRecorded.load() == false )
        {
            ThreadUtil::yield();
        }
        test::FakeRHICommandList* const pList = static_cast<test::FakeRHICommandList*>( context.getCommandList() );
        for ( const RenderGraphResourceAccess& access : *context._pListAccess )
        {
            pList->_listNote.push_back( test::FakeCommandNote{ context._passName, access._resource, static_cast<uint32>( access._access ) } );
        }
        pList->_listNote.push_back( test::FakeCommandNote{ context._passName, view._name, 0u } );
    } );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Lighting" ), { RenderGraphBufferUAV{ grid }, RenderGraphRenderTarget{ color } }, record, RHIQueueType::Graphics, 0 ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Bloom" ), { RenderGraphTextureSRV{ color }, RenderGraphRenderTarget{ bloom } }, record, RHIQueueType::Graphics, 1 ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Tonemap" ), { RenderGraphTextureSRV{ bloom }, RenderGraphBufferSRV{ grid }, RenderGraphRenderTarget{ hashed_string( "Swapchain" ) } }, record,
                                    RHIQueueType::Graphics, 2 ) );
    SW_REQUIRE_TRUE( graph.compile() );
    graph.setLevelPrologue( RenderGraphLevelPrologueFunction( []( const RenderGraphLevelContext& levelContext )
    {
        const RecordedView&             view  = *static_cast<const RecordedView*>( levelContext._pUserData );
        test::FakeRHICommandList* const pList = static_cast<test::FakeRHICommandList*>( levelContext._pCommandList );
        for ( const RenderGraphBarrier& barrier : *levelContext._pListBarrier )
        {
            pList->_listNote.push_back( test::FakeCommandNote{ view._name, barrier._resource, static_cast<uint32>( barrier._access ) } );
        }
    } ) );

    RecordedView        arrView[kViewCount];
    const hashed_string arrViewName[] = { hashed_string( "View0" ), hashed_string( "View1" ), hashed_string( "View2" ), hashed_string( "View3" ) };
    // 뷰마다의 준비 — 홀수 뷰는 블룸이 빠지고, 들인 접근이 뷰마다 갈린다(짝수는 UAV 로 들어와 첫 쓰기가 UAV 배리어다).
    const auto prepareView = [&]( size_t viewIndex, RenderGraphExecutionContext& context )
    {
        arrView[viewIndex]._name = arrViewName[viewIndex];
        context._pUserData       = &arrView[viewIndex];
        RHIStructuredBuffer buffer{};
        buffer._buffer           = RHIBufferHandle{ 41 + viewIndex };
        buffer._elementSize      = 8;
        buffer._capacityElements = 16;
        const bool                       bOdd = ( viewIndex % 2u ) != 0;
        RenderGraphImportedResourceTable table;
        table.registerBuffer( grid, 0, buffer, bOdd ? RenderGraphAccess::ShaderRead : RenderGraphAccess::UnorderedAccess );
        graph.importResources( table );
        const vector<uint8> listState{ 0, static_cast<uint8>( bOdd ? 1u : 0u ), 0 };
        if ( graph.selectPlan( listState ) == false )
            graph.addPlan( listState, { { bloom, color } } );
    };

    test::FakeRHIDevice serialDevice;
    for ( size_t viewIndex = 0; viewIndex < kViewCount; ++viewIndex )
    {
        RenderGraphExecutionContext context;
        prepareView( viewIndex, context );
        const unique_ptr<IRHICommandList> pList = serialDevice.createCommandList();
        pList->beginCommandList();
        SW_REQUIRE_TRUE( graph.execute( context, pList.get() ) );
        serialDevice.executeCommandList( pList->closeCommandList() );
    }

    TaskSubsystem taskManager;
    SW_REQUIRE_TRUE( taskManager.initialize( kViewCount ) );
    test::FakeRHIDevice        parallelDevice;
    RecordedViewRun          arrRun[kViewCount];
    vector<Delegate<void()>> listRecord;
    for ( size_t viewIndex = 0; viewIndex < kViewCount; ++viewIndex )
    {
        RecordedViewRun& run = arrRun[viewIndex];
        run._pGraph  = &graph;
        run._pView   = &arrView[viewIndex];
        prepareView( viewIndex, run._context );
        SW_REQUIRE_TRUE( graph.prepareRun( run._run ) );
        run._pList = parallelDevice.createCommandList();
        listRecord.push_back( SW_DELEGATE_METHOD( Delegate<void()>, &RecordedViewRun::record, &run ) );
    }
    arrView[0]._pWaitFor = &arrView[kViewCount - 1u]; // 첫 일감을 쥔 스레드 하나만 기다리고 나머지는 남은 스레드가 끝낸다
    RenderGraph::recordOnWorkers( taskManager, parallelDevice, listRecord );
    SW_EXPECT_FALSE( parallelDevice.isParallelRecording() );
    for ( RecordedViewRun& run : arrRun )
    {
        graph.joinAsyncBeforeRun( run._run );
        parallelDevice.executeCommandList( std::move( run._closed ) );
    }

    const vector<test::FakeCommandNote>& listSerial   = serialDevice._listSubmittedNote;
    const vector<test::FakeCommandNote>& listParallel = parallelDevice._listSubmittedNote;
    SW_EXPECT_EQUAL( serialDevice._listExecuted.size(), parallelDevice._listExecuted.size() );
    SW_REQUIRE_EQUAL( listSerial.size(), listParallel.size() );
    for ( size_t noteIndex = 0; noteIndex < listSerial.size(); ++noteIndex )
    {
        SW_EXPECT_TRUE( listSerial[noteIndex]._pass == listParallel[noteIndex]._pass );
        SW_EXPECT_TRUE( listSerial[noteIndex]._resource == listParallel[noteIndex]._resource );
        SW_EXPECT_EQUAL( listSerial[noteIndex]._access, listParallel[noteIndex]._access );
    }
    // 뷰가 정말 갈렸다 — 블룸은 짝수 뷰 둘에서만 돈다(둘 다 그리면 견주기가 뜻을 잃는다).
    size_t bloomPassCount = 0;
    for ( const test::FakeCommandNote& note : listParallel )
    {
        const bool bBloomView = note._pass == hashed_string( "Bloom" ) && ( note._resource == arrViewName[0] || note._resource == arrViewName[2] );
        bloomPassCount += bBloomView ? 1u : 0u;
    }
    SW_EXPECT_EQUAL( size_t{ 2 }, bloomPassCount );
}

/**
 * @brief [RenderGraphTest] 워커가 모두 바쁘면 부른 스레드가 일감을 혼자 다 기록하고 돌아온다 — 줄에 선 남의 태스크를 집지 않는다
 * @details 실제 장면에서는 물리의 Jolt 잡(High)과 오디오 렌더(Normal)가 그 줄에 선다. 렌더 스레드가 그것을 집으면 끝날 때까지 제출이 늦는다.
 *          변이: 태스크 그룹 합류(`joinTaskGroup`)로 되돌리면 먼저 선 High 태스크를 부른 스레드가 돈다.
 */
SW_TEST_CASE( RenderGraphTest, RecordingWithBusyWorkersDoesNotRunQueuedTasks )
{
    constexpr uint32         kRecordCount = 4;
    atomic<uint32>           recordedCount{ 0 };
    atomic<bool>             bForeignRan{ false };
    vector<Delegate<void()>> listRecord;
    for ( uint32 recordIndex = 0; recordIndex < kRecordCount; ++recordIndex )
    {
        listRecord.push_back( SW_DELEGATE_LAMBDA( Delegate<void()>, [&recordedCount]()
        { recordedCount.fetch_add( 1 ); } ) );
    }

    const test::HeldWorkers heldWorkers;
    TaskHandle              foreign = heldWorkers._taskSubsystem.emplaceTask( "ForeignHigh", SW_DELEGATE_LAMBDA( TaskDelegate, [&bForeignRan]()
    { bForeignRan.store( true ); } ) );
    foreign.setPriority( Priority::High );
    foreign.submit();

    test::FakeRHIDevice device;
    RenderGraph::recordOnWorkers( heldWorkers._taskSubsystem, device, listRecord );
    SW_EXPECT_EQUAL( kRecordCount, recordedCount.load() );
    SW_EXPECT_FALSE( bForeignRan.load() );
    SW_EXPECT_FALSE( device.isParallelRecording() );
}

/**
 * @brief [RenderGraphTest] 굳힌 뷰와 주 시점의 조각(`prepareParallel`)을 한 묶음으로 기록해도 GPU 는 뷰 → 주 시점 차례로 돌고, 남은 비동기 묶음은 처음 읽는 리스트 앞에서 한 번만 조인한다
 * @details 뷰의 기록은 주 시점의 기록이 끝나기를 기다려 기록 차례가 제출 차례와 늘 어긋난다. 주 시점은 잰 값이 없어 조각 하나를 고르므로, 조인할 자리에서 가르는 것은 `splitAtJoin` 이다.
 *          변이: 끝난 차례대로 내면 패스 차례가, 조인할 자리에서 가르지 않으면 뷰가 없는 실행의 큐 차례가(읽는 패스가 기다리지 않은 리스트에 든다) 진다.
 */
SW_TEST_CASE( RenderGraphTest, ViewsAndMainChunksRecordedTogetherSubmitInViewOrder )
{
    const hashed_string lightGrid( "LightGrid" );
    const hashed_string shadow( "Shadow" );
    const hashed_string reader( "Reader" );
    atomic<int32>       callCount{ 0 };
    RenderGraph         frame;
    frame.addPass( hashed_string( "Light" ), { RenderGraphBufferUAV{ lightGrid } }, makeCountingPass( callCount ), RHIQueueType::AsyncCompute );
    frame.setAsyncComputeSupported( true );
    SW_REQUIRE_TRUE( frame.compile() );

    RecordedView extraView;
    RecordedView mainView;
    extraView._name = hashed_string( "Extra" );
    mainView._name  = hashed_string( "Main" );
    const RenderGraphPassExecuteFunction record = SW_DELEGATE_LAMBDA( RenderGraphPassExecuteFunction, [&mainView]( const RenderGraphPassContext& context )
    {
        const RecordedView& view  = *static_cast<const RecordedView*>( context._pUserData );
        const bool          bMain = &view == &mainView;
        while ( bMain == false && mainView._bRecorded.load() == false )
        {
            ThreadUtil::yield();
        }
        static_cast<test::FakeRHICommandList*>( context.getCommandList() )->_listNote.push_back( test::FakeCommandNote{ context._passName, view._name, 0u } );
        if ( bMain && context._payload == 1u )
            mainView._bRecorded.store( true );
    } );
    RenderGraph graph;
    SW_REQUIRE_TRUE( graph.addPass( shadow, { RenderGraphRenderTarget{ hashed_string( "ShadowMap" ) } }, record, RHIQueueType::Graphics, 0 ) );
    SW_REQUIRE_TRUE( graph.addPass( reader, { RenderGraphTextureSRV{ hashed_string( "ShadowMap" ) }, RenderGraphBufferSRV{ lightGrid }, RenderGraphRenderTarget{ hashed_string( "SceneColor" ) } }, record,
                                    RHIQueueType::Graphics, 1 ) );
    graph.allowAsyncOverlap( shadow );
    graph.setAsyncProducer( &frame );
    graph.declareResource( lightGrid, RenderGraphResourceType::External );
    SW_REQUIRE_TRUE( graph.compile() );

    TaskSubsystem taskManager;
    SW_REQUIRE_TRUE( taskManager.initialize( 2 ) );
    test::FakeRHIDevice device;
    device._bAsyncCompute                 = SW_TRUE;
    unique_ptr<IRHICommandList> pGraphics = device.createCommandList();
    unique_ptr<IRHICommandList> pAsync    = device.createAsyncComputeCommandList();
    RecordedViewRun             extraRun;
    extraRun._pGraph             = &graph;
    extraRun._pView              = &extraView;
    extraRun._context._pUserData = &extraView;
    extraRun._pList              = device.createCommandList();

    const auto runAndCheck = [&]( bool bWithView, const utf8* pExpectedQueue )
    {
        // 멈춘 시계라 잰 기록 시간이 늘 0 이다 — 두 번째 실행도 조각 하나를 고른다.
        const ManualClock clock{ MonotonicMilliseconds{ 0 } };
        mainView._bRecorded.store( false );
        pGraphics->beginCommandList();
        RenderGraphExecutionContext frameContext;
        SW_REQUIRE_TRUE( frame.executeOnQueues( frameContext, device, *pGraphics, pAsync.get(), RenderGraphFinalJoin::Deferred ) );
        (void)pGraphics->closeCommandList(); // 포크 뒤로 기록한 것이 없다
        device._listSubmittedNote.clear();

        vector<Delegate<void()>> listRecord;
        if ( bWithView )
        {
            SW_REQUIRE_TRUE( graph.prepareRun( extraRun._run ) );
            listRecord.push_back( SW_DELEGATE_METHOD( Delegate<void()>, &RecordedViewRun::record, &extraRun ) );
        }
        RenderGraphExecutionContext mainContext;
        mainContext._pUserData = &mainView;
        SW_REQUIRE_TRUE( graph.prepareParallel( mainContext, taskManager, device, listRecord, clock ) );
        SW_EXPECT_EQUAL( bWithView ? size_t{ 3 } : size_t{ 2 }, listRecord.size() );
        RenderGraph::recordOnWorkers( taskManager, device, listRecord );
        if ( bWithView )
        {
            graph.joinAsyncBeforeRun( extraRun._run );
            device.executeCommandList( std::move( extraRun._closed ) );
        }
        graph.submitParallel( mainContext, device );

        SW_EXPECT_EQUAL( string( pExpectedQueue ), joinQueueTypes( device ) );
        SW_EXPECT_FALSE( RenderGraphTestAccess::hasPendingAsync( frame ) );
        vector<const RecordedView*> listView;
        if ( bWithView )
            listView.push_back( &extraView );
        listView.push_back( &mainView );
        SW_REQUIRE_EQUAL( listView.size() * 2u, device._listSubmittedNote.size() );
        for ( size_t noteIndex = 0; noteIndex < device._listSubmittedNote.size(); ++noteIndex )
        {
            SW_EXPECT_TRUE( device._listSubmittedNote[noteIndex]._resource == listView[noteIndex / 2u]->_name );
            SW_EXPECT_TRUE( device._listSubmittedNote[noteIndex]._pass == ( noteIndex % 2u == 0 ? shadow : reader ) );
        }
        device._listQueueEvent.clear();
    };
    runAndCheck( true, "GFGJGGGG" ); // 프레임 G F, 조인 G J G, 뷰 G, 주 시점의 조각 둘 G G
    runAndCheck( false, "GFGGJGG" ); // 프레임 G F, 그림자 조각 G, 조인 G J G, 읽는 조각 G
}

/**
 * @brief [RenderGraphTest] 미룬 포크는 다음 그래프를 기록하는 동안 부른 스레드가 내고, 큐 차례는 바로 낼 때와 같다 — 워커가 모두 바빠도, 병렬 기록을 못 하는 디바이스여도
 * @details 변이: 부른 스레드의 일을 기록 뒤로 미루면 워커가 없는 실행의 "기록할 때 이미 냈다" 단언이, 조각을 낸 뒤로 미루면 큐 차례가, 내지 않은 포크를 남은 묶음으로 치지 않으면 조인 J 가 빠져 진다.
 */
SW_TEST_CASE( RenderGraphTest, HeldAsyncBatchSubmitsWhileTheNextGraphRecords )
{
    const hashed_string lightGrid( "LightGrid" );
    atomic<int32>       callCount{ 0 };
    RenderGraph         frame;
    frame.addPass( hashed_string( "Light" ), { RenderGraphBufferUAV{ lightGrid } }, makeCountingPass( callCount ), RHIQueueType::AsyncCompute );
    frame.setAsyncComputeSupported( true );
    SW_REQUIRE_TRUE( frame.compile() );

    test::FakeRHIDevice device;
    device._bAsyncCompute    = SW_TRUE;
    size_t      eventCount   = 0;
    RenderGraph view;
    // 첫 패스는 부른 스레드가 혼자 기록하는 실행에서만 사건 수를 읽는다(워커와 겹치면 제출이 쓰는 목록을 함께 만지게 된다).
    bool bReadEvents = false;
    view.addPass( hashed_string( "Shadow" ), { RenderGraphRenderTarget{ hashed_string( "ShadowMap" ) } },
                  SW_DELEGATE_LAMBDA( RenderGraphPassExecuteFunction, [&device, &eventCount, &bReadEvents]( const RenderGraphPassContext& )
    {
        if ( bReadEvents )
            eventCount = device._listQueueEvent.size();
    } ) );
    view.addPass( hashed_string( "Reader" ), { RenderGraphTextureSRV{ hashed_string( "ShadowMap" ) }, RenderGraphBufferSRV{ lightGrid }, RenderGraphRenderTarget{ hashed_string( "SceneColor" ) } }, makeCountingPass( callCount ) );
    view.allowAsyncOverlap( hashed_string( "Shadow" ) );
    view.setAsyncProducer( &frame );
    view.declareResource( lightGrid, RenderGraphResourceType::External );
    SW_REQUIRE_TRUE( view.compile() );

    unique_ptr<IRHICommandList> pGraphics = device.createCommandList();
    unique_ptr<IRHICommandList> pResume   = device.createCommandList();
    unique_ptr<IRHICommandList> pAsync    = device.createAsyncComputeCommandList();
    const auto                  runFrame  = [&]( TaskSubsystem& taskManager, const utf8* pExpectedQueue )
    {
        const ManualClock clock{ MonotonicMilliseconds{ 0 } };
        device._listQueueEvent.clear();
        device._listExecuted.clear();
        RenderGraphExecutionContext frameContext;
        pGraphics->beginCommandList();
        SW_REQUIRE_TRUE( frame.executeOnQueues( frameContext, device, *pGraphics, pAsync.get(), RenderGraphFinalJoin::Deferred, pResume.get() ) );
        SW_EXPECT_TRUE( frame.hasHeldAsyncBatch() );
        SW_EXPECT_TRUE( device._listQueueEvent.empty() );
        SW_EXPECT_TRUE( RenderGraphTestAccess::hasPendingAsync( frame ) );
        SW_EXPECT_TRUE( static_cast<test::FakeRHICommandList*>( pGraphics.get() )->_bOpen == SW_FALSE );
        SW_EXPECT_TRUE( static_cast<test::FakeRHICommandList*>( pResume.get() )->_bOpen == SW_TRUE );

        const thread::id       callerThreadID  = ThreadUtil::getCurrentThreadID();
        uint32                 callerJobCount = 0;
        const Delegate<void()> callerJob      = SW_DELEGATE_LAMBDA( Delegate<void()>, [&callerThreadID, &callerJobCount, &frame, &device, &pResume]()
        {
            SW_EXPECT_TRUE( ThreadUtil::getCurrentThreadID() == callerThreadID );
            ++callerJobCount;
            frame.submitHeldAsyncBatch();
            device.executeCommandList( pResume->closeCommandList() );
        } );
        RenderGraphExecutionContext viewContext;
        SW_REQUIRE_TRUE( view.executeParallel( viewContext, taskManager, device, clock, callerJob ) );
        SW_EXPECT_EQUAL( uint32( 1 ), callerJobCount );
        SW_EXPECT_FALSE( frame.hasHeldAsyncBatch() );
        SW_EXPECT_FALSE( RenderGraphTestAccess::hasPendingAsync( frame ) );
        SW_EXPECT_EQUAL( string( pExpectedQueue ), joinQueueTypes( device ) );
        SW_REQUIRE_TRUE( device._listExecuted.size() >= 2 );
        SW_EXPECT_TRUE( device._listExecuted[0] == pGraphics.get() ); // 포크 앞 조각
        SW_EXPECT_TRUE( device._listExecuted[1] == pResume.get() );   // 포크 뒤 조각
        frame.submitHeldAsyncBatch();                                       // 이미 냈으면 아무것도 하지 않는다
        SW_EXPECT_EQUAL( string( pExpectedQueue ), joinQueueTypes( device ) );
    };

    // 포크 앞 G, 묶음 F, 포크 뒤 G, 그림자 조각 G, 조인 G J G, 읽는 조각 G
    {
        TaskSubsystem taskManager;
        SW_REQUIRE_TRUE( taskManager.initialize( 2 ) );
        runFrame( taskManager, "GFGGGJGG" );
    }
    bReadEvents = true;
    {
        const test::HeldWorkers heldWorkers;
        runFrame( heldWorkers._taskSubsystem, "GFGGGJGG" );
        SW_EXPECT_EQUAL( size_t{ 3 }, eventCount ); // 기록을 시작할 때 이미 G F G 를 냈다
    }
    // 병렬 기록을 못 하면 먼저 내고 리스트 하나에 이어 기록한다 — 포크 앞 G, F, 포크 뒤 G, 그림자까지 G, J, 읽는 패스 G
    device._bParallelRecording = SW_FALSE;
    eventCount                 = 0;
    runFrame( engine::EngineScopeUtil::getSubsystem<TaskSubsystem>(), "GFGGJG" );
    SW_EXPECT_EQUAL( size_t{ 3 }, eventCount );
}

/**
 * @brief [RenderGraphTest] 굳힌 실행의 계획은 그래프가 그 뒤 계획을 상한 넘게 더해 옛 것을 비워도 산다
 * @details 뷰를 여럿 준비하는 동안 새 조합이 상한을 넘기면 `addPlan` 이 오래 고르지 않은 계획을 버린다. 변이: 굳힌 실행이 계획을 공유로 쥐지 않으면(번호 · 참조) 다른 계획이나 놓은 메모리를 돈다.
 */
SW_TEST_CASE( RenderGraphTest, PreparedRunKeepsItsPlanAfterThePlanCacheIsCleared )
{
    const hashed_string arrPass[]  = { hashed_string( "P0" ), hashed_string( "P1" ), hashed_string( "P2" ), hashed_string( "P3" ), hashed_string( "P4" ), hashed_string( "P5" ), hashed_string( "P6" ) };
    constexpr uint32    kPassCount = 7; // 조합 2^7 = 128 — 계획 상한(64)을 넘는다
    RenderGraph      graph;
    vector<uint32>   listRun;
    for ( uint32 passIndex = 0; passIndex < kPassCount; ++passIndex )
    {
        const RenderGraphPassExecuteFunction record = SW_DELEGATE_LAMBDA( RenderGraphPassExecuteFunction, [&listRun]( const RenderGraphPassContext& context )
        { listRun.push_back( context._payload ); } );
        SW_REQUIRE_TRUE( graph.addPass( arrPass[passIndex], { RenderGraphRenderTarget{ hashed_string( "Color" ) } }, record,
                                        RHIQueueType::Graphics, passIndex ) );
    }
    SW_REQUIRE_TRUE( graph.compile() );

    const auto makeState = []( uint32 mask )
    {
        vector<uint8> listState( kPassCount, uint8{ 0 } );
        for ( uint32 passIndex = 0; passIndex < kPassCount; ++passIndex )
        {
            listState[passIndex] = static_cast<uint8>( ( mask >> passIndex ) & 1u );
        }
        return listState;
    };
    graph.addPlan( makeState( 1u ), {} ); // 0 번 패스만 빠진 계획
    RenderGraph::PreparedRun run;
    SW_REQUIRE_TRUE( graph.prepareRun( run ) );
    for ( uint32 mask = 2; mask < ( 1u << kPassCount ); ++mask )
    {
        graph.addPlan( makeState( mask ), {} );
    }
    SW_REQUIRE_FALSE( graph.selectPlan( makeState( 1u ) ) ); // 캐시에서는 비워졌다

    test::FakeRHICommandList    cmd( 0 );
    RenderGraphExecutionContext context;
    graph.recordRun( run, context, cmd );
    SW_REQUIRE_EQUAL( size_t{ kPassCount - 1u }, listRun.size() );
    for ( uint32 index = 0; index < static_cast<uint32>( listRun.size() ); ++index )
    {
        SW_EXPECT_EQUAL( index + 1u, listRun[index] );
    }
}

/**
 * @brief [RenderGraphTest] 따로 기록하는 리스트는 뒤에서 쓸 읽기 접근 들인 버퍼를 앞에 요청한다
 * @details 병렬 기록 리스트는 첫 전이를 시작 상태로 받는다. 요청이 빠지면, 선언 없이 간접 인자로 읽은 버퍼를 같은 리스트가 뒤에 UAV 로 옮길 때 그 전이가 삼켜져
 *          앞의 간접 그리기가 UAV 상태에서 돈다(DX12 검증 527 · 538). 변이: 요청을 빼면 첫 단언이 진다.
 */
SW_TEST_CASE( RenderGraphTest, SeparatelyRecordedListRequestsImportsItWritesLater )
{
    const hashed_string args( "CullArgs" );
    RHIStructuredBuffer buffer{};
    buffer._buffer           = RHIBufferHandle{ 51 };
    buffer._elementSize      = 20;
    buffer._capacityElements = 4;
    RenderGraphImportedResourceTable table;
    table.registerBuffer( args, 0, buffer, RenderGraphAccess::IndirectArgs );

    ManualClock clock{ MonotonicMilliseconds{ 0 } };
    RenderGraph graph;
    // 첫 패스는 인자 버퍼를 선언하지 않는다 — 장면을 그리는 패스처럼 들인 접근에 기댄다. 둘째는 2 단계 가림의 뒤 단계처럼 쓴다.
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Draw" ), { RenderGraphRenderTarget{ hashed_string( "Color" ) } }, makeTimedPass( clock, kLongPassCost ) ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Late" ), { RenderGraphRenderTarget{ hashed_string( "Color" ) }, RenderGraphBufferUAV{ args } }, makeTimedPass( clock, kLongPassCost ) ) );
    graph.importResources( table );
    SW_REQUIRE_TRUE( graph.compile() );
    recordIssuedBarriers( graph );

    RenderGraph::PreparedRun run;
    SW_REQUIRE_TRUE( graph.prepareRun( run ) );
    test::FakeRHICommandList    cmd( 0 );
    RenderGraphExecutionContext context;
    graph.recordRun( run, context, cmd );
    SW_REQUIRE_FALSE( cmd._listNote.empty() );
    SW_EXPECT_TRUE( cmd._listNote[0]._resource == args );
    SW_EXPECT_EQUAL( static_cast<uint32>( RenderGraphAccess::IndirectArgs ), cmd._listNote[0]._access );
}

/**
 * @brief [RenderGraphTest] 이름이 원본으로 바뀌어 한 레벨에서 같은 자원을 다르게 읽게 되면 레벨을 가른다 — 병렬로 기록해도 전이가 패스마다 맞다
 * @details 컴퓨트 패스(UAV 읽기)와 그리기 패스(셰이더 읽기)가 꺼진 효과 뒤에서 같은 원본을 읽는 모양이다. 결함이면 레벨의 전이 하나가 둘 중 하나의 상태만 맞춘다.
 *          변이: 작은 레벨로 가르지 않으면 원본의 UAV 전이가 하나도 나가지 않거나 셰이더 읽기가 빠져 진다.
 */
SW_TEST_CASE( RenderGraphTest, PlanSplitsLevelWithMixedForwardedReads )
{
    const hashed_string color( "SceneColor" );
    const hashed_string effect( "EffectColor" );
    atomic<int32>       callCount{ 0 };
    RenderGraph         graph;
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Scene" ), { RenderGraphRenderTarget{ color } }, makeCountingPass( callCount ), RHIQueueType::Graphics, 0 ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Effect" ), { RenderGraphTextureSRV{ color }, RenderGraphRenderTarget{ effect } }, makeCountingPass( callCount ), RHIQueueType::Graphics, 1 ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Compute" ), { RenderGraphTextureUAVRead{ effect }, RenderGraphTextureUAV{ hashed_string( "OutA" ) } }, makeCountingPass( callCount ),
                                    RHIQueueType::Graphics, 2 ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Gate" ), { RenderGraphRenderTarget{ hashed_string( "Gate" ) } }, makeCountingPass( callCount ), RHIQueueType::Graphics, 3 ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Gate2" ), { RenderGraphTextureSRV{ hashed_string( "Gate" ) }, RenderGraphRenderTarget{ hashed_string( "Gate2" ) } }, makeCountingPass( callCount ),
                                    RHIQueueType::Graphics, 4 ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Draw" ), { RenderGraphTextureSRV{ color }, RenderGraphTextureSRV{ hashed_string( "Gate2" ) }, RenderGraphRenderTarget{ hashed_string( "OutB" ) } },
                                    makeCountingPass( callCount ), RHIQueueType::Graphics, 5 ) );
    SW_REQUIRE_TRUE( graph.compile() );
    SW_REQUIRE_EQUAL( size_t{ 3 }, graph.getExecutionLevels().size() );
    SW_REQUIRE_EQUAL( size_t{ 2 }, graph.getExecutionLevels()[2].size() ); // Compute · Draw 가 한 레벨

    graph.addPlan( {
                       0, 1, 0, 0, 0, 0
    },
                   { { effect, color } } );
    vector<RenderGraphBarrier> listBarrier;
    collectBarriers( graph, listBarrier );
    test::FakeRHIDevice         device;
    RenderGraphExecutionContext context;
    SW_REQUIRE_TRUE( graph.executeParallel( context, engine::EngineScopeUtil::getSubsystem<TaskSubsystem>(), device ) );
    SW_EXPECT_EQUAL( 5, callCount.load() );
    SW_EXPECT_TRUE( hasBarrier( listBarrier, color, RenderGraphAccess::UnorderedAccessRead ) );
    SW_EXPECT_TRUE( hasBarrier( listBarrier, color, RenderGraphAccess::ShaderRead ) );
}

/**
 * @brief [RenderGraphTest] UAV 쓰기 뒤의 UAV 쓰기 · UAV 읽기는 상태가 그대로라도 UAV 배리어를 받고, UAV 읽기끼리는 아무것도 받지 않는다(텍스처 · 버퍼 같음)
 * @details 컴퓨트 패스 둘이 같은 첨부를 이어 쓰거나 읽을 때 앞 쓰기를 기다리는 길이다 — 레벨 콜백이 텍스처면 `uavBarrierTexture`, 버퍼면 `uavBarrier` 를 낸다.
 *          변이: UAV 읽기를 UAV 배리어 조건에서 빼면 둘째 단언이, UAV 읽기끼리 배리어를 내면 셋째 단언이 진다.
 */
SW_TEST_CASE( RenderGraphTest, UnorderedAccessReadWaitsForPriorWrite )
{
    const hashed_string target( "ComputeColor" );
    RenderGraph         graph;
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Writer" ), { RenderGraphTextureUAV{ target } } ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "ReaderA" ), { RenderGraphTextureUAVRead{ target }, RenderGraphTextureUAV{ hashed_string( "OutA" ) } } ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "ReaderB" ), { RenderGraphTextureUAVRead{ target }, RenderGraphTextureUAV{ hashed_string( "OutB" ) } } ) );
    SW_REQUIRE_TRUE( graph.compile() );
    vector<RenderGraphBarrier> listBarrier;
    collectBarriers( graph, listBarrier );
    RenderGraphExecutionContext context;
    SW_REQUIRE_TRUE( graph.execute( context ) );
    uint32 uavBarrierCount = 0;
    uint32 targetCount     = 0;
    for ( const RenderGraphBarrier& barrier : listBarrier )
    {
        if ( barrier._resource != target )
            continue;
        ++targetCount;
        uavBarrierCount += barrier._bUAVBarrier != 0 ? 1u : 0u;
    }
    SW_EXPECT_EQUAL( 2u, targetCount );     // 쓰기 앞 전이 하나 + 읽기 앞 UAV 배리어 하나(두 읽기는 한 레벨이라 한 번)
    SW_EXPECT_EQUAL( 1u, uavBarrierCount ); // 쓰기 → 읽기
    // 두 읽기는 같은 레벨이다(쓰기가 아니라 간선이 없다).
    SW_REQUIRE_EQUAL( size_t{ 2 }, graph.getExecutionLevels().size() );
    SW_EXPECT_EQUAL( size_t{ 2 }, graph.getExecutionLevels()[1].size() );
}

/**
 * @brief [RenderGraphTest] 그래프가 처음 병렬로 도는 실행도 `allocateBuffers` 가 마련한 버퍼를 그대로 쓴다 — 표에 적은 번호가 풀리지 않는다
 * @details 첫 병렬 실행은 커맨드 리스트를 처음 만드는 "디바이스 바뀜" 이라 예전에는 버퍼 풀까지 놓았다(디퍼드 전환 뒤 타일 분류가 풀린 UAV 를 걸었다).
 *          변이: 리스트를 버릴 때 풀까지 놓으면 실행 뒤 칸이 0 이다.
 */
SW_TEST_CASE( RenderGraphTest, FirstParallelRunKeepsTheAllocatedBuffers )
{
    const hashed_string buffer( "TransientParallel" );
    RenderGraph         graph;
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Write" ), { RenderGraphBufferUAV{ buffer } } ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "Read" ), { RenderGraphBufferSRV{ buffer }, RenderGraphTextureUAV{ hashed_string( "Out" ) } } ) );
    SW_REQUIRE_TRUE( graph.compile() );
    test::FakeRHIDevice device;
    device._bufferSRV = RHIBufferSRVIndex{ 1 };
    RenderGraphImportedResourceTable table;
    graph.importResources( table );
    graph.createBuffer( buffer, RenderGraph::BufferDesc{ sizeof( uint32 ), 64, RHIBufferUsage::Structured | RHIBufferUsage::ShaderResource } );
    graph.allocateBuffers( device, table );
    SW_REQUIRE_EQUAL( 1u, device._structuredCreateCount );
    RenderGraphExecutionContext context;
    SW_REQUIRE_TRUE( graph.executeParallel( context, engine::EngineScopeUtil::getSubsystem<TaskSubsystem>(), device ) );
    SW_EXPECT_EQUAL( 1u, device._structuredCreateCount );
    SW_EXPECT_TRUE( device._listDestroyedBuffer.empty() ); // 칸을 놓았다면 그 버퍼가 파괴에 닿는다
    graph.releaseDeviceResources();
}

/**
 * @brief [RenderGraphTest] 그래프가 만든 버퍼는 레벨 구간이 겹치지 않으면 한 버퍼를 나눠 쓰고, 다음 실행(다음 뷰)도 같은 버퍼를 다시 쓴다
 * @details 사슬 Write A → Read A(Write B) → Read B(Write C) → Read C 에서 A · B, B · C 는 한 레벨에서 겹치고 A · C 는 겹치지 않는다.
 *          변이: 겹침을 보지 않으면 칸이 하나, 나눠 쓰지 않으면 셋이다. 등록을 들이면 첫 사용의 전이가 사라진다.
 */
SW_TEST_CASE( RenderGraphTest, CreatedBuffersShareOneBufferWhenLevelsDoNotOverlap )
{
    const hashed_string bufferA( "TransientA" );
    const hashed_string bufferB( "TransientB" );
    const hashed_string bufferC( "TransientC" );
    RenderGraph         graph;
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "WriteA" ), { RenderGraphBufferUAV{ bufferA } } ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "WriteB" ), { RenderGraphBufferSRV{ bufferA }, RenderGraphBufferUAV{ bufferB } } ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "WriteC" ), { RenderGraphBufferSRV{ bufferB }, RenderGraphBufferUAV{ bufferC } } ) );
    SW_REQUIRE_TRUE( graph.addPass( hashed_string( "ReadC" ), { RenderGraphBufferSRV{ bufferC }, RenderGraphTextureUAV{ hashed_string( "Out" ) } } ) );
    SW_REQUIRE_TRUE( graph.compile() );
    vector<RenderGraphBarrier> listBarrier;
    collectIssuedBarriers( graph, listBarrier );

    test::FakeRHIDevice device;
    device._bufferSRV = RHIBufferSRVIndex{ 1 };
    constexpr RenderGraph::BufferDesc kDesc{ sizeof( uint32 ), 64, RHIBufferUsage::Structured | RHIBufferUsage::ShaderResource };
    RHIBufferHandle                 firstRunA{};
    for ( uint32 run = 0; run < 2; ++run )
    {
        RenderGraphImportedResourceTable table;
        graph.importResources( table );
        for ( const hashed_string& name : { bufferC, bufferA, bufferB, hashed_string( "NoPassDeclaresIt" ) } )
        {
            graph.createBuffer( name, kDesc );
        }
        graph.allocateBuffers( device, table );
        SW_EXPECT_EQUAL( 2u, device._structuredCreateCount ); // 칸 둘 — 둘째 실행도 새로 만들지 않는다
        SW_EXPECT_TRUE( table.findBuffer( bufferA, 0 ) == table.findBuffer( bufferC, 0 ) );
        SW_EXPECT_TRUE( table.findBuffer( bufferA, 0 ) != table.findBuffer( bufferB, 0 ) );
        SW_EXPECT_TRUE( RenderGraphImportedResourceTableTestAccess::findEntry( table, hashed_string( "NoPassDeclaresIt" ), 0 ) == nullptr );
        if ( run == 1 )
            SW_EXPECT_TRUE( table.findBuffer( bufferA, 0 ) == firstRunA );
        firstRunA = table.findBuffer( bufferA, 0 );
        listBarrier.clear();
        RenderGraphExecutionContext context;
        SW_REQUIRE_TRUE( graph.execute( context ) );
        const vector<RenderGraphBarrier> listA = findBarriersFor( listBarrier, bufferA );
        SW_REQUIRE_EQUAL( size_t{ 2 }, listA.size() ); // 쓰기 앞 · 읽기 앞 — 들이지 않아 되돌림이 없다
        SW_EXPECT_TRUE( listA[0]._access == RenderGraphAccess::UnorderedAccess );
    }
    graph.releaseDeviceResources();
    SW_EXPECT_EQUAL( size_t{ 2 }, device._listDestroyedBuffer.size() ); // 칸을 모두 놓았다
}

SW_TEST_FILE_END()
