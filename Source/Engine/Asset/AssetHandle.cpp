#include "pch.h"

#include "Engine/Asset/AssetHandle.h"

#include "Core/Concurrency/Futex.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Asset/AssetLoadProfilerSubsystem.h"
#include "Engine/Asset/AssetManager.h"
#include "Engine/Content/CookJob.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"

namespace sw
{
    AssetLoadOperation::AssetLoadOperation( const utf8* pKindName, string_view path, MemoryTag memoryTag )
        : _path{ path }
        , _error{}
        , _pKindName{ pKindName }
        , _memoryTag{ memoryTag }
        , _phase{ kPhaseQueued }
        , _state{ AsyncLoadState::Pending }
    {
    }

    AssetLoadOperation::~AssetLoadOperation() = default;

    AsyncLoadState AssetLoadOperation::getState() const
    {
        return _state.load( std::memory_order_acquire );
    }

    const string& AssetLoadOperation::getError() const
    {
        static const string s_empty{};
        return getState() == AsyncLoadState::Failed ? _error : s_empty;
    }

    void AssetLoadOperation::wait()
    {
        for ( ;; )
        {
            uint32 phase = _phase.load( std::memory_order_acquire );
            if ( phase == kPhaseDone )
                return;
            if ( phase == kPhaseQueued && _phase.compare_exchange_strong( phase, kPhaseLoading, std::memory_order_acq_rel ) )
            {
                executeLoad();
                continue;
            }
            if ( phase == kPhaseAwaitingCompletion && _phase.compare_exchange_strong( phase, kPhaseCompleting, std::memory_order_acq_rel ) )
            {
                executeCompletion( AsyncWait::Block );
                continue;
            }
            // 펌프가 일을 내 둔 로드다 — 기다리는 쪽이 끝남 확인을 집어 끝날 때까지 기다린다(블로킹 헬퍼: 제출 → 대기 → 끝내기).
            if ( phase == kPhaseUploading && _phase.compare_exchange_strong( phase, kPhaseCompleting, std::memory_order_acq_rel ) )
            {
                executeUploadPoll( AsyncWait::Block );
                continue;
            }
            // 다른 스레드가 이 단계를 실행 중이다 — 그 스레드는 일하는 중이므로 끝나면 단계 워드를 바꾸고 깨운다.
            const bool bOtherThreadRunning = phase == kPhaseLoading || phase == kPhaseCompleting;
            if ( bOtherThreadRunning )
                Futex::wait( _phase, phase );
        }
    }

    void AssetLoadOperation::runLoadIfUnclaimed()
    {
        uint32 expected = kPhaseQueued;
        if ( _phase.compare_exchange_strong( expected, kPhaseLoading, std::memory_order_acq_rel ) )
            executeLoad();
    }

    bool AssetLoadOperation::runCompletionIfPending()
    {
        uint32 expected = kPhaseAwaitingCompletion;
        if ( _phase.compare_exchange_strong( expected, kPhaseCompleting, std::memory_order_acq_rel ) == false )
            return false;
        executeCompletion( AsyncWait::Poll );
        return true;
    }

    bool AssetLoadOperation::runUploadPollIfPending( const AsyncWait asyncWait )
    {
        uint32 expected = kPhaseUploading;
        if ( _phase.compare_exchange_strong( expected, kPhaseCompleting, std::memory_order_acq_rel ) == false )
            return false;
        executeUploadPoll( asyncWait );
        return true;
    }

    bool AssetLoadOperation::canLoadOnWorker()
    {
        // 쿠킹 중에는 요청한 스레드(그 작업 범위 안)에서 읽는다 — 워커에서 읽으면 작업의 입력에서 빠지고 쿠킹 세션이 그 읽기를 실패시킨다.
        return engine::isEveryEngineSubsystemBound() && CookJob::requiresCallingThreadRead() == false;
    }

    void AssetLoadOperation::startLoad( const shared_ptr<AssetLoadOperation>& pOperation, ExecutionPlacement placement )
    {
        SW_ASSERT( pOperation != nullptr );
        if ( pOperation->_phase.load( std::memory_order_acquire ) != kPhaseQueued )
            return; // 캐시 적중 · 틀린 요청으로 이미 끝난 로드 작업이다
        if ( placement == ExecutionPlacement::CallingThread || canLoadOnWorker() == false )
        {
            // 동기 로드 공용 진입점이다(프리팹 · 머티리얼 · 텍스처 · 메시 · 셰이더의 `CallingThread` 요청이 모두 여기를 지난다).
            // 서비스가 묶이기 전(도구 · 테스트)에는 프로파일러가 없어 계측 없이 읽는다.
            if ( engine::isEveryEngineSubsystemBound() )
            {
                SW_PROFILE_SCOPE( "GT.Load.sync" );
                const Stopwatch watch;
                pOperation->runLoadIfUnclaimed();
                AssetLoadProfilerSubsystem* const pLoadProfiler = engine::findSubsystem<AssetLoadProfilerSubsystem>();
                if ( pLoadProfiler != nullptr && placement == ExecutionPlacement::CallingThread )
                    pLoadProfiler->recordSyncLoad( pOperation->getKindName(), pOperation->getPath(), static_cast<uint64>( watch.getElapsed().toNanoseconds() ) );
                return;
            }
            pOperation->runLoadIfUnclaimed();
            return;
        }
        engine::getSubsystem<AssetManager>().launchLoadJob( "AssetLoad", SW_DELEGATE_LAMBDA( TaskDelegate, [pOperation]()
        {
            pOperation->runLoadIfUnclaimed();
        } ) );
    }

