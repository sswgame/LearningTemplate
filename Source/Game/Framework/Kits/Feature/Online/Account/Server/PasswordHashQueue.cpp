#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/PasswordHashQueue.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Delegate/Delegate.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginLogicDesc.h"

namespace sw
{
    namespace
    {
        struct PasswordHashQueueInternal
        {
            static constexpr const utf8* kTaskGroupName = "PasswordHashQueue";
        };
    } // namespace

    PasswordHashReservation::PasswordHashReservation( PasswordHashReservation&& other ) noexcept
        : _pQueue{ other._pQueue }
    {
        other._pQueue = nullptr;
    }

    PasswordHashReservation& PasswordHashReservation::operator=( PasswordHashReservation&& other ) noexcept
    {
        if ( this == &other )
            return *this;
        if ( _pQueue != nullptr )
            _pQueue->releaseReservation();
        _pQueue       = other._pQueue;
        other._pQueue = nullptr;
        return *this;
    }

    PasswordHashReservation::~PasswordHashReservation()
    {
        if ( _pQueue != nullptr )
            _pQueue->releaseReservation(); // 쓰지 않은 자리는 돌려준다
    }

    void PasswordHashQueue::HashJob::run()
    {
        // 해시 구현은 스레드 안전하다(`IPasswordHasher` 계약). 비밀번호 상한을 넘는 입력은 빈 글로 해시한다 — 느린 해시에 거대한 입력을 넣지 않는다(시간은 같다).
        const bool        bWithinLimit = _request._password.size() <= static_cast<size_t>( LoginConstant::kMaxPasswordSize );
        const string_view password     = bWithinLimit ? _request._password.reveal() : string_view{};
        bool              bComputed    = _request._hashCount > 0;
        for ( int32 index = 0; index < _request._hashCount && bComputed; ++index )
        {
            const PasswordHashParams& hashParams = _request._arrHashParams[index];
            bComputed                            = _pOwner->_pHasher->tryComputePasswordHash( password, hashParams._arrSalt, LoginConstant::kSaltSize, hashParams._params, _completion._arrHash[index],
                                                                                              LoginConstant::kPasswordHashSize );
        }
        _completion._bComputed = bComputed ? SW_TRUE : SW_FALSE;
        _request._password.secureZero(); // 해시가 끝난 워커에서 비밀번호를 지운다
        _pOwner->markFinished( this );
    }

    PasswordHashQueue::PasswordHashQueue()
        : _finishedQueue{}
        , _listRunning{}
        , _listWaiting{}
        , _taskGroup{}
        , _pTaskManager{ nullptr }
        , _pHasher{ nullptr }
        , _settings{}
        , _jobIDAllocator{}
        , _reservedCount{ 0 }
        , _runningCount{ 0 }
    {
    }

    PasswordHashQueue::~PasswordHashQueue()
    {
        vector<PasswordHashCompletion> listDropped;
        shutdown( listDropped ); // 워커가 이 객체의 칸을 쓰는 채로 사라지지 않게 기다린다
    }

    expected<void> PasswordHashQueue::initialize( TaskSubsystem& taskManager, IPasswordHasher& hasher, const PasswordHashQueueDesc& settings )
    {
        if ( settings._maxConcurrentPasswordHashes < 1 || settings._maxQueuedPasswordHashes < 1 )
            return unexpected( Error{ ErrorType::InvalidArgument, "the password hash queue needs _maxConcurrentPasswordHashes and _maxQueuedPasswordHashes of at least 1 (the account kit settings set them)" } );
        _pTaskManager = &taskManager;
        _pHasher      = &hasher;
        _settings     = settings;
        return {};
    }

    optional<PasswordHashReservation> PasswordHashQueue::tryReserve()
    {
        const int32 capacity = _settings._maxConcurrentPasswordHashes + _settings._maxQueuedPasswordHashes;
        if ( _pTaskManager == nullptr || _reservedCount >= capacity )
            return nullopt;
        ++_reservedCount;
        return PasswordHashReservation{ this };
    }

