// SubsystemCollection — 의존 순서(동점은 이름 순) · 역순 종료(멈춤 패스 먼저) · 실패와 SkipDependents · 소멸 순서 · 그래프 오류 · 호스트 대상 · 의존하는 것만 다시 세우기 · 초기화의 메모리 태그.
#include "pch.h"

#include "Core/Diagnostics/SubsystemTimingReport.h"
#include "Core/Log/Backend/AsyncLogBackend.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/DelegateSubsystem.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Log/Backend/AsyncLogBackendTestAccess.h"
#include "Unit/Core/Log/FormattedLogCapture.h"
#include "Unit/Core/Log/ScopedGlobalLogBackend.h"
#include "Unit/Core/Subsystem/SubsystemCollectionTestAccess.h"

SW_TEST_FILE_BEGIN( TestSubsystemCollection )

using namespace sw;

namespace
{
    /** @brief 이 테스트의 호스트 종류 비트입니다(비트의 뜻은 쓰는 쪽이 정한다 — 엔진은 `EngineSubsystemHost`). */
    constexpr SubsystemHostMask kTestClient = static_cast<SubsystemHostMask>( 1 << 0 );
    constexpr SubsystemHostMask kTestServer = static_cast<SubsystemHostMask>( 1 << 1 );

    /** @brief 서브시스템이 불린 순서를 적습니다 — "I:" 초기화, "P:" 멈춤(stop), "S:" 종료, "D:" 소멸. */
    struct SubsystemRecorder
    {
        vector<string>      _listEvent{};
        vector<MemoryTag>   _listInitializeMemoryTag{}; ///< 초기화가 불린 동안의 할당 태그(초기화한 순서)
        string              _failName{};                ///< 이 이름의 초기화가 `_failResult` 를 돌려준다
        SubsystemInitResult _failResult{ SubsystemInitResult::Succeeded };

        /** @brief @p type 로 시작하는 사건의 이름들을 공백으로 이어 붙입니다. */
        string joinEvents( utf8 type ) const
        {
            string joined;
            for ( const string& event : _listEvent )
            {
                if ( event[0] != type )
                    continue;
                if ( joined.empty() == false )
                    joined += ' ';
                joined.append( string_view{ event }.substr( 2 ) );
            }
            return joined;
        }
    };

    /** @brief 이름 · 의존 · 대상을 받아 불린 순서를 적는 서브시스템입니다. 소멸자도 적는다(소멸 순서를 본다). 할당 태그는 형식이 안다(@p TTag). */
    template <MemoryTag TTag = MemoryTag::EngineMisc>
    class RecordingTestSubsystem final : public Subsystem
    {
    public:
        static constexpr MemoryTag kSubsystemMemoryTag = TTag;

        RecordingTestSubsystem( SubsystemRecorder& recorder, const utf8* pName, vector<const utf8*> listDependency, SubsystemHostMask host = SubsystemHostMask::All )
            : _recorder{ recorder }
            , _pName{ pName }
            , _listDependency{ std::move( listDependency ) }
            , _host{ host }
        {
        }
        ~RecordingTestSubsystem() override { recordEvent( 'D' ); }

        SubsystemInitResult initializeSubsystem() override
        {
            recordEvent( 'I' );
            _recorder._listInitializeMemoryTag.push_back( Memory::getCurrentMemoryTag() );
            return _recorder._failName == _pName ? _recorder._failResult : SubsystemInitResult::Succeeded;
        }
        void stopSubsystem() override { recordEvent( 'P' ); }
        void shutdownSubsystem() override { recordEvent( 'S' ); }

        const utf8*             getSubsystemName() const override { return _pName; }
        span<const utf8* const> getSubsystemDependencies() const override { return _listDependency; }
        SubsystemHostMask       getSubsystemHost() const override { return _host; }

    private:
        /** @brief `<단계>:<이름>` 한 줄을 기록에 더합니다. */
        void recordEvent( utf8 phase )
        {
            StringBuilder<constant::buffer::kMax64> eventBuilder;
            eventBuilder.appendFormat( "%#:%#", phase, _pName );
            _recorder._listEvent.push_back( eventBuilder.toString() );
        }

    private:
        SubsystemRecorder&  _recorder;
        const utf8*         _pName;
        vector<const utf8*> _listDependency;
        SubsystemHostMask   _host;
    };
    using RecordingSubsystem = RecordingTestSubsystem<>;