    expected<AssetCompletionStep> AssetLoadOperation::beginCompletion( AsyncWait /*asyncWait*/ )
    {
        return unexpected( Error{ ErrorKind::Unsupported, "the asset kind has no completion step", _pKindName }.appendDetail( " " ).appendDetail( _path ) );
    }

    expected<AssetCompletionStep> AssetLoadOperation::pollCompletion( AsyncWait /*asyncWait*/ )
    {
        return AssetCompletionStep::Done;
    }

    void AssetLoadOperation::markReadyWithoutLoad()
    {
        SW_ASSERT( _phase.load( std::memory_order_acquire ) == kPhaseQueued );
        finish( true, string{} );
    }

    void AssetLoadOperation::markFailedWithoutLoad( string error )
    {
        SW_ASSERT( _phase.load( std::memory_order_acquire ) == kPhaseQueued );
        finish( false, std::move( error ) );
    }

    void AssetLoadOperation::executeLoad()
    {
        const ScopedMemoryTag memoryScope{ _memoryTag };
        const expected<void>  loaded = runLoad();
        if ( loaded.has_value() == false )
        {
            finishFailed( loaded.error() );
            return;
        }
        if ( hasCompletion() == false )
        {
            finish( true, string{} );
            return;
        }
        _phase.store( kPhaseAwaitingCompletion, std::memory_order_release );
        Futex::wakeAll( _phase );
        onAwaitingCompletion();
    }

    void AssetLoadOperation::executeCompletion( AsyncWait asyncWait )
    {
        const ScopedMemoryTag memoryScope{ _memoryTag };
        advanceCompletionStep( beginCompletion( asyncWait ) );
    }

    void AssetLoadOperation::executeUploadPoll( AsyncWait asyncWait )
    {
        const ScopedMemoryTag memoryScope{ _memoryTag };
        advanceCompletionStep( pollCompletion( asyncWait ) );
    }

    void AssetLoadOperation::advanceCompletionStep( const expected<AssetCompletionStep>& step )
    {
        if ( step.has_value() == false )
        {
            finishFailed( step.error() );
            return;
        }
        switch ( *step )
        {
            case AssetCompletionStep::Done:
            {
                finish( true, string{} );
                return;
            }
            case AssetCompletionStep::Submitted:
            {
                // 일은 나갔다. 끝남 확인은 펌프(`runUploadPollIfPending`)나 `wait()` 가 집는다.
                _phase.store( kPhaseUploading, std::memory_order_release );
                Futex::wakeAll( _phase );
                onUploadSubmitted();
                return;
            }
            case AssetCompletionStep::Busy:
            {
                // 지금은 낼 수 없다 — 아무도 집지 않은 완료 대기로 돌아가 다음 펌프가 다시 낸다.
                _phase.store( kPhaseAwaitingCompletion, std::memory_order_release );
                Futex::wakeAll( _phase );
                onAwaitingCompletion();
                return;
            }
        }
    }

    void AssetLoadOperation::finish( bool bSucceeded, string error )
    {
        // 실패는 이유와 함께 드러낸다 — 이유 없는 실패는 본문의 결함이다. 로그는 종류별 본문이 남긴다(메시는 경로마다 한 번만 경고한다).
        if ( bSucceeded == false )
        {
            SW_ASSERT( error.empty() == false );
            _error = std::move( error );
        }
        _state.store( bSucceeded ? AsyncLoadState::Ready : AsyncLoadState::Failed, std::memory_order_release );
        _phase.store( kPhaseDone, std::memory_order_release );
        Futex::wakeAll( _phase );
    }

    void AssetLoadOperation::finishFailed( const Error& error )
    {
        const string_view                        message = error.message();
        const string_view                        detail  = error.detail();
        StringBuilder<constant::buffer::kMax512> builder;
        builder.append( message );
        if ( detail.empty() == false )
            builder.appendFormat( " (%#)", detail );
        finish( false, string( builder.view() ) );
    }
} // namespace sw

namespace sw
{
    bool AssetReadySet::isComplete() const
    {
        for ( const shared_ptr<AssetLoadOperation>& pOperation : _listOperation )
        {
            if ( pOperation->getState() == AsyncLoadState::Pending )
                return false;
        }
        return true;
    }

    bool AssetReadySet::isReady() const
    {
        for ( const shared_ptr<AssetLoadOperation>& pOperation : _listOperation )
        {
            if ( pOperation->getState() != AsyncLoadState::Ready )
                return false;
        }
        return true;
    }

    bool AssetReadySet::hasFailed() const
    {
        for ( const shared_ptr<AssetLoadOperation>& pOperation : _listOperation )
        {
            if ( pOperation->getState() == AsyncLoadState::Failed )
                return true;
        }
        return false;
    }

    size_t AssetReadySet::countLoading() const
    {
        size_t count = 0;
        for ( const shared_ptr<AssetLoadOperation>& pOperation : _listOperation )
        {
            if ( pOperation->getState() == AsyncLoadState::Pending )
                ++count;
        }
        return count;
    }

    size_t AssetReadySet::countReady() const
    {
        size_t count = 0;
        for ( const shared_ptr<AssetLoadOperation>& pOperation : _listOperation )
        {
            if ( pOperation->getState() == AsyncLoadState::Ready )
                ++count;
        }
        return count;
    }

    void AssetReadySet::appendFailures( vector<string>& outListError ) const
    {
        for ( const shared_ptr<AssetLoadOperation>& pOperation : _listOperation )
        {
            if ( pOperation->getState() != AsyncLoadState::Failed )
                continue;
            utf8 arrBuffer[constant::buffer::kMax1024];
            formatstring( arrBuffer, constant::buffer::kMax1024, "%# %#: %#", pOperation->getKindName(), pOperation->getPath().c_str(), pOperation->getError().c_str() );
            outListError.emplace_back( arrBuffer );
        }
    }
} // namespace sw
