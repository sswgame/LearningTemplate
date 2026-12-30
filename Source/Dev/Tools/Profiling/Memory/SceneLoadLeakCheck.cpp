#include "pch.h"

#include "Dev/Tools/Profiling/Memory/SceneLoadLeakCheck.h"

#include "Core/Diagnostics/MemoryProfiler.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/DevToolsHostSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/RHI/RHIConstants.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw
{
    namespace
    {
        constexpr const utf8* kEmptySceneName = "LeakProbeEmpty";
        /**
         * @brief 빈 씬으로 바꾼 뒤 재기 전에 기다리는 프레임 수입니다 — 옛 씬의 마지막 패킷이 렌더 큐를 지나고(쌓이는 패킷 수 = 링 칸 수 − 1)
         *        GPU 가 그 프레임을 끝내 펜스 해제가 도는 수다(앞서가기 상한 = 프레임 인 플라이트 수).
         */
        constexpr uint32 kSceneLoadLeakCheckStabilityFrames = ( constant::render::kRenderFrameQueueDepth - 1u ) + constant::render::kMaxFrameCountInFlight;

        DevCommandResult runSceneLeakCurve( const vector<string>& listArgument )
        {
            constexpr int32 kDefaultMeasuredRounds = 8;
            int32           measuredRounds         = kDefaultMeasuredRounds;
            const bool      bInvalidArguments      = listArgument.size() == 2 && DevCommandRegistrySubsystem::readIntArgument( listArgument[1], 1, MathUtil::kMaxInt32, measuredRounds ) == false;
            if ( bInvalidArguments )
                return DevCommandFailure::invalidArguments();
            const expected<string, DevCommandFailure> scenePath = DevCommandRegistrySubsystem::readAssetArgument( listArgument[0] );
            if ( scenePath.has_value() == false )
                return DevCommandFailure::make( scenePath.error() );
            DevToolsHostSubsystem& host = ISubsystemLocator::getSubsystemFrom<DevToolsHostSubsystem>( engine::EngineScopeUtil::getEngineSubsystems() );
            if ( host.getSceneLoadLeakCheck().start( *scenePath, static_cast<uint32>( measuredRounds ) ) == false )
                return DevCommandFailure::make( "could not start (see the log)" );
            return DevCommandReply::ok( "scene leak probe started - the verdict goes to the log when the rounds finish" );
        }
    } // namespace

    SceneLoadLeakCheck::SceneLoadLeakCheck()
        : _scenePath{}
        , _phase{ Phase::Idle }
        , _totalRounds{ 0 }
        , _round{ 0 }
        , _stabilityFrames{ 0 }
        , _controlBytes{ 0 }
        , _controlBlocks{ 0 }
        , _sumBytes{ 0 }
        , _sumBlocks{ 0 }
        , _loadFuture{}
        , _listPoint{}
        , _result{}
    {
    }

    bool SceneLoadLeakCheck::start( string_view scenePath, uint32 measuredRounds )
    {
        MemoryProfiler* pProfiler = engine::EngineScopeUtil::findSubsystem<MemoryProfiler>();
        if ( pProfiler == nullptr )
        {
            SW_LOG_ERROR_ID( "SceneLoadLeakCheck.SceneLeakCheckNeeds", "Scene leak probe needs the memory profiler (it is not running)" );
            return false;
        }
        if ( isRunning() )
        {
            SW_LOG_ERROR_ID( "SceneLoadLeakCheck.SceneLeakCheckAlready", "Scene leak probe is already running" );
            return false;
        }
        if ( scenePath.empty() || measuredRounds == 0 )
        {
            SW_LOG_ERROR_ID( "SceneLoadLeakCheck.SceneLeakCheckNeeds2", "Scene leak probe needs a scene path and at least one measured round" );
            return false;
        }
        // 기준선 창이 열려 있으면 닫는다(창은 하나다). 끝나면 `finish` 가 `TagTotals` 창을 다시 연다.
        if ( pProfiler->getLeakSpan().isOpen() )
        {
            const LeakSpanReport startup = pProfiler->getLeakSpan().close();
            SW_LOG_INFO_ID( "SceneLoadLeakCheck.SceneLeakCheckClosed", "Scene leak probe closed the startup leak window: %# B in %# blocks", startup._totalBytes, startup._totalBlockCount );
        }
        _scenePath     = string{ scenePath };
        _totalRounds   = LeakCurveCriteria::kDefaultWarmupRounds + measuredRounds;
        _round         = 0;
        _controlBytes  = 0;
        _controlBlocks = 0;
        _sumBytes      = 0;
        _sumBlocks     = 0;
        _loadFuture    = {};
        _listPoint.clear();
        _result = LeakCurveResult{};
        SW_LOG_INFO_ID( "SceneLoadLeakCheck.SceneLeakCheckControl", "Scene leak probe: '%#', 1 control round + %# warmup + %# measured rounds", _scenePath, LeakCurveCriteria::kDefaultWarmupRounds, measuredRounds );
        _phase           = Phase::Stabilizing; // `update` 의 첫 호출이 대조 회차를 연다
        _stabilityFrames = kSceneLoadLeakCheckStabilityFrames;
        return true;
    }

    void SceneLoadLeakCheck::update( SceneSubsystem& manager )
    {
        switch ( _phase )
        {
            case Phase::Idle:
            {
                break;
            }
            case Phase::Loading:
            {
                // 요청한 로드가 끝나고 활성 씬으로 바뀐 뒤에 빈 씬으로 교체한다(로드한 씬이 언로드된다).
                if ( _loadFuture.isReady() == false || manager.isTransitioning() )
                    break;
                const bool bLoaded = _loadFuture.get().isValid();
                _loadFuture        = {}; // 쥔 채 창을 닫으면 답의 상태 블록 하나가 회차마다 남아 새지 않아도 기울기가 허용치(1 블록)에 닿는다
                if ( bLoaded == false )
                {
                    SW_LOG_ERROR_ID( "SceneLoadLeakCheck.SceneLeakCheckLoading", "Scene leak probe: loading '%#' failed in round %# - stopping", _scenePath, _round );
                    finish();
                    break;
                }
                manager.createEmptyActiveScene( kEmptySceneName );
                _stabilityFrames = 0;
                _phase           = Phase::Stabilizing;
                break;
            }
            case Phase::Stabilizing:
            {
                if ( ++_stabilityFrames < kSceneLoadLeakCheckStabilityFrames )
                    break;
                // 처음 호출(`start` 직후)은 아직 열린 창이 없어 회차를 연다. 그 뒤에는 열린 창을 닫는다.
                MemoryProfiler* pProfiler = engine::EngineScopeUtil::findSubsystem<MemoryProfiler>();
                if ( pProfiler == nullptr )
                {
                    _phase = Phase::Idle;
                    break;
                }
                if ( pProfiler->getLeakSpan().isOpen() )
                    endRound();
                else
                    beginRound( manager );
                break;
            }
        }
    }

    void SceneLoadLeakCheck::beginRound( SceneSubsystem& manager )
    {
        MemoryProfiler* pProfiler = engine::EngineScopeUtil::findSubsystem<MemoryProfiler>();
        pProfiler->getLeakSpan().open( LeakSpanDetail::TagTotals );
        _stabilityFrames = 0;
        if ( _round == 0 )
        {
            // 대조 회차: 로드 없이 빈 씬만 만든다. 이 양이 로드 회차마다 들어 있는 빈 씬 몫이다.
            manager.createEmptyActiveScene( kEmptySceneName );
            _phase = Phase::Stabilizing;
            return;
        }
        _loadFuture = manager.loadSceneAsync( _scenePath, SceneLoadType::Tool );
        if ( _loadFuture.isValid() == false )
        {
            SW_LOG_ERROR_ID( "SceneLoadLeakCheck.SceneLeakCheckCould", "Scene leak probe: could not request loading '%#' - stopping", _scenePath );
            finish();
            return;
        }
        _phase = Phase::Loading;
    }

    void SceneLoadLeakCheck::endRound()
    {
        // 다음 회차를 여는 일은 `update` 가 다음 프레임에 한다(창이 닫힌 뒤 한 프레임을 두어 닫는 일의 할당이 다음 창에 섞이지 않게 한다).
        MemoryProfiler*      pProfiler = engine::EngineScopeUtil::findSubsystem<MemoryProfiler>();
        const LeakSpanReport report    = pProfiler->getLeakSpan().close();
        if ( report._bValid == false )
        {
            SW_LOG_ERROR_ID( "SceneLoadLeakCheck.SceneLeakCheckLeak", "Scene leak probe: the leak window was closed by someone else - stopping" );
            _phase = Phase::Idle;
            return;
        }
        if ( _round == 0 )
        {
            _controlBytes  = report._totalBytes;
            _controlBlocks = report._totalBlockCount;
            SW_LOG_INFO_ID( "SceneLoadLeakCheck.SceneLeakCheckControl2", "Scene leak probe control round (empty scene only): %# B in %# blocks", _controlBytes, _controlBlocks );
        }
        else
        {
            _sumBytes += report._totalBytes > _controlBytes ? report._totalBytes - _controlBytes : 0;
            _sumBlocks += report._totalBlockCount > _controlBlocks ? report._totalBlockCount - _controlBlocks : 0;
            _listPoint.push_back( LeakCurvePoint{ _sumBytes, _sumBlocks } );
            SW_LOG_INFO_ID( "SceneLoadLeakCheck.SceneLeakCheckRound", "Scene leak probe round %#: left %# B in %# blocks (cumulative %# B, %# blocks)", _round, report._totalBytes, report._totalBlockCount, _sumBytes, _sumBlocks );
        }
        if ( _round >= _totalRounds )
        {
            finish();
            return;
        }
        ++_round;
        _stabilityFrames = kSceneLoadLeakCheckStabilityFrames; // 다음 프레임에 `update` 가 회차를 연다(열린 창이 없으니 `beginRound` 로 간다)
        _phase           = Phase::Stabilizing;
    }

    void SceneLoadLeakCheck::finish()
    {
        MemoryProfiler* pProfiler = engine::EngineScopeUtil::findSubsystem<MemoryProfiler>();
        if ( pProfiler != nullptr )
        {
            if ( pProfiler->getLeakSpan().isOpen() )
            {
                const LeakSpanReport partial = pProfiler->getLeakSpan().close(); // 중간에 멈췄다 — 열린 회차의 창을 닫고 버린다
                SW_LOG_INFO_ID( "SceneLoadLeakCheck.SceneLeakCheckDropped", "Scene leak probe dropped an open round window: %# B in %# blocks", partial._totalBytes, partial._totalBlockCount );
            }
            pProfiler->getLeakSpan().open( LeakSpanDetail::TagTotals ); // 종료 보고가 창을 기대한다
        }
        _result = LeakCurveCriteria{}.evaluate( _listPoint );
        if ( _result._bValid == false )
        {
            SW_LOG_ERROR_ID( "SceneLoadLeakCheck.SceneLeakCheckToo", "Scene leak probe: too few rounds finished for a verdict (%# points)", _listPoint.size() );
        }
        else if ( _result._bFlat )
        {
            SW_LOG_INFO_ID( "SceneLoadLeakCheck.SceneLeakCheckFLAT", "Scene leak probe: FLAT - slope %# B/round, %# blocks/round over %# rounds", static_cast<int64>( _result._slopeBytesPerRound ),
                            static_cast<int64>( _result._slopeBlocksPerRound ), _result._sampleCount );
        }
        else
        {
            SW_LOG_ERROR_ID( "SceneLoadLeakCheck.SceneLeakCheckLEAK", "Scene leak probe: LEAK - slope %# B/round, %# blocks/round over %# rounds ('%#' keeps memory after every load)", static_cast<int64>( _result._slopeBytesPerRound ),
                             static_cast<int64>( _result._slopeBlocksPerRound ), _result._sampleCount, _scenePath );
        }
        _phase = Phase::Idle;
    }

    SW_DEV_COMMAND( SceneLeakCurve, "scene.leakcurve", "scene.leakcurve <scene> [measuredRounds]",
                    "Load a scene again and again (1 warmup + N measured, default 8) and judge whether leftover memory grows (leak detection L3)",
                    &runSceneLeakCurve );
} // namespace sw