    /**
     * @brief 렌더러 모양의 그래프입니다(추가 순서는 이름과 어긋나게 둔다).
     *        Config ← Resource ← Scene, Config ← Device ← Renderer ← RenderThread, Device · Scene ← SceneDevice, Tools(의존 없음).
     *        Device 와 그에 기대는 셋은 클라이언트 전용이다.
     */
    void addRendererShapedGraph( SubsystemCollection& collection, SubsystemRecorder& recorder )
    {
        collection.add( sw::make_unique<RecordingSubsystem>( recorder, "SceneDevice", vector<const utf8*>{ "Device", "Scene" }, kTestClient ) );
        collection.add( sw::make_unique<RecordingSubsystem>( recorder, "RenderThread", vector<const utf8*>{ "Renderer" }, kTestClient ) );
        collection.add( sw::make_unique<RecordingSubsystem>( recorder, "Renderer", vector<const utf8*>{ "Device" }, kTestClient ) );
        collection.add( sw::make_unique<RecordingTestSubsystem<MemoryTag::RenderCPU>>( recorder, "Device", vector<const utf8*>{ "Config" }, kTestClient ) );
        collection.add( sw::make_unique<RecordingTestSubsystem<MemoryTag::Scene>>( recorder, "Scene", vector<const utf8*>{ "Resource" }, SubsystemHostMask::All ) );
        collection.add( sw::make_unique<RecordingTestSubsystem<MemoryTag::Asset>>( recorder, "Resource", vector<const utf8*>{ "Config" }, SubsystemHostMask::All ) );
        collection.add( sw::make_unique<RecordingSubsystem>( recorder, "Tools", vector<const utf8*>{} ) );
        collection.add( sw::make_unique<RecordingSubsystem>( recorder, "Config", vector<const utf8*>{} ) );
    }

    /** @brief `addRendererShapedGraph` 의 초기화 순서입니다(의존이 앞, 동점은 이름 순). */
    constexpr const utf8* kRendererShapedOrder = "Config Device Renderer RenderThread Resource Scene SceneDevice Tools";

    /** @brief 이름 목록을 거꾸로 이어 붙입니다. */
    string reverseNames( string_view names )
    {
        const vector<string_view> listName = StringUtil::split( names, " " );
        string                    joined;
        for ( size_t index = listName.size(); index > 0; --index )
        {
            if ( joined.empty() == false )
                joined += ' ';
            joined.append( listName[index - 1] );
        }
        return joined;
    }
} // namespace

/**
 * @brief 순서는 의존이 정하고, 의존이 없는 것끼리는 이름 순이다(추가 순서는 보지 않는다)
 * @details 같은 그래프를 다시 만들어도 같은 순서다.
 */
SW_TEST_CASE( SubsystemCollectionTest, DependenciesOrderAndNameBreaksTies )
{
    SubsystemRecorder   recorder;
    SubsystemCollection collection;
    addRendererShapedGraph( collection, recorder );
    SW_REQUIRE_TRUE_MSG( SubsystemCollectionTestAccess::sort( collection ), collection.getError() );
    SW_REQUIRE_TRUE( collection.initializeAll( kTestClient ) );
    SW_EXPECT_EQUAL( string( kRendererShapedOrder ), recorder.joinEvents( 'I' ) );

    static constexpr const utf8* kArrDDependency[] = { "A", "B" };
    static constexpr const utf8* kArrADependency[] = { "C" };
    const vector<SubsystemNode>  listNode          = {
        {"D", kArrDDependency},
        {"C",              {}},
        {"B",              {}},
        {"A", kArrADependency}
    };
    const expected<SubsystemGraph> result = SubsystemCollectionTestAccess::computeGraph( listNode );
    SW_REQUIRE_TRUE( result.has_value() );
    const SubsystemGraph& graph = *result;
    string                order;
    for ( const uint32 nodeIndex : graph._listOrder )
    {
        if ( order.empty() == false )
            order += ' ';
        order += listNode[nodeIndex]._pName;
    }
    SW_EXPECT_EQUAL( string( "B C A D" ), order );
}

/**
 * @brief 적은 간선(`addDependency`)은 선언한 의존과 같이 순서를 정하고, 순환이면 정렬이 거절한다
 * @details 엔진 공장이 받아 만든 서브시스템의 수명 의존이 이 길로 들어온다. 겹친 간선(같은 간선 두 번 · 이미 선언한 의존)은 하나로 센다.
 */
