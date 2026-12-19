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
#include "Engine/Graphics/Shader/Compile/RHIShaderRequest.h"
#include "Engine/Graphics/Shader/Compile/ShaderCacheSubsystem.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"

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

            /**
             * @brief @p listJob 이 컴파일할 스테이지를 작업 풀에서 나눠 셰이더 캐시에 올립니다(결과는 캐시에 남는다).
             * @details 요청 때 낸 셰이더 로드(`MaterialPSOVariantManager::requestShaders`)는 낮은 우선순위 태스크라 아직 줄에 있을 수 있다. 그러면 뒤의 직렬 생성이
             *          렌더 스레드의 디스크 금지 범위 때문에 셰이더 로드 스레드 하나에 맡겨 그 스레드가 줄의 로드를 하나씩 집어 돌린다. 프레임이 이 자리를 기다리므로
             *          풀 워커가 먼저 집어 나란히 돌린다(같은 캐시 키라 같은 바이트코드). 본문은 제 서술만 읽고, 공유 쓰기는 셰이더 캐시 안의 잠금이다.
             */
            static void compileStages( const vector<MaterialPSOBuilder::Job>& listJob, const RHIBackend backend )
            {
                if ( engine::isEveryEngineSubsystemBound() == false )
                    return;
                SW_PROFILE_SCOPE( "RT.PSO.compileStages" );
                vector<ShaderCompileDesc> listShader;
                for ( const MaterialPSOBuilder::Job& job : listJob )
                {
                    RHIShaderRequest::appendGraphicsStages( backend, job._desc, listShader );
                }
                ShaderCacheSubsystem& shaderCache = engine::getSubsystem<ShaderCacheSubsystem>();
                engine::parallelFor( span<ShaderCompileDesc>( listShader ), ParallelSchedule::byCost(), [&shaderCache]( uint32, ShaderCompileDesc& shader )
                { (void)shaderCache.getOrCompile( shader ); } ); // 실패는 뒤의 PSO 생성이 경로와 함께 알린다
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
                MaterialPSOBuilderInternal::compileStages( _listCallerJob, pDevice->getBackendType() );
                SW_PROFILE_SCOPE( "RT.PSO.createVariant" );
                for ( Job& job : _listCallerJob )
                {
                    listBuilt.push_back( MaterialPSOBuilderInternal::build( std::move( job ), *pDevice ) );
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
        }
        const uint32 builtCount = static_cast<uint32>( listBuilt.size() );
        if ( builtCount > 0 )
        {
            // 레이아웃은 결과마다 독립이다: 본문은 제 결과의 서술을 읽고 제 결과의 `_pLayout` 만 쓴다(공유 쓰기는 캐시 안의 잠금). 프레임이 이미 이 자리를 기다리므로
            // 풀 워커를 수 ms 막아도 잃는 것이 없다. PSO 생성은 위에서 꺼낸 차례로 했다 — 핸들 칸 번호가 만드는 차례를 따르기 때문이다.
            SW_PROFILE_SCOPE( "RT.PSO.layouts" );
            const RHIBackend backend = pDevice->getBackendType();
            engine::parallelFor( span<Result>( listBuilt ), ParallelSchedule::byCost(), [this, backend]( uint32, Result& result )
            { resolveLayout( result, backend ); } );
            pushResults( listBuilt );
        }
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
