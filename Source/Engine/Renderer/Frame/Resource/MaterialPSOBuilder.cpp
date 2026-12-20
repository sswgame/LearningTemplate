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

namespace sw
{
    namespace
    {
        struct MaterialPSOBuilderInternal
        {
            /**
             * @brief 예산 길이 한 번에 앞단을 지어 두는 작업 수입니다. 예산에 닿으면 남은 작업의 앞단은 다음 호출이 이어 쓴다.
             * @details 크면 예산을 넘겨 앞단을 짓고, 작으면 작업 풀 병렬이 이득을 못 본다. 작업 풀 워커 수 안팎으로 둔다.
             *          shortcut: 8 개 고정이다. 예산 길(GL)에서 프레임 시간이 앞단에 밀리면 `FrameTimeBudget` 남은 시간으로 창을 줄인다.
             */
            static constexpr size_t kBudgetPrepareWindow = 8;

            /** @brief 앞단을 마친 @p job 의 PSO 를 만들어 결과로 돌려줍니다. 앞단이 실패했으면 빈 PSO(실패 결과)다 — 이유는 앞단이 남겼다. 레이아웃은 앞단이 구한 것이다. @p job 의 서술은 결과로 옮겨 간다. */
            static MaterialPSOBuilder::Result buildPrepared( MaterialPSOBuilder::Job& job, const PreparedGraphicsPSO& prepared, IRHIDevice& device )
            {
                RHIPipelineState                 pso     = prepared.create( device, job._desc );
                const ShaderBindingLayout* const pLayout = prepared.findLayout( pso );
                return MaterialPSOBuilder::Result{ job._key, std::move( job._desc ), std::move( pso ), pLayout, job._generation };
            }