SW_TEST_CASE( SubsystemCollectionTest, AddedDependencyOrdersLikeADeclaredOne )
{
    SubsystemRecorder   recorder;
    SubsystemCollection collection;
    addRendererShapedGraph( collection, recorder );
    Subsystem& config = collection.getSubsystem( 7 );
    Subsystem& tools  = collection.getSubsystem( 6 );
    collection.addDependency( config, tools );
    collection.addDependency( config, tools );
    collection.addDependency( collection.getSubsystem( 1 ), collection.getSubsystem( 2 ) ); // RenderThread 는 Renderer 를 이미 선언했다
    SW_REQUIRE_TRUE_MSG( SubsystemCollectionTestAccess::sort( collection ), collection.getError() );
    SW_REQUIRE_TRUE( collection.initializeAll( kTestClient ) );
    SW_EXPECT_EQUAL( string( "Tools Config Device Renderer RenderThread Resource Scene SceneDevice" ), recorder.joinEvents( 'I' ) );
    collection.shutdownAll();

    collection.addDependency( tools, config );
    SW_EXPECT_FALSE( SubsystemCollectionTestAccess::sort( collection ) );
}

/**
 * @brief 종료는 초기화의 정확한 역순이고, 두 번 불러도 다시 내리지 않는다
 */
SW_TEST_CASE( SubsystemCollectionTest, ShutdownRunsInReverseOfInitialization )
{
    SubsystemRecorder   recorder;
    SubsystemCollection collection;
    addRendererShapedGraph( collection, recorder );
    SW_REQUIRE_TRUE( collection.initializeAll( kTestClient ) );
    collection.shutdownAll();
    collection.shutdownAll();
    SW_EXPECT_EQUAL( reverseNames( kRendererShapedOrder ), recorder.joinEvents( 'P' ) );
    SW_EXPECT_EQUAL( reverseNames( kRendererShapedOrder ), recorder.joinEvents( 'S' ) );
    SW_EXPECT_TRUE( collection.getInitializedIndices().empty() );
}

/**
 * @brief 종료 전 단계(stop)는 어느 종료보다도 먼저 모두에 역순으로 한 번씩 불린다(두 패스)
 * @details 한 서브시스템이 stop 에서 비우는 남은 일이, 그보다 뒤에 초기화된(먼저 내려갈) 서브시스템을 부를 수 있어야 한다 — 그래서 패스가 둘이다.
 */
SW_TEST_CASE( SubsystemCollectionTest, StopPassRunsBeforeEveryShutdown )
{
    SubsystemRecorder   recorder;
    SubsystemCollection collection;
    addRendererShapedGraph( collection, recorder );
    SW_REQUIRE_TRUE( collection.initializeAll( kTestClient ) );
    recorder._listEvent.clear();
    collection.shutdownAll();

    const size_t count = 8;
    SW_REQUIRE_EQUAL( count * 2, recorder._listEvent.size() );
    for ( size_t eventIndex = 0; eventIndex < recorder._listEvent.size(); ++eventIndex )
    {
        const utf8 expectedType = eventIndex < count ? 'P' : 'S';
        SW_EXPECT_TRUE_MSG( recorder._listEvent[eventIndex][0] == expectedType, recorder._listEvent[eventIndex] );
    }
    SW_EXPECT_EQUAL( reverseNames( kRendererShapedOrder ), recorder.joinEvents( 'P' ) );
}

/**
 * @brief 실패하면 거기서 멈추고 초기화한 것만 역순으로 내리며, 소멸은 실패한 것 · 닿지 못한 것까지 모두 역순이다
 */
SW_TEST_CASE( SubsystemCollectionTest, FailureStopsAndShutsDownOnlyInitialized )
{
    SubsystemRecorder recorder;
    recorder._failName   = "Renderer";
    recorder._failResult = SubsystemInitResult::Failed;
    SubsystemCollection collection;
    addRendererShapedGraph( collection, recorder );
    SW_EXPECT_FALSE( collection.initializeAll( kTestClient ) );
    SW_EXPECT_EQUAL( string( "Config Device Renderer" ), recorder.joinEvents( 'I' ) );

    collection.destroyAll();
    SW_EXPECT_EQUAL( string( "Device Config" ), recorder.joinEvents( 'P' ) );
    SW_EXPECT_EQUAL( string( "Device Config" ), recorder.joinEvents( 'S' ) );
    SW_EXPECT_EQUAL( reverseNames( kRendererShapedOrder ), recorder.joinEvents( 'D' ) );
    SW_EXPECT_EQUAL( 0u, collection.getSubsystemCount() );
}

/**
 * @brief `SkipDependents` 는 그것에 (간접으로라도) 의존하는 것만 건너뛰고, 건너뛴 것은 종료를 받지 않는다
 */
