#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Resource/MaterialPSOBuilder.h"

#include "Core/Base/AsyncLoadState.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Hash/Hash.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Task/TaskHandle.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingLayoutCache.h"

namespace sw
{
    uint64 MaterialPSOKey::computeHash() const noexcept
    {
        const uint64 axes = ( static_cast<uint64>( _viewMode ) << 16 ) | ( static_cast<uint64>( _vertexFormat ) << 8 ) | _bReverseCulling;
        return Hash::compute<HashAlgorithm::Local>( _passPSO.getPacked(), _permutationHash, axes );
    }

    MaterialPSOBuilder::MaterialPSOBuilder( ShaderBindingLayoutCache& layoutCache )
        : _layoutCache{ layoutCache }
        , _mutex{}
        , _jobs{}
        , _preparedJobs{}
        , _listResult{}
        , _worker{}
    {
    }

    MaterialPSOBuilder::~MaterialPSOBuilder()
    {
        shutdown( nullptr );
    }

    void MaterialPSOBuilder::submit( IRHIDevice* pDevice, Job&& job, const Priority priority, const TaskExecutionThread placement )
    {
        const bool bCreateOnCaller = placement == TaskExecutionThread::CallingThread;
        {
            scoped_lock<mutex> lock{ _mutex };
            _pDevice             = pDevice;
            job._generation      = _generation;
            job._bUrgent         = priority != Priority::Low;
            job._bCreateOnCaller = bCreateOnCaller;
            const bool bUrgent   = job._bUrgent;
            _jobs.push( std::move( job ), bUrgent );
        }
        // 결정적 실행은 `createOnCaller` 가 앞단까지 끝낸다 — 빌더 스레드가 먼저 꺼내면 만드는 차례(핸들 칸 번호)가 스레드 순서에 달린다.
        if ( bCreateOnCaller && DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame() )
            return;
        if ( _worker.isRunning() == false )
            _worker.start( EngineThreadAccess::getKey(), "MaterialPSOBuilder", SW_DELEGATE_METHOD( DedicatedWorker<uint8>::ProcessDelegate, &MaterialPSOBuilder::createOneOnWorker, this ) );
        // 작업 하나에 신호 하나다. 그 사이 줄이 비었으면(`discardPending`) 신호는 할 일 없이 끝난다.
        uint8                       signal{ 0 };
        [[maybe_unused]] const bool bAccepted = _worker.submit( signal );
        SW_ASSERT( bAccepted ); // 방금 띄웠거나 돌고 있다 — `shutdown` 과 같은 스레드(렌더 스레드)가 부른다
    }

    void MaterialPSOBuilder::createOneOnWorker( [[maybe_unused]] uint8& signal, const bool bStopping )
    {
        if ( bStopping )
            return;
        PreparedJob prepared;
        IRHIDevice* pDevice{ nullptr };
        {
            scoped_lock<mutex> lock{ _mutex };
            if ( _jobs.tryPop( prepared._job ) == false )
                return;
            pDevice = _pDevice;
            ++_inFlight;
        }
        prepared._prepared.prepare( *pDevice, prepared._job._desc, _layoutCache );
        if ( prepared._job._bCreateOnCaller )
        {
            pushPrepared( std::move( prepared ) );
            return;
        }
        SW_PROFILE_SCOPE( "Job.PSO.create" ); // 빌더 스레드의 시간이다 — 렌더 스레드 프레임에 들지 않는다
        createPrepared( prepared, *pDevice );
    }

    void MaterialPSOBuilder::prepareAllOnCaller()
    {
        vector<PreparedJob> listPrepared;
        IRHIDevice*         pDevice{ nullptr };
        {
            scoped_lock<mutex> lock{ _mutex };
            if ( _jobs.size() == 0 )
                return;
            pDevice = _pDevice;
            listPrepared.resize( _jobs.size() );
            for ( PreparedJob& prepared : listPrepared )
            {
                (void)_jobs.tryPop( prepared._job ); // 줄의 수만큼 잡았다
            }
            _inFlight += static_cast<uint32>( listPrepared.size() );
        }
        {
            // 본문은 제 작업의 서술을 읽고 제 칸만 쓴다(공유 쓰기는 셰이더 · 레이아웃 캐시 안의 잠금).
            SW_PROFILE_SCOPE( "RT.PSO.compileStages" );
            const IRHIDevice&         device  = *pDevice;
            ShaderBindingLayoutCache& layouts = _layoutCache;
            EngineThreadAccess::parallelFor( span<PreparedJob>( listPrepared ), ParallelSchedule::byCost(), [&device, &layouts]( uint32, PreparedJob& prepared )
            { prepared._prepared.prepare( device, prepared._job._desc, layouts ); } );
        }
        for ( PreparedJob& prepared : listPrepared )
        {
            pushPrepared( std::move( prepared ) );
        }
    }