    uint64 PasswordHashQueue::submit( PasswordHashReservation ticket, PasswordHashRequest&& request )
    {
        SW_ASSERT( ticket._pQueue == this && "a password hash ticket goes back to the queue that issued it" );
        ticket.release(); // 자리는 이제 일의 것이다 — 완료를 거둘 때 돌려준다
        unique_ptr<HashJob> pJob = make_unique<HashJob>();
        pJob->_pOwner            = this;
        pJob->_request           = std::move( request );
        pJob->_completion._jobID = _jobIDAllocator.allocate();
        const uint64 jobID       = pJob->_completion._jobID;
        if ( _runningCount < _settings._maxConcurrentPasswordHashes )
            launch( std::move( pJob ) );
        else
            _listWaiting.push_back( std::move( pJob ) );
        return jobID;
    }

    void PasswordHashQueue::launch( unique_ptr<HashJob> pJob )
    {
        HashJob* const pRaw = pJob.get();
        _listRunning.push_back( std::move( pJob ) );
        ++_runningCount;
        TaskSubsystem& taskManager = *_pTaskManager;
        TaskHandle     task        = taskManager.emplaceTask( PasswordHashQueueInternal::kTaskGroupName, SW_DELEGATE_METHOD( TaskDelegate, &HashJob::run, pRaw ) );
        taskManager.addToTaskGroup( _taskGroup, task, PasswordHashQueueInternal::kTaskGroupName );
        taskManager.submit( task );
    }

    void PasswordHashQueue::markFinished( HashJob* pJob )
    {
        _finishedQueue.push( pJob );
    }

    void PasswordHashQueue::releaseReservation()
    {
        SW_ASSERT( _reservedCount > 0 );
        --_reservedCount;
    }

    int32 PasswordHashQueue::pollCompletions( vector<PasswordHashCompletion>& outListCompletion )
    {
        // 고정 걸음 실행은 시뮬레이션 시각이 벽시계보다 앞서 간다. 도는 해시를 이 걸음에서 끝내지 않으면 로그인 하나에 드는 시뮬레이션 시간이 기계 속도에 달린다.
        if ( _runningCount > 0 && DeterministicRunUtil::getRunPolicy().getFixedFrameDelta() > Duration::zero() )
            _pTaskManager->waitTaskGroup( _taskGroup, "PasswordHashQueue::pollCompletions" );
        vector<HashJob*> listFinished;
        _finishedQueue.takeAll( listFinished );
        for ( HashJob* pFinished : listFinished )
        {
            for ( size_t index = 0; index < _listRunning.size(); ++index )
            {
                if ( _listRunning[index].get() != pFinished )
                    continue;
                outListCompletion.push_back( pFinished->_completion );
                VectorUtil::removeAt( _listRunning, index );
                break;
            }
            --_runningCount;
            releaseReservation();
        }
        // 빈 돌 자리에 기다리던 일을 맡긴 순서대로 올린다.
        while ( _listWaiting.empty() == false && _runningCount < _settings._maxConcurrentPasswordHashes )
        {
            unique_ptr<HashJob> pNext = std::move( _listWaiting.front() );
            _listWaiting.pop_front();
            launch( std::move( pNext ) );
        }
        return static_cast<int32>( listFinished.size() );
    }

    void PasswordHashQueue::shutdown( vector<PasswordHashCompletion>& outListCompletion )
    {
        if ( _pTaskManager != nullptr && _taskGroup.isValid() )
            _pTaskManager->waitTaskGroup( _taskGroup, "PasswordHashQueue::shutdown" ); // 도는 해시는 끝까지 — 워커가 쓰는 칸을 먼저 놓지 않는다
        // 기다리던 일은 돌리지 않는다 — 취소 완료로 돌려준다(먼저 빼야 아래 거두기가 올리지 않는다).
        deque<unique_ptr<HashJob>> listWaiting;
        listWaiting.swap( _listWaiting );
        (void)pollCompletions( outListCompletion );
        for ( unique_ptr<HashJob>& pWaiting : listWaiting )
        {
            pWaiting->_request._password.secureZero();
            pWaiting->_completion._bCancelled = SW_TRUE;
            outListCompletion.push_back( pWaiting->_completion );
            releaseReservation();
        }
        _pTaskManager = nullptr;
        _pHasher      = nullptr;
    }
} // namespace sw