SW_TEST_CASE( SubsystemCollectionTest, SkipDependentsSkipsEveryDependent )
{
    SubsystemRecorder recorder;
    recorder._failName   = "Device";
    recorder._failResult = SubsystemInitResult::SkipDependents;
    SubsystemCollection collection;
    addRendererShapedGraph( collection, recorder );
    SW_REQUIRE_TRUE( collection.initializeAll( kTestClient ) );
    SW_EXPECT_EQUAL( string( "Config Device Resource Scene Tools" ), recorder.joinEvents( 'I' ) );
    collection.shutdownAll();
    SW_EXPECT_EQUAL( string( "Tools Scene Resource Device Config" ), recorder.joinEvents( 'P' ) );
    SW_EXPECT_EQUAL( string( "Tools Scene Resource Device Config" ), recorder.joinEvents( 'S' ) );
}

/**
 * @brief 소멸은 모든 종료가 끝난 뒤에 모두를 초기화 순서의 역순으로 지운다(소멸자도 같다)
 */
SW_TEST_CASE( SubsystemCollectionTest, DestroyRunsAfterEveryShutdownInReverseOrder )
{
    SubsystemRecorder recorder;
    {
        SubsystemCollection collection;
        addRendererShapedGraph( collection, recorder );
        SW_REQUIRE_TRUE( collection.initializeAll( kTestClient ) );
    }
    const size_t count = 8;
    SW_REQUIRE_EQUAL( count * 4, recorder._listEvent.size() );
    constexpr utf8 kTypeByPass[] = { 'I', 'P', 'S', 'D' };
    for ( size_t eventIndex = 0; eventIndex < recorder._listEvent.size(); ++eventIndex )
    {
        const utf8 expectedType = kTypeByPass[eventIndex / count];
        SW_EXPECT_TRUE_MSG( recorder._listEvent[eventIndex][0] == expectedType, recorder._listEvent[eventIndex] );
    }
    SW_EXPECT_EQUAL( reverseNames( kRendererShapedOrder ), recorder.joinEvents( 'D' ) );
}

/**
 * @brief 초기화하지 않은 목록의 소멸은 종료를 부르지 않고 모두를 의존의 역순으로 지운다
 */
SW_TEST_CASE( SubsystemCollectionTest, DestroyWithoutInitializeOnlyDestroys )
{
    SubsystemRecorder   recorder;
    SubsystemCollection collection;
    addRendererShapedGraph( collection, recorder );
    SW_REQUIRE_TRUE( SubsystemCollectionTestAccess::sort( collection ) );
    collection.destroyAll();
    SW_EXPECT_EQUAL( string( "" ), recorder.joinEvents( 'P' ) );
    SW_EXPECT_EQUAL( string( "" ), recorder.joinEvents( 'S' ) );
    SW_EXPECT_EQUAL( reverseNames( kRendererShapedOrder ), recorder.joinEvents( 'D' ) );
}

/**
 * @brief 역방향 의존(`getSubsystemDependents`)은 적은 이름을 자기 뒤에 세우고, 목록에 없는 이름은 건너뛴다
 * @details 낮은 층의 서브시스템은 높은 층의 이름 상수를 include 할 수 없다 — 높은 층 쪽이 "이것들은 내 뒤" 라고 적는다. 이름이 앞인 것이 먼저라는 동점 규칙을
 *          거슬러야 순서가 바뀐 것을 확인할 수 있으므로, 뒤에 서야 하는 쪽 이름을 앞 글자로 둔다.
 */
SW_TEST_CASE( SubsystemCollectionTest, DependentsInitializeAfterTheDeclarer )
{
    static constexpr const utf8* kArrDependent[] = { "Alpha", "NotRegistered" };
    SubsystemNode                later{ "Alpha", {} };
    SubsystemNode                declarer{ "Zulu", {} };
    declarer._listDependent               = kArrDependent;
    const expected<SubsystemGraph> result = SubsystemCollectionTestAccess::computeGraph( { later, declarer } );
    SW_REQUIRE_TRUE( result.has_value() );
    const SubsystemGraph& graph = *result;
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), graph._listOrder.size() );
    SW_EXPECT_EQUAL( 1u, graph._listOrder[0] ); // Zulu 가 먼저
    SW_EXPECT_EQUAL( 0u, graph._listOrder[1] );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), graph._listDependency[0].size() );
    SW_EXPECT_EQUAL( 1u, graph._listDependency[0][0] );
}

/**
 * @brief 순환 · 모르는 의존 · 같은 이름은 정렬 오류이고 기동하지 않는다(소멸은 추가의 역순으로라도 한다)
 */
