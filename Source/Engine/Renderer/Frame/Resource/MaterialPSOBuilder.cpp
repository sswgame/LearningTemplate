#include "pch.h"

#include "Engine/Renderer/Frame/Resource/MaterialPSOBuilder.h"

#include "Core/Base/AsyncLoadState.h"
#include "Core/Concurrency/ScopedLock.h"
#include "Core/Hash/Hash.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Task/TaskHandle.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/FrameTimeBudget.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingLayoutCache.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Renderer/Frame/Resource/PreparedGraphicsPSO.h"

namespace sw
{
    namespace
    {
        struct MaterialPSOBuilderInternal
        {
            /** @brief @p job 의 PSO 를 만들어 결과로 돌려줍니다(레이아웃은 아직 없다). 실패도 결과다 — 가져간 쪽이 실패 항목으로 적는다. */
            static MaterialPSOBuilder::Result build( MaterialPSOBuilder::Job&& job, IRHIDevice& device )
            {
                RHIPipelineState pso;
                (void)pso.createGraphics( device, job._desc );
                return MaterialPSOBuilder::Result{ job._key, std::move( job._desc ), std::move( pso ), nullptr, job._generation };
            }

            /** @brief 앞단을 마친 @p job 의 PSO 를 만들어 결과로 돌려줍니다. 앞단이 실패했으면 빈 PSO(실패 결과)다 — 이유는 앞단이 남겼다. */
            static MaterialPSOBuilder::Result buildPrepared( MaterialPSOBuilder::Job&& job, const PreparedGraphicsPSO& prepared, IRHIDevice& device )
            {
                RHIPipelineState                 pso     = prepared.create( device, job._desc );
                const ShaderBindingLayout* const pLayout = prepared.findLayout( pso );
                return MaterialPSOBuilder::Result{ job._key, std::move( job._desc ), std::move( pso ), pLayout, job._generation };
            }
        };
    } // namespace

    uint64 MaterialPSOKey::computeHash() const noexcept
    {
        const uint64 axes = ( static_cast<uint64>( _viewMode ) << 16 ) | ( static_cast<uint64>( _vertexFormat ) << 8 ) | _bReverseCulling;
        return Hash::compute<HashAlgorithm::Local>( _passPSO.getPacked(), _permutationHash, axes );
    }

    MaterialPSOBuilder::MaterialPSOBuilder( ShaderBindingLayoutCache& layoutCache )
        : _layoutCache{ layoutCache }
        , _listCallerJob{}
        , _listCallerResult{}
        , _mutex{}
        , _listUrgent{}
        , _listLow{}
        , _listResult{}
        , _worker{}
    {
    }

    MaterialPSOBuilder::~MaterialPSOBuilder()
    {
        shutdown( nullptr );
    }

    void MaterialPSOBuilder::submit( IRHIDevice* pDevice, Job&& job, const Priority priority, const ExecutionPlacement placement )
    {
        {
            ScopedLock<mutex> lock{ _mutex };
            _pDevice        = pDevice;
            job._generation = _generation;
            ( priority != Priority::Low ? _listUrgent : _listLow ).push_back( std::move( job ) );
        }
        if ( placement == ExecutionPlacement::CallingThread )
            return;
        if ( _worker.isRunning() == false )
            _worker.start( EngineThreadAccess::getKey(), "MaterialPSOBuilder", SW_DELEGATE_METHOD( DedicatedWorker<uint8>::ProcessDelegate, &MaterialPSOBuilder::buildOneOnWorker, this ) );
        // 작업 하나에 신호 하나다. 그 사이 `buildOnCaller` 가 먼저 꺼내 갔으면 신호는 할 일 없이 끝난다.
        uint8                       signal{ 0 };
        [[maybe_unused]] const bool bAccepted = _worker.submit( signal );
        SW_ASSERT( bAccepted ); // 방금 띄웠거나 돌고 있다 — `shutdown` 과 같은 스레드(렌더 스레드)가 부른다
    }

    bool MaterialPSOBuilder::popJob( Job& outJob, IRHIDevice*& outDevice )
    {
        ScopedLock<mutex> lock{ _mutex };
        vector<Job>&      list = _listUrgent.empty() ? _listLow : _listUrgent;
        if ( list.empty() || _pDevice == nullptr )
            return false;
        outJob    = std::move( list.front() );
        outDevice = _pDevice;
        list.erase( list.begin() );
        ++_inFlight;
        return true;
    }

    bool MaterialPSOBuilder::popAllJobs( vector<Job>& outListJob, IRHIDevice*& outDevice )
    {
        ScopedLock<mutex> lock{ _mutex };
        const size_t      count = _listUrgent.size() + _listLow.size();
        if ( count == 0 || _pDevice == nullptr )
            return false;
        outDevice = _pDevice;
        for ( vector<Job>* pList : { &_listUrgent, &_listLow } )
        {
            for ( Job& job : *pList )
            {
                outListJob.push_back( std::move( job ) );
            }
            pList->clear();
        }
        _inFlight += static_cast<uint32>( count );
        return true;
    }

    void MaterialPSOBuilder::resolveLayout( Result& result, const RHIBackend backend ) const
    {
        if ( result._pso.isValid() )
            result._pLayout = &_layoutCache.getOrCreate( result._desc, backend );
    }