    void MaterialPSOBuilder::pushPrepared( PreparedJob&& prepared )
    {
        scoped_lock<mutex> lock{ _mutex };
        SW_ASSERT( _inFlight > 0 );
        --_inFlight;
        if ( prepared._job._generation != _generation )
            return; // 앞단을 짓는 사이 핫 리로드가 무효로 했다 — 옛 바이트코드로 PSO 를 만들지 않는다
        const bool bUrgent = prepared._job._bUrgent;
        _preparedJobs.push( std::move( prepared ), bUrgent );
    }

    bool MaterialPSOBuilder::tryPopPrepared( PreparedJob& outPrepared, IRHIDevice*& pOutDevice )
    {
        scoped_lock<mutex> lock{ _mutex };
        if ( _preparedJobs.tryPop( outPrepared ) == false )
            return false;
        pOutDevice = _pDevice;
        ++_inFlight;
        return true;
    }

    void MaterialPSOBuilder::createPrepared( PreparedJob& prepared, IRHIDevice& device )
    {
        // 앞단이 실패했으면 빈 PSO(실패 결과)다 — 이유는 앞단이 남겼다. 레이아웃은 앞단이 구한 것이다(생성이 져도 싣는다).
        Job&   job = prepared._job;
        Result result{ job._key, RHIPipelineStateDesc{}, prepared._prepared.create( device ), prepared._prepared._pLayout, job._globalDescHash, job._generation };
        result._desc = std::move( job._desc );
        scoped_lock<mutex> lock{ _mutex };
        SW_ASSERT( _inFlight > 0 );
        --_inFlight;
        _listResult.push_back( std::move( result ) );
    }

    void MaterialPSOBuilder::discardPending()
    {
        scoped_lock<mutex> lock{ _mutex };
        _jobs.clear();
        _preparedJobs.clear();
        ++_generation;
    }

    void MaterialPSOBuilder::takeResults( vector<Result>& outListResult )
    {
        scoped_lock<mutex> lock{ _mutex };
        outListResult.clear();
        outListResult.swap( _listResult );
        for ( Result& result : outListResult )
        {
            result._bDiscarded = result._generation != _generation;
        }
    }

    uint32 MaterialPSOBuilder::createOnCaller( FrameTimeBudget& budget )
    {
        budget.start();
        if ( DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame() )
            prepareAllOnCaller();
        uint32 builtCount{ 0 };
        {
            SW_PROFILE_SCOPE( "RT.PSO.createVariant" );
            PreparedJob prepared;
            IRHIDevice* pDevice{ nullptr };
            while ( tryPopPrepared( prepared, pDevice ) )
            {
                createPrepared( prepared, *pDevice );
                ++builtCount;
                if ( budget.isExhausted() )
                    break; // 앞단이 선 작업이 있으면 예산이 찬 채로 불려도 하나는 만든다
            }
        }
        budget.stop();
        return builtCount;
    }

    uint32 MaterialPSOBuilder::getPendingCount() const
    {
        scoped_lock<mutex> lock{ _mutex };
        return static_cast<uint32>( _jobs.size() + _preparedJobs.size() ) + _inFlight;
    }

    void MaterialPSOBuilder::shutdown( IRHIDevice* pDevice )
    {
        // 남은 신호는 멈춤으로 처리되어 만들지 않고, 만드는 중인 작업은 끝까지 간다(디바이스가 아직 살아 있다).
        _worker.stop();
        vector<Result> listResult;
        {
            scoped_lock<mutex> lock{ _mutex };
            _jobs.clear();
            _preparedJobs.clear(); // 만들기 전이라 놓을 PSO 가 없다
            listResult.swap( _listResult );
            _pDevice = nullptr;
        }
        for ( Result& result : listResult )
        {
            result._pso.release( pDevice );
        }
    }
} // namespace sw