SW_TEST_CASE( SubsystemCollectionTest, InvalidGraphIsRejected )
{
    SubsystemRecorder   recorder;
    SubsystemCollection collection;
    collection.add( sw::make_unique<RecordingSubsystem>( recorder, "A", vector<const utf8*>{ "C" } ) );
    collection.add( sw::make_unique<RecordingSubsystem>( recorder, "B", vector<const utf8*>{ "A" } ) );
    collection.add( sw::make_unique<RecordingSubsystem>( recorder, "C", vector<const utf8*>{ "B" } ) );
    collection.add( sw::make_unique<RecordingSubsystem>( recorder, "D", vector<const utf8*>{} ) );
    SW_EXPECT_FALSE( SubsystemCollectionTestAccess::sort( collection ) );
    SW_EXPECT_EQUAL( string( "Subsystems in or behind a dependency cycle: A B C" ), collection.getError() );
    SW_EXPECT_FALSE( collection.initializeAll( kTestClient ) );
    SW_EXPECT_TRUE( recorder._listEvent.empty() );
    collection.destroyAll();
    SW_EXPECT_EQUAL( string( "D C B A" ), recorder.joinEvents( 'D' ) );

    static constexpr const utf8*   kArrMissing[] = { "Missing" };
    const expected<SubsystemGraph> missing       = SubsystemCollectionTestAccess::computeGraph( {
        { "A", kArrMissing }
    } );
    SW_REQUIRE_FALSE( missing.has_value() );
    SW_EXPECT_TRUE( missing.error().type() == Error::Type::NotFound );
    SW_EXPECT_TRUE( missing.error().detail() == "A -> Missing" );
    const expected<SubsystemGraph> twice = SubsystemCollectionTestAccess::computeGraph( {
        {"A", {}},
        {"A", {}}
    } );
    SW_REQUIRE_FALSE( twice.has_value() );
    SW_EXPECT_TRUE( twice.error().type() == Error::Type::AlreadyExists );
    SW_EXPECT_TRUE( twice.error().detail() == "A" );
}

/**
 * @brief 서버에서 도는 것이 클라이언트 전용에 의존하면 정렬 오류다(대상 어긋남)
 */
SW_TEST_CASE( SubsystemCollectionTest, TargetMismatchIsRejected )
{
    SubsystemRecorder   recorder;
    SubsystemCollection collection;
    collection.add( sw::make_unique<RecordingSubsystem>( recorder, "Device", vector<const utf8*>{}, kTestClient ) );
    collection.add( sw::make_unique<RecordingSubsystem>( recorder, "Scene", vector<const utf8*>{ "Device" }, SubsystemHostMask::All ) );
    SW_EXPECT_FALSE( SubsystemCollectionTestAccess::sort( collection ) );
    SW_EXPECT_EQUAL( string( "Subsystem 'Scene' runs on a host where its dependency 'Device' does not" ), collection.getError() );
}

/**
 * @brief 호스트 대상과 겹치지 않는 것은 초기화 · 종료하지 않고, 소멸은 모두 받는다
 */
SW_TEST_CASE( SubsystemCollectionTest, ServerTargetSkipsClientSubsystems )
{
    SubsystemRecorder   recorder;
    SubsystemCollection collection;
    addRendererShapedGraph( collection, recorder );
    SW_REQUIRE_TRUE_MSG( SubsystemCollectionTestAccess::sort( collection ), collection.getError() );
    SW_REQUIRE_TRUE( collection.initializeAll( kTestServer ) );
    SW_EXPECT_EQUAL( string( "Config Resource Scene Tools" ), recorder.joinEvents( 'I' ) );
    collection.destroyAll();
    SW_EXPECT_EQUAL( string( "Tools Scene Resource Config" ), recorder.joinEvents( 'S' ) );
    SW_EXPECT_EQUAL( reverseNames( kRendererShapedOrder ), recorder.joinEvents( 'D' ) );
}

/**
 * @brief 하나에 (간접으로라도) 의존하는 것만 역순으로 내렸다가 같은 본문으로 다시 세우고, 그 뒤 종료 순서는 처음과 같다
 */