    void MaterialPSOBuilder::pushResults( vector<Result>& listResult )
    {
        ScopedLock<mutex> lock{ _mutex };
        for ( Result& result : listResult )
        {
            _listResult.push_back( std::move( result ) );
        }
        SW_ASSERT( listResult.size() <= _inFlight );
        _inFlight -= static_cast<uint32>( listResult.size() );
        listResult.clear();
    }

    void MaterialPSOBuilder::buildOneOnWorker( [[maybe_unused]] uint8& signal, const bool bStopping )
    {
        if ( bStopping )
            return;
        Job         job;
        IRHIDevice* pDevice{ nullptr };
        if ( popJob( job, pDevice ) == false )
            return;
        vector<Result> listResult;
        listResult.push_back( MaterialPSOBuilderInternal::build( std::move( job ), *pDevice ) );
        resolveLayout( listResult.front(), pDevice->getBackendType() );
        pushResults( listResult );
    }

    void MaterialPSOBuilder::discardPending()
    {
        ScopedLock<mutex> lock{ _mutex };
        _listUrgent.clear();
        _listLow.clear();
        ++_generation;
    }

    void MaterialPSOBuilder::takeResults( vector<Result>& outListResult )
    {
        ScopedLock<mutex> lock{ _mutex };
        outListResult.clear();
        outListResult.swap( _listResult );
        for ( Result& result : outListResult )
        {
            result._bDiscarded = result._generation != _generation;
        }
    }

    uint32 MaterialPSOBuilder::buildOnCaller( FrameTimeBudget& budget )
    {
        budget.start();
        IRHIDevice*     pDevice{ nullptr };
        vector<Result>& listBuilt = _listCallerResult;
        if ( budget.isUnlimited() )
        {
            // 줄을 한 번에 꺼낸다 — 하나씩 꺼내면 앞에서 지울 때마다 뒤 작업을 당겨 드레인이 작업 수의 제곱이 된다.
            if ( popAllJobs( _listCallerJob, pDevice ) )
            {
                // 앞단(컴파일 · 정점 리플렉션 · 레이아웃)은 작업마다 독립이라 작업 풀이 나눈다 — 렌더 스레드에서 하면 그 하나하나가 디스크 금지 범위라 셰이더 로드 스레드를
                // 기다린다. 본문은 제 작업의 서술을 읽고 제 칸만 쓴다(공유 쓰기는 셰이더 · 레이아웃 캐시 안의 잠금). PSO 생성은 아래에서 꺼낸 차례로 한다 — 핸들 칸 번호가
                // 만드는 차례를 따른다(결정적 실행의 결과가 같아야 한다).
                vector<PreparedGraphicsPSO> listPrepared( _listCallerJob.size() );
                {
                    SW_PROFILE_SCOPE( "RT.PSO.compileStages" );
                    const Job* const          pJob    = _listCallerJob.data();
                    const IRHIDevice&         device  = *pDevice;
                    ShaderBindingLayoutCache& layouts = _layoutCache;
                    engine::parallelFor( span<PreparedGraphicsPSO>( listPrepared ), ParallelSchedule::byCost(), [pJob, &device, &layouts]( uint32 index, PreparedGraphicsPSO& prepared )
                    { prepared.prepare( device, pJob[index]._desc, layouts ); } );
                }
                SW_PROFILE_SCOPE( "RT.PSO.createVariant" );
                for ( size_t jobIndex = 0; jobIndex < _listCallerJob.size(); ++jobIndex )
                {
                    listBuilt.push_back( MaterialPSOBuilderInternal::buildPrepared( std::move( _listCallerJob[jobIndex] ), listPrepared[jobIndex], *pDevice ) );
                }
                _listCallerJob.clear();
            }
        }
        else
        {
            Job job;
            while ( popJob( job, pDevice ) )
            {
                SW_PROFILE_SCOPE( "RT.PSO.createVariant" );
                listBuilt.push_back( MaterialPSOBuilderInternal::build( std::move( job ), *pDevice ) );
                if ( budget.isExhausted() )
                    break;
            }
            if ( listBuilt.empty() == false )
            {
                // 예산 길(GL)은 하나씩 만들어 예산에 닿으면 멈추므로 앞단을 미리 모을 수 없다. 레이아웃만 만든 뒤 작업 풀이 나눈다(본문은 제 결과만 쓴다).
                SW_PROFILE_SCOPE( "RT.PSO.layouts" );
                const RHIBackend backend = pDevice->getBackendType();
                engine::parallelFor( span<Result>( listBuilt ), ParallelSchedule::byCost(), [this, backend]( uint32, Result& result )
                { resolveLayout( result, backend ); } );
            }
        }
        const uint32 builtCount = static_cast<uint32>( listBuilt.size() );
        if ( builtCount > 0 )
            pushResults( listBuilt );
        budget.stop();
        return builtCount;
    }

    uint32 MaterialPSOBuilder::getPendingCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return static_cast<uint32>( _listUrgent.size() + _listLow.size() ) + _inFlight;
    }

    void MaterialPSOBuilder::shutdown( IRHIDevice* pDevice )
    {
        // 남은 신호는 멈춤으로 처리되어 만들지 않고, 만드는 중인 작업은 끝까지 간다(디바이스가 아직 살아 있다).
        _worker.stop();
        vector<Result> listResult;
        {
            ScopedLock<mutex> lock{ _mutex };
            _listUrgent.clear();
            _listLow.clear();
            listResult.swap( _listResult );
            _pDevice = nullptr;
        }
        for ( Result& result : listResult )
        {
            result._pso.release( pDevice );
        }
    }
} // namespace sw