            /** @brief @p job 의 앞단과 PSO 를 이 스레드에서 차례로 만들어 결과로 돌려줍니다(디스크가 허락된 빌더 스레드). 실패도 결과다 — 가져간 쪽이 실패 항목으로 적는다. @p job 의 서술은 결과로 옮겨 간다. */
            static MaterialPSOBuilder::Result build( MaterialPSOBuilder::Job& job, IRHIDevice& device, ShaderBindingLayoutCache& layouts )
            {
                PreparedGraphicsPSO prepared;
                prepared.prepare( device, job._desc, layouts );
                return buildPrepared( job, prepared, device );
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
        , _listCallerPrepared{}
        , _callerCursor{ 0 }
        , _pCallerDevice{ nullptr }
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
            job._bUrgent    = priority != Priority::Low;
            ( job._bUrgent ? _listUrgent : _listLow ).push_back( std::move( job ) );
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

    bool MaterialPSOBuilder::popJobs( vector<Job>& outListJob, IRHIDevice*& outDevice, const size_t maxCount )
    {
        ScopedLock<mutex> lock{ _mutex };
        const size_t      available = _listUrgent.size() + _listLow.size();
        const bool        bNothing  = available == 0 || maxCount == 0;
        if ( bNothing || _pDevice == nullptr )
            return false;
        outDevice         = _pDevice;
        const size_t cap  = maxCount < available ? maxCount : available;
        size_t       left = cap;
        for ( vector<Job>* pList : { &_listUrgent, &_listLow } )
        {
            const size_t take = left < pList->size() ? left : pList->size();
            for ( size_t index = 0; index < take; ++index )
            {
                outListJob.push_back( std::move( ( *pList )[index] ) );
            }
            pList->erase( pList->begin(), pList->begin() + static_cast<std::ptrdiff_t>( take ) );
            left -= take;
        }
        _inFlight += static_cast<uint32>( cap );
        return true;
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
        vector<Job> listJob;
        IRHIDevice* pDevice{ nullptr };
        if ( popJobs( listJob, pDevice, 1 ) == false )
            return;
        vector<Result> listResult;
        listResult.push_back( MaterialPSOBuilderInternal::build( listJob.front(), *pDevice, _layoutCache ) );
        pushResults( listResult );
    }

    void MaterialPSOBuilder::discardPending()
    {
        // 앞단만 지어 두고 예산에 밀린 작업도 옛 세대다(부른 스레드 = 렌더 스레드만 만지는 목록이라 잠금 밖에서 비운다).
        const size_t carried = _listCallerJob.size() - _callerCursor;
        _listCallerJob.clear();
        _listCallerPrepared.clear();
        _callerCursor = 0;
        ScopedLock<mutex> lock{ _mutex };
        _listUrgent.clear();
        _listLow.clear();
        SW_ASSERT( carried <= _inFlight );
        _inFlight -= static_cast<uint32>( carried );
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

    void MaterialPSOBuilder::returnCarriedBehindUrgent()
    {
        bool bCarriedLow = false;
        for ( size_t index = _callerCursor; index < _listCallerJob.size(); ++index )
        {
            bCarriedLow = bCarriedLow || _listCallerJob[index]._bUrgent == false;
        }
        if ( bCarriedLow == false )
            return;
        ScopedLock<mutex> lock{ _mutex };
        if ( _listUrgent.empty() )
            return;
        // 새 급한 작업이 먼저 나가야 한다 — 앞단만 지은 미리 만들기 작업을 각자의 줄 앞으로 돌려보낸다(앞단은 다음 꺼낼 때 다시 짓는다).
        const size_t carried = _listCallerJob.size() - _callerCursor;
        vector<Job>  listUrgent;
        vector<Job>  listLow;
        for ( size_t index = _callerCursor; index < _listCallerJob.size(); ++index )
        {
            Job& job = _listCallerJob[index];
            ( job._bUrgent ? listUrgent : listLow ).push_back( std::move( job ) );
        }
        for ( Job& job : _listUrgent )
        {
            listUrgent.push_back( std::move( job ) );
        }
        for ( Job& job : _listLow )
        {
            listLow.push_back( std::move( job ) );
        }
        _listUrgent.swap( listUrgent );
        _listLow.swap( listLow );
        SW_ASSERT( carried <= _inFlight );
        _inFlight -= static_cast<uint32>( carried );
        _listCallerJob.clear();
        _listCallerPrepared.clear();
        _callerCursor = 0;
    }

    uint32 MaterialPSOBuilder::buildOnCaller( FrameTimeBudget& budget )
    {
        budget.start();
        vector<Result>& listBuilt = _listCallerResult;
        // 줄을 한 번에 여럿 꺼낸다 — 하나씩 꺼내면 앞에서 지울 때마다 뒤 작업을 당겨 드레인이 작업 수의 제곱이 된다. 무제한이면 전부, 예산 길(GL)은 한 창만큼이다.
        // 예산은 앞단 시간도 센다(`start` 가 위에서 시작했다). 들어올 때 이미 찼으면 앞단도 하나만 짓는다.
        const bool bUnlimited = budget.isUnlimited();
        if ( bUnlimited == false )
            returnCarriedBehindUrgent();
        const size_t window  = bUnlimited ? ~size_t{ 0 } : ( budget.isExhausted() ? size_t{ 1 } : MaterialPSOBuilderInternal::kBudgetPrepareWindow );
        const size_t carried = _listCallerJob.size() - _callerCursor; // 앞 호출이 예산에 닿아 앞단만 지어 두고 남긴 작업
        if ( carried < window )
        {
            const size_t firstNew = _listCallerJob.size();
            IRHIDevice*  pDevice{ nullptr };
            if ( popJobs( _listCallerJob, pDevice, window - carried ) )
            {
                _pCallerDevice = pDevice;
                // 앞단(컴파일 · 정점 리플렉션 · 레이아웃)은 작업마다 독립이라 작업 풀이 나눈다 — 렌더 스레드에서 하면 그 하나하나가 디스크 금지 범위라 셰이더 로드 스레드를
                // 기다린다. 본문은 제 작업의 서술을 읽고 제 칸만 쓴다(공유 쓰기는 셰이더 · 레이아웃 캐시 안의 잠금). GL 은 컨텍스트가 이
                // 스레드에 묶여 생성만 여기서 하고, 앞단은 컨텍스트와 무관하다. 앞단 시간도 예산에 든다.
                vector<PreparedGraphicsPSO> listFresh( _listCallerJob.size() - firstNew );
                {
                    SW_PROFILE_SCOPE( "RT.PSO.compileStages" );
                    const Job* const          pJob    = _listCallerJob.data() + firstNew;
                    const IRHIDevice&         device  = *pDevice;
                    ShaderBindingLayoutCache& layouts = _layoutCache;
                    engine::parallelFor( span<PreparedGraphicsPSO>( listFresh ), ParallelSchedule::byCost(), [pJob, &device, &layouts]( uint32 index, PreparedGraphicsPSO& prepared )
                    { prepared.prepare( device, pJob[index]._desc, layouts ); } );
                }
                for ( PreparedGraphicsPSO& fresh : listFresh )
                {
                    _listCallerPrepared.push_back( std::move( fresh ) );
                }
            }
        }
        {
            // PSO 생성은 꺼낸 차례로 한다 — 핸들 칸 번호가 만드는 차례를 따른다(결정적 실행의 결과가 같아야 한다). 줄이 있으면 예산이 차도 최소 하나는 만든다.
            SW_PROFILE_SCOPE( "RT.PSO.createVariant" );
            while ( _callerCursor < _listCallerJob.size() )
            {
                listBuilt.push_back( MaterialPSOBuilderInternal::buildPrepared( _listCallerJob[_callerCursor], _listCallerPrepared[_callerCursor], *_pCallerDevice ) );
                ++_callerCursor;
                if ( bUnlimited == false && budget.isExhausted() )
                    break;
            }
        }
        if ( _callerCursor == _listCallerJob.size() )
        {
            _listCallerJob.clear();
            _listCallerPrepared.clear();
            _callerCursor = 0;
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
        // 앞단만 지어 두고 예산에 밀린 작업도 버린다(만들기 전이라 놓을 PSO 가 없다). 만드는 중 수에서 뺀다.
        const size_t leftoverCount = _listCallerJob.size() - _callerCursor;
        _listCallerJob.clear();
        _listCallerPrepared.clear();
        _callerCursor  = 0;
        _pCallerDevice = nullptr;
        vector<Result> listResult;
        {
            ScopedLock<mutex> lock{ _mutex };
            _listUrgent.clear();
            _listLow.clear();
            listResult.swap( _listResult );
            _pDevice = nullptr;
            SW_ASSERT( leftoverCount <= _inFlight );
            _inFlight -= static_cast<uint32>( leftoverCount );
        }
        for ( Result& result : listResult )
        {
            result._pso.release( pDevice );
        }
    }
} // namespace sw