SW_TEST_CASE( SubsystemCollectionTest, DependentsRestartWithTheSameBodies )
{
    SubsystemRecorder   recorder;
    SubsystemCollection collection;
    addRendererShapedGraph( collection, recorder );
    SW_REQUIRE_TRUE( collection.initializeAll( kTestClient ) );
    const Subsystem* pDevice = nullptr;
    for ( uint32 index = 0; index < collection.getSubsystemCount(); ++index )
    {
        if ( string_view{ collection.getSubsystem( index ).getSubsystemName() } == "Device" )
            pDevice = &collection.getSubsystem( index );
    }
    SW_REQUIRE_TRUE( pDevice != nullptr );
    recorder._listEvent.clear();

    collection.shutdownDependents( *pDevice );
    SW_EXPECT_EQUAL( string( "SceneDevice RenderThread Renderer" ), recorder.joinEvents( 'P' ) );
    SW_EXPECT_EQUAL( string( "SceneDevice RenderThread Renderer" ), recorder.joinEvents( 'S' ) );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 6 ), recorder._listEvent.size() );
    SW_EXPECT_TRUE( recorder._listEvent[2][0] == 'P' && recorder._listEvent[3][0] == 'S' ); // 모두 멈춘 뒤에 종료한다

    SW_EXPECT_TRUE( collection.restartStopped() );
    SW_EXPECT_EQUAL( string( "Renderer RenderThread SceneDevice" ), recorder.joinEvents( 'I' ) );
    SW_EXPECT_TRUE( collection.restartStopped() ); // 다시 세울 것이 남지 않았다
    SW_EXPECT_EQUAL( string( "Renderer RenderThread SceneDevice" ), recorder.joinEvents( 'I' ) );

    // 다시 선 것도 성공한 초기화 한 번마다 stop · 종료를 한 번씩 받는다.
    recorder._listEvent.clear();
    collection.shutdownAll();
    SW_EXPECT_EQUAL( reverseNames( kRendererShapedOrder ), recorder.joinEvents( 'P' ) );
    SW_EXPECT_EQUAL( reverseNames( kRendererShapedOrder ), recorder.joinEvents( 'S' ) );
}

/**
 * @brief 다시 세우다 실패하면 거기서 멈추고, 서지 못한 것은 종료 대상에서 빠진다
 */
SW_TEST_CASE( SubsystemCollectionTest, FailedRestartLeavesTheRestStopped )
{
    SubsystemRecorder   recorder;
    SubsystemCollection collection;
    addRendererShapedGraph( collection, recorder );
    SW_REQUIRE_TRUE( collection.initializeAll( kTestClient ) );
    const Subsystem* pDevice = nullptr;
    for ( uint32 index = 0; index < collection.getSubsystemCount(); ++index )
    {
        if ( string_view{ collection.getSubsystem( index ).getSubsystemName() } == "Device" )
            pDevice = &collection.getSubsystem( index );
    }
    SW_REQUIRE_TRUE( pDevice != nullptr );
    collection.shutdownDependents( *pDevice );
    recorder._failName   = "RenderThread";
    recorder._failResult = SubsystemInitResult::Failed;
    SW_EXPECT_FALSE( collection.restartStopped() );

    recorder._listEvent.clear();
    collection.shutdownAll();
    SW_EXPECT_EQUAL( string( "Tools Scene Resource Renderer Device Config" ), recorder.joinEvents( 'P' ) );
    SW_EXPECT_EQUAL( string( "Tools Scene Resource Renderer Device Config" ), recorder.joinEvents( 'S' ) );
}

/**
 * @brief 초기화(기동 · 재시작)는 서브시스템이 선언한 메모리 태그 아래에서 돈다
 */
SW_TEST_CASE( SubsystemCollectionTest, InitializeRunsUnderTheSubsystemMemoryTag )
{
    if constexpr ( kMemoryTagScopesEnabled == false )
    {
        SW_EXPECT_FALSE( kMemoryTagScopesEnabled ); // 태그 구간이 없는 구성 — 볼 것이 없다
        return;
    }
    const MemoryTag     callerTag = Memory::getCurrentMemoryTag();
    SubsystemRecorder   recorder;
    SubsystemCollection collection;
    addRendererShapedGraph( collection, recorder );
    SW_REQUIRE_TRUE( collection.initializeAll( kTestClient ) );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 8 ), recorder._listInitializeMemoryTag.size() );
    // 순서: Config Device Renderer RenderThread Resource Scene SceneDevice Tools
    SW_EXPECT_TRUE( recorder._listInitializeMemoryTag[0] == MemoryTag::EngineMisc );
    SW_EXPECT_TRUE( recorder._listInitializeMemoryTag[1] == MemoryTag::RenderCPU );
    SW_EXPECT_TRUE( recorder._listInitializeMemoryTag[4] == MemoryTag::Asset );
    SW_EXPECT_TRUE( recorder._listInitializeMemoryTag[5] == MemoryTag::Scene );
    SW_EXPECT_TRUE( Memory::getCurrentMemoryTag() == callerTag ); // 구간이 끝나면 부른 쪽의 태그로 돌아온다(선 엔진의 주 스레드는 Unknown 이 아닐 수 있다)

    // 한 형식이 여러 용도를 맡는 짝은 형식 상수가 아니라 만들 때 받은 용도로 시작한다.
    MemoryTag           startTag = MemoryTag::Unknown;
    SubsystemCollection stages;
    stages.add( sw::make_unique<DelegateSubsystem>( "Stage", MemoryTag::Editor, span<const utf8* const>{}, SW_DELEGATE_LAMBDA( DelegateSubsystem::StartDelegate, [&startTag]()
    {
        startTag = Memory::getCurrentMemoryTag();
        return true;
    } ),
                                                    nullptr ) );
    SW_EXPECT_TRUE( stages.initializeAll( kTestClient ) );
    SW_EXPECT_TRUE( startTag == MemoryTag::Editor );
}

/**
 * @brief [SubsystemCollectionTest] 목록 밖에서 따로 드는 서브시스템(모듈이 기여한 에디터 서브시스템)도 제 용도로 만들고 초기화한다
 * @details 변이: `initializeUnderMemoryTag` 가 태그를 걸지 않으면 초기화가 부른 쪽의 용도로 돈다.
 */
SW_TEST_CASE( SubsystemCollectionTest, DetachedSubsystemInitializesUnderItsMemoryTag )
{
    using DetachedSubsystem = RecordingTestSubsystem<MemoryTag::Asset>;
    SubsystemRecorder                   recorder;
    const unique_ptr<DetachedSubsystem> detached = SubsystemCollection::makeDetached<DetachedSubsystem>( recorder, "Detached", vector<const utf8*>{} );
    SW_EXPECT_TRUE( detached->getSubsystemMemoryTag() == MemoryTag::Asset );
    if constexpr ( kMemoryTagScopesEnabled )
    {
        const MemoryTag callerTag = Memory::getCurrentMemoryTag();
        SW_EXPECT_TRUE( SubsystemCollection::initializeUnderMemoryTag( *detached ) == SubsystemInitResult::Succeeded );
        SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), recorder._listInitializeMemoryTag.size() );
        SW_EXPECT_TRUE( recorder._listInitializeMemoryTag[0] == MemoryTag::Asset );
        SW_EXPECT_TRUE( Memory::getCurrentMemoryTag() == callerTag );
    }
}

/**
 * @brief [SubsystemTimingReportTest] 켠 목록만 초기화 시간을 이름과 함께 남기고 종료 단계마다 한 줄을 적는다. 켜지 않은 목록은 비어 있고 조용하다
 * @details 변이: 줄을 끝에 모아 한 번 적거나 멈춤 패스를 빼면 줄 수와 순서가 달라진다.
 */
SW_TEST_CASE( SubsystemTimingReportTest, EnabledCollectionRecordsInitTimeAndLogsEachShutdownStep )
{
    AsyncLogBackend                       logger;
    unique_ptr<test::FormattedLogCapture> output   = make_unique<test::FormattedLogCapture>();
    test::FormattedLogCapture* const      pCapture = output.get();
    SW_REQUIRE_TRUE( AsyncLogBackendTestAccess::addOutput( logger, std::move( output ) ) );
    logger.initialize();
    {
        const test::ScopedGlobalLogBackend globalBackendSwap{ logger };

        SubsystemRecorder   recorder;
        SubsystemCollection collection;
        collection.add( sw::make_unique<RecordingSubsystem>( recorder, "Second", vector<const utf8*>{ "First" } ) );
        collection.add( sw::make_unique<RecordingSubsystem>( recorder, "First", vector<const utf8*>{} ) );
        SubsystemTimingReport::enableTiming( collection, "Timed" );
        SW_REQUIRE_TRUE( collection.initializeAll( kTestClient ) );
        const vector<SubsystemCollection::SubsystemTiming>& listInitTiming = collection.getInitTimings();
        SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), listInitTiming.size() );
        SW_EXPECT_EQUAL( string( "First" ), string( listInitTiming[0]._pName ) ); // 초기화한 순서
        SW_EXPECT_EQUAL( string( "Second" ), string( listInitTiming[1]._pName ) );
        SW_EXPECT_TRUE( listInitTiming[0]._micros >= 0 && listInitTiming[1]._micros >= 0 );
        collection.shutdownAll();

        SubsystemCollection untimed;
        untimed.add( sw::make_unique<RecordingSubsystem>( recorder, "Untimed", vector<const utf8*>{} ) );
        SW_REQUIRE_TRUE( untimed.initializeAll( kTestClient ) );
        SW_EXPECT_TRUE( untimed.getInitTimings().empty() );
        untimed.shutdownAll();
    }
    logger.shutdown();

    vector<string> listStepLine;
    for ( const string& line : pCapture->_listFormatted )
    {
        if ( StringUtil::contains( line, "Shutdown.PhaseEnded" ) )
            listStepLine.push_back( line );
    }
    const utf8* const arrExpected[] = { "Timed 종료 단계 끝: Second stop", "Timed 종료 단계 끝: First stop", "Timed 종료 단계 끝: Second", "Timed 종료 단계 끝: First" };
    SW_REQUIRE_EQUAL( SW_COUNT_OF( arrExpected ), listStepLine.size() );
    for ( size_t index = 0; index < SW_COUNT_OF( arrExpected ); ++index )
    {
        SW_EXPECT_TRUE_MSG( StringUtil::contains( listStepLine[index], arrExpected[index] ), listStepLine[index].c_str() );
    }
}

/** @brief [SubsystemTimingReportTest] 요약 글은 오래 걸린 순 `이름=ms` 이고 1 ms 미만은 뺀다 */
SW_TEST_CASE( SubsystemTimingReportTest, DescribeSortsByCostAndDropsSubMillisecond )
{
    const vector<SubsystemCollection::SubsystemTiming> listTiming = {
        {"Fast",  3000},
        {"Tiny",   999},
        {"Slow", 12500}
    };
    SW_EXPECT_EQUAL( string( "Slow=12, Fast=3" ), SubsystemTimingReport::describe( listTiming ) );
    SW_EXPECT_TRUE( SubsystemTimingReport::describe( {} ).empty() );
}

/**
 * @brief [DelegateGameInstanceSubsystemTest] 게임 인스턴스 경계마다 비우기 함수가 그 경계로 한 번 불리고, 남은 상태의 이름은 찾기 함수의 답이다. 둘 다 비워 둘 수 있다
 */
SW_TEST_CASE( DelegateGameInstanceSubsystemTest, BoundaryReachesTheOwnerFunctions )
{
    static constexpr const utf8*  kArrDependency[] = { "Owner" };
    vector<GameInstanceBoundary>  listBoundary;
    const utf8*                   pRemainingName = "leftover";
    DelegateGameInstanceSubsystem subsystem(
        "OwnerInstanceState", kArrDependency, kTestClient,
        SW_DELEGATE_LAMBDA( DelegateGameInstanceSubsystem::ResetDelegate, [&listBoundary, &pRemainingName]( GameInstanceBoundary boundary )
    {
        listBoundary.push_back( boundary );
        pRemainingName = nullptr;
    } ),
        SW_DELEGATE_LAMBDA( DelegateGameInstanceSubsystem::FindDelegate, [&pRemainingName]()
    { return pRemainingName; } ) );
    SW_EXPECT_EQUAL( string( "OwnerInstanceState" ), string( subsystem.getSubsystemName() ) );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), subsystem.getSubsystemDependencies().size() );
    SW_EXPECT_EQUAL( string( "Owner" ), string( subsystem.getSubsystemDependencies()[0] ) );
    SW_EXPECT_TRUE( subsystem.getSubsystemHost() == kTestClient );

    SW_REQUIRE_TRUE( subsystem.findGameInstanceStateName() != nullptr ); // 비우기 전에는 남은 상태를 이름으로 알린다
    SW_EXPECT_EQUAL( string( "leftover" ), string( subsystem.findGameInstanceStateName() ) );
    subsystem.resetGameInstanceState( GameInstanceBoundary::Ended );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), listBoundary.size() );
    SW_EXPECT_TRUE( listBoundary[0] == GameInstanceBoundary::Ended );
    SW_EXPECT_TRUE( subsystem.findGameInstanceStateName() == nullptr );
    subsystem.resetGameInstanceState( GameInstanceBoundary::Starting );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 2 ), listBoundary.size() );
    SW_EXPECT_TRUE( listBoundary[1] == GameInstanceBoundary::Starting );

    DelegateGameInstanceSubsystem unbound( "Unbound", {}, SubsystemHostMask::All, {}, {} );
    unbound.resetGameInstanceState( GameInstanceBoundary::Ended );
    SW_EXPECT_TRUE( unbound.findGameInstanceStateName() == nullptr );
}

SW_TEST_FILE_END()
