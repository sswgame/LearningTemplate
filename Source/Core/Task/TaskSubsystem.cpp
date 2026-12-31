#include "pch.h"

#include "Core/Task/TaskSubsystem.h"

#include "Core/Base/ScopedRollback.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/Futex.h"
#include "Core/Concurrency/thread.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Identity/IDAllocator.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Process/Process.h"
#include "Core/String/FormatString.h"
#include "Core/String/fixed_string.h"
#include "Core/Task/TaskNode.h"
#include "Core/Time/Deadline.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"

namespace sw
{
    /**
     * @brief 기다리는 스레드 하나의 스핀 상태입니다(`helpOrSpin` 이 고친다). 대기 함수의 스택에 둡니다.
     * @details 큐는 `_jobEpoch` 가 바뀌었을 때만 다시 봅니다 — 워커의 유휴 스핀과 같은 규칙입니다. 스핀마다 큐를 뒤지면 High · Normal 전역 큐의
     *          읽기와 데크마다의 steal 을 대기자(게임 · 렌더 · 로더 스레드)가 64 번씩 반복해 워커와 같은 캐시 라인을 두드립니다.
     */
    struct TaskSubsystem::WaitSpinState
    {
        TaskGroup* _pTaskGroup{ nullptr };  ///< 기다리는 태스크 그룹. 그 준비 목록의 일은 어느 스레드든 큐보다 먼저 돕는다. 그룹 대기가 아니면 nullptr
        uint32     _spinCount{ 0 };         ///< 이번 스핀 예산에서 쓴 `pauseCPU` 수
        uint32     _observedJobEpoch{ 0 };  ///< 마지막으로 큐를 볼 때 읽은 `_jobEpoch`
        bool       _bHelpsQueue{ true };    ///< false 면 큐에 선 남의 일을 돕지 않는다(메인 전용 작업은 돌린다) — 워커가 아닌 스레드의 `parallelFor` 합류 · 태스크 그룹 대기
        bool       _bQueueCheckDue{ true }; ///< 세대와 상관없이 다음 걸음에 큐를 봐야 하면 true(처음 · 일을 하나 한 뒤 · 잠들었다 깬 뒤)
    };

    /**
     * @brief 이 워커가 노는 구간 하나를 재는 RAII 입니다. `begin` 부터 `end`(또는 소멸)까지를 그 워커와 풀 전체의 칸에 더합니다.
     * @details 칸 하나(`DevCounter`)에 끝난 구간의 합과 지금 노는 수를 함께 담는다. 아래 `kIdleCountBits` 비트가 노는 워커 수이고, 그 위는 "끝난 시각의 합 - 시작한 시각의 합" 이다.
     *          읽는 쪽이 노는 수 × 지금 시각을 더하면 아직 끝나지 않은 구간까지 든 합이 된다. 두 값을 따로 두면 그 사이에 끝난 구간이 빠지거나 두 번 든다.
     *          시각의 합은 넘쳐도 되돌아 맞는다(2 의 거듭제곱으로 감기는 덧셈 · 뺄셈이다).
     *          시계는 놀기 시작할 때와 일을 집을 때만 읽는다(곧 스핀 · 잠들 자리라 비용이 묻힌다, `_joinWaitNanos` 와 같다). 배포는 더하지 않는다.
     */
    class TaskSubsystem::ScopedWorkerIdle
    {
    public:
        /** @param workerIndex 이 스레드의 워커 번호. 음수(워커가 아닌 스레드)면 아무것도 재지 않는다. */
        ScopedWorkerIdle( TaskSubsystem& tasks, int32 workerIndex )
            : _tasks{ tasks }
            , _workerIndex{ workerIndex }
            , _bIdle{ SW_FALSE }
        {
        }
        ~ScopedWorkerIdle() { end(); }

        ScopedWorkerIdle( const ScopedWorkerIdle& )            = delete;
        ScopedWorkerIdle& operator=( const ScopedWorkerIdle& ) = delete;

        /** @brief 놀기 시작했습니다. 이미 노는 중이면 그대로입니다. */
        void begin()
        {
            const bool bPoolWorker = static_cast<uint32>( _workerIndex ) < _tasks.getWorkerCount();
            if ( _bIdle == SW_TRUE || bPoolWorker == false )
                return;
            _bIdle = SW_TRUE;
            add( 1u - ( readNow() << kIdleCountBits ) );
        }
        /** @brief 할 일을 집었습니다. 노는 중이 아니면 아무것도 하지 않습니다. */
        void end()
        {
            if ( _bIdle == SW_FALSE )
                return;
            _bIdle = SW_FALSE;
            add( ( readNow() << kIdleCountBits ) - 1u );
        }

        /** @brief 칸 값 @p packed 를 @p now 까지의 노는 시간(ns)으로 풉니다. */
        static int64 decode( uint64 packed, MonotonicNanoseconds now )
        {
            const uint64 idleCount = packed & ( kIdleCountUnit - 1u );
            const uint64 scaled    = ( packed - idleCount ) + ( ( static_cast<uint64>( now.count() ) * idleCount ) << kIdleCountBits );
            return static_cast<int64>( scaled ) / static_cast<int64>( kIdleCountUnit );
        }

    private:
        static uint64 readNow() { return static_cast<uint64>( MonotonicClock::now().count() ); }

        void add( uint64 packed )
        {
            std::as_const( _tasks._listWorkerSlot )[static_cast<uint32>( _workerIndex )]->_idleClock.add( packed );
            _tasks._idleClock.add( packed );
        }

    private:
        static constexpr uint32 kIdleCountBits = 7; ///< 워커는 유휴 마스크(`_idleWorkerMask`)의 비트 수인 64 까지라 이 안에 든다
        static constexpr uint64 kIdleCountUnit = uint64{ 1 } << kIdleCountBits;

        TaskSubsystem& _tasks;
        int32          _workerIndex;
        uint8          _bIdle : 1;
    };

    namespace
    {
        constexpr uint32 kSpinCountPerClockCheck = 32; ///< 시계를 매번 보면 그것이 스핀 비용이다

        thread_local int32 t_currentWorkerIndex = constant::InvalidIndex::kInt32; ///< 현재 워커 스레드의 인덱스. 워커가 아니면 -1
        /**
         * @brief 스레드마다 하나인 태스크 관리 상태입니다. 정적 칸을 늘리지 않으려고 한 구조체로 모았습니다.
         */
        struct ThreadTaskState
        {
            int32                                     _helperScratchSlot   = constant::InvalidIndex::kInt32; ///< 워커가 아닌 스레드가 받은 도우미 스크래치 번호(0..). 아직 없으면 -1
            uint32                                    _helperSlotOwnerID   = 0;                              ///< 위 번호를 준 매니저의 `_instanceID`. 매니저를 다시 만들면 옛 번호를 쓰지 않는다
            uint32                                    _parallelBodyDepth   = 0;                              ///< 이 스레드에서 지금 실행 중인 병렬 본문(`ScopedParallelTask`)의 겹침 깊이. 0 이면 병렬 본문 밖
            uint32                                    _helpDepth           = 0;                              ///< 이 스레드가 기다리며 돕고 있는 항목의 겹침 깊이(`ScopedHelpDepth`). 0 이면 돕는 중이 아님
            Priority                                  _runningPriority     = Priority::Normal;               ///< 지금 실행 중인 태스크 · 병렬 본문의 우선순위. 그 안의 `parallelFor` 티켓이 물려받는다
            ParallelForWrapFunction                   _pParallelForWrapper = nullptr;                        ///< 이 스레드가 부르는 `parallelFor` 를 받는 훅(`ScopedParallelForWrapper`)
            shared_ptr<TaskSubsystem::HelperSlotPool> _pHelperSlotPool;                                      ///< 위 번호를 준 장부. 스레드가 끝날 때 여기로 돌려준다

            ThreadTaskState()                                    = default;
            ThreadTaskState( const ThreadTaskState& )            = delete;
            ThreadTaskState& operator=( const ThreadTaskState& ) = delete;
            /// 끝나는 스레드는 슬롯을 저절로 돌려준다 — 돌려주기를 잊은 짧은 스레드가 슬롯을 하나씩 영영 차지해 상한을 넘기지 않게.
            ~ThreadTaskState() { releaseHelperSlot(); }

            void releaseHelperSlot()
            {
                if ( _helperScratchSlot >= 0 && _pHelperSlotPool != nullptr )
                {
                    // 슬롯은 나눠 쓰지 않는다(넘치면 `getOrCreateCurrentThreadScratchSlot` 이 멈춘다).
                    SW_ASSERT( _helperScratchSlot < static_cast<int32>( TaskSubsystem::kMaxHelperThreadCount ) );
                    _pHelperSlotPool->_freeMask.fetch_or( 1u << static_cast<uint32>( _helperScratchSlot ), std::memory_order_acq_rel );
                }
                _helperScratchSlot = constant::InvalidIndex::kInt32;
                _helperSlotOwnerID = 0;
                _pHelperSlotPool.reset();
            }
        };
        thread_local ThreadTaskState t_threadState{};
        /// @brief 매니저 인스턴스 번호 공간입니다(0 은 "없음").
        IDAllocator<uint32, IDPolicy::AtomicMonotonic> s_instanceIDs{};
        thread_local TaskNode*                         t_pCurrentRunningTask = nullptr; ///< 현재 스레드에서 실행 중인 태스크 노드
#if !defined( SW_SHIPPING )
        /// @brief 태스크 · 태스크 그룹 대기 구간을 내보낼 곳입니다(`TaskProfileListener::bind`). 없으면 nullptr.
        Subscription::Target<const TaskProfileListener, Subscription::Capacity::Single> s_profileListenerTarget; // 상수 초기화라 정적 초기화 순서를 타지 않는다
#endif

        /// @brief 대기 함수(waitTaskGroup/waitAll/parallelFor)가 잠들기 전에 도는 `pauseCPU` 횟수(약 2 us)입니다. 기다리는 동안에는 다른 일을 돕습니다.
        constexpr uint32 kIdleSpinCount = 64;
        /**
         * @brief 워커가 잠들기 전에 작업을 기다리며 스핀하는 시간(마이크로초)입니다. 짧게 둡니다(측정해 본 결과입니다).
         * @details 스핀은 `_jobEpoch` 캐시 라인 하나만 읽으므로 큐 경합은 없습니다. 그런데도 길게(50 us) 돌리면 손해입니다. 워커가
         *          SMT 형제 코어를 차지해 게임 · 렌더 스레드가 느려집니다. 렌더 그래프 병렬 기록이 150~192 us(2 us 스핀) 대
         *          214~242 us(50 us 스핀)였습니다. 일부 워커만 길게 돌리는 hot pool(2 · 4개)도 이득이 없었습니다. 이 엔진의 프레임
         *          (~0.7 ms)은 잡 사이의 빈틈이 워커 수만큼의 코어를 깨어 있게 유지할 만큼 길지 않습니다. 상용 엔진의 8~16 ms
         *          프레임에서는 답이 달라질 수 있으므로 상수로 남깁니다.
         */
        constexpr int64 kWorkerIdleSpinMicro = 2;
        /**
         * @brief 워커 수를 정할 때 하드웨어 스레드 수에서 빼 두는 수입니다(게임 스레드와 렌더 스레드 분).
         * @details 하드웨어 스레드 수만큼 워커를 만들면 워커가 일하는 동안 게임 · 렌더 스레드가 코어를 나눠 써야 해서, 게임 스레드가
         *          잡을 돌릴 때 렌더 스레드의 병렬 기록이 밀립니다. 상용 엔진도 전용 스레드 분을 뺍니다.
         */
        constexpr uint32 kReservedThreadCount = 2;
        /**
         * @brief 병렬 그룹을 참여 스레드(워커 + 호출 스레드) 하나당 몇 청크로 나눌지 정합니다.
         * @details 청크는 노드가 아니라 원자 카운터 연산 한 번이라 잘게 나눠도 비용이 거의 없습니다. 잘게 나누면 먼저 끝난 스레드가
         *          남은 청크를 이어서 가져가 꼬리가 짧아집니다(청크 하나가 곧 꼬리 길이의 상한입니다). 너무 잘게 나누면 청크마다 캐시
         *          라인 하나(`_nextChunkStart`)가 코어 사이를 오갑니다. 4개가 균형점입니다.
         */
        constexpr uint32 kChunksPerThread = 4;
        /** @brief 줄에 워커마다 이만큼 넘게 쌓였으면 `parallelFor` 이 티켓을 더 내지 않는다(`limitTicketCount`). 짧은 태스크가 잠깐 몰린 것과 구별할 만큼 넉넉하다. */
        constexpr uint32 kMaxQueuedItemPerWorker = 8;
        /** @brief 같은 태스크 그룹을 두 번째로 기다리는 스레드가 브로드캐스트를 기다리며 잠들 때의 폴링 간격(밀리초)입니다. 드문 경로입니다. */
        constexpr uint32 kSecondWaiterPollMilli = 1;
        /** @brief 큐 항목의 태그 비트입니다. 켜져 있으면 `ParallelGroup*` 티켓, 아니면 `TaskNode*` 입니다. 둘 다 8바이트 정렬이라 하위 비트가 비어 있습니다. */
        constexpr uintptr_t kTicketTagBit = 1;

        /**
         * @brief 한 스레드에서 병렬 본문이 겹칠 수 있는 깊이의 상한입니다(중첩 `parallelFor` + 합류 대기 중 돕는 본문).
         * @details 워커 스레드의 스택 크기는 따로 지정하지 않아(플랫폼 기본) 본문 한 겹이 쓰는 스택에 비례한 상한을 정할 근거가 없다. 합법적인 중첩은
         *          2 ~ 3 겹이라 넉넉히 잡았고, 넘으면 Debug 에서 멈춰 호출 모양을 고치게 한다(스택 소진은 원인이 안 남는 크래시다).
         */
        constexpr uint32 kMaxParallelBodyDepth = 16;

        /**
         * @brief 워커가 큐를 거치지 않고 이어 실행하는 후속 수의 상한입니다(`executeTask` 의 연속 실행).
         * @details 이어 도는 동안 그 워커는 High 큐와 정지 깃발을 보지 않는다. 긴 사슬 하나가 렌더 패스 기록을 태스크 이만큼까지만 세워 두게 묶는다.
         *          상한에 닿은 후속은 평소처럼 데크로 가서 다음 회차에 High 큐 뒤에 선다.
         */
        constexpr uint32 kMaxContinuationCount = 16;

        /** @brief 워커 번호에서 훔치기 난수 씨앗을 만들 때 곱하는 홀수(황금비 2^32)입니다. 홀수라 0 이 아닌 번호의 곱은 0(xorshift 고정점)이 되지 않고, 이웃 번호의 씨앗이 비트마다 흩어진다. */
        constexpr uint32 kStealSeedMultiplier = RandomMix::kGoldenRatio32;

        /**
         * @brief 병렬 그룹의 본문을 도는 동안 "지금 실행 중인 태스크" 를 비워 두는 RAII 스코프입니다. 끝나면 바깥 값을 되돌립니다.
         * @details 병렬 본문은 어느 태스크의 본문도 아니다. 이 스레드가 돕고 있던 태스크를 그대로 물려받으면 본문에서 만든 태스크가
         *          엉뚱한 태스크의 자식이 된다(씬 로드 태스크가 게임 틱의 소리 재생 태스크를 기다리는 식 — 어느 스레드가 티켓을 가져가느냐에
         *          따라 부모가 달라진다). 본문에서 만든 태스크는 최상위다. 티켓 하나(청크 여러 개)마다 한 번 세우므로 청크당 비용은 없습니다.
         *
         *          겹침 깊이(`_parallelBodyDepth`)를 센다. 용도는 둘이다 — ① `TaskSubsystem::isInParallelBody` 로 병렬 단계 중 쓰면 안 되는 전역(`AssetPaths` 의
         *          검색 목록 · 루트)의 쓰기를 Debug 에서 단언한다. 틱 중 구조 변경은 단언이 아니라 구조 변경 큐로 미룬다(`GameObjectManager::deferStructuralChange`).
         *          ② 중첩 `parallelFor` 이 한도(`kMaxParallelBodyDepth`)를 넘으면 Debug 에서 단언한다 — 본문이 다시 병렬 for 를 부르고, 합류를 기다리며 돕는 스레드가
         *          다른 그룹의 본문을 그 위에 쌓으므로 워커 스택 깊이가 호출 모양에 묶인다.
         */
        struct ScopedParallelTask
        {
            TaskNode* _pPreviousRunningTask;
            Priority  _previousPriority;
            /** @param priority 본문의 우선순위(그룹의 줄) — 본문 안의 `parallelFor` 이 물려받는다. */
            explicit ScopedParallelTask( Priority priority )
                : _pPreviousRunningTask{ t_pCurrentRunningTask }
                , _previousPriority{ t_threadState._runningPriority }
            {
                t_pCurrentRunningTask          = nullptr;
                t_threadState._runningPriority = priority;
                ++t_threadState._parallelBodyDepth;
                SW_LOG_ASSERT( t_threadState._parallelBodyDepth <= kMaxParallelBodyDepth,
                               "Nested parallel bodies exceed %# - worker stack depth is unbounded (parallelFor inside parallelFor ...)", kMaxParallelBodyDepth );
            }
            ~ScopedParallelTask()
            {
                --t_threadState._parallelBodyDepth;
                t_threadState._runningPriority = _previousPriority;
                t_pCurrentRunningTask          = _pPreviousRunningTask;
            }
            ScopedParallelTask( const ScopedParallelTask& )            = delete;
            ScopedParallelTask& operator=( const ScopedParallelTask& ) = delete;
        };

        /**
         * @brief 기다리는 동안 남의 항목 하나를 돕는 RAII 스코프입니다. 돕기 깊이(`ThreadTaskState::_helpDepth`)는 이 형식 하나만 바꾼다.
         * @details 돕는 곳(`tryHelpAndExecute` · `parkOnJoin` · `runHighQueueBetweenChunks` · `dispatchMainThreadTasks`)은 모두 이 스코프 안에서 실행하고,
         *          큐의 항목은 `canHelpQueuedItem` 이 참일 때만 꺼낸다. 상한을 넘는 길은 메인 전용 작업뿐이고, 넘으면 모든 구성에서 단언한다.
         */
        struct ScopedHelpDepth
        {
            ScopedHelpDepth()
            {
                ++t_threadState._helpDepth;
                SW_LOG_ASSERT( t_threadState._helpDepth <= TaskSubsystem::kMaxHelpDepth,
                               "Nested wait helping exceeds %# - main-thread tasks keep waiting inside each other (stack depth is unbounded)", TaskSubsystem::kMaxHelpDepth );
            }
            ~ScopedHelpDepth() { --t_threadState._helpDepth; }
            ScopedHelpDepth( const ScopedHelpDepth& )            = delete;
            ScopedHelpDepth& operator=( const ScopedHelpDepth& ) = delete;

            /** @brief 큐의 항목을 하나 더 도와도 되면 true 입니다. 거짓이면 돕지 않고 기다리기만 한다. */
            [[nodiscard]] static bool canHelpQueuedItem() { return t_threadState._helpDepth < TaskSubsystem::kMaxHelpDepth; }
        };

        /** @brief 큐 항목 하나입니다. 태스크 노드 포인터이거나, 태그 비트가 켜진 병렬 그룹 포인터입니다. */
        struct TaskQueueItem
        {
            static uintptr_t      fromNode( TaskNode* pNode ) { return reinterpret_cast<uintptr_t>( pNode ); }
            static uintptr_t      fromTicket( ParallelGroup* pGroup ) { return reinterpret_cast<uintptr_t>( pGroup ) | kTicketTagBit; }
            static bool           isTicket( uintptr_t item ) { return ( item & kTicketTagBit ) != 0; }
            static TaskNode*      toNode( uintptr_t item ) { return reinterpret_cast<TaskNode*>( item ); }
            static ParallelGroup* toGroup( uintptr_t item ) { return reinterpret_cast<ParallelGroup*>( item & ~kTicketTagBit ); }
        };

        /** @brief 태스크 본문을 호출합니다. 호출 대상 variant 의 분기마다 하나씩 있습니다. */
        struct TaskExecutionVisitor
        {
            void operator()( std::monostate& ) const {}

            void operator()( TaskDelegate& taskDelegate ) const
            {
                if ( taskDelegate.isBound() )
                    taskDelegate();
            }

            void operator()( TaskNode::ArgsPayload& payload ) const
            {
                if ( payload._delegate.isBound() )
                    payload._delegate( payload._args );
            }

            /** @brief 병렬 그룹 띄우기는 `executeTask` 가 먼저 가로챈다(매니저가 필요하다). 여기까지 오지 않는다. */
            void operator()( ParallelGroupLaunch& ) const {}
        };

        /** @brief `ParallelSchedule::byCost` 가 직렬로 앞 항목을 도는 동안 경과가 이만큼 되면 비용을 믿고 고른다. 항목 하나의 잡음(캐시 미스)을 거를 만큼 길게 잡았다. */
        constexpr Duration kCostProbe = Duration::fromNanoseconds( 3000 );
        /**
         * @brief 남은 일의 예상 직렬 시간이 이보다 짧으면 나누지 않는다. 디스패치 최소 비용(잠든 풀 ~34 us, 깨어 있으면 ~7 us)을 넘는 일만 병렬이 이긴다.
         *        무버 틱(항목당 ~25 ns)에서 직렬이 병렬보다 빠른 구간은 약 1000 개까지였다.
         */
        constexpr Duration kSerialBudget = Duration::fromNanoseconds( 16000 );
        /**
         * @brief 이 수 이상이면 비용을 재지 않고 바로 나눈다. 가장 가벼운 항목(~10 ns)이라도 이만큼이면 직렬이 `kSerialBudget` 을 넘는다.
         *        큰 씬에서는 직렬로 측정하는 약 3 us 가 병렬 시작을 늦추기만 한다(무버 8000 의 틱 90 us 대 98 us).
         */
        constexpr uint32 kParallelThresholdCount = 4096;

        /** @brief 병렬 그룹을 어떻게 나눌지(청크 크기와 큐에 넣을 티켓 수)입니다. */
        struct ParallelSplit
        {
            uint32 _chunkSize{ 1 };
            uint32 _chunkCount{ 0 };
            uint32 _ticketCount{ 0 };

            /**
             * @brief @p count 개를 워커 @p workerCount 개(+ 호출 스레드)가 나눠 갖도록 자릅니다.
             * @param bCallerRuns 호출 스레드가 바로 함께 실행하는지 여부(`parallelFor`). 그렇다면 티켓은 나머지 참여자 분만 넣습니다.
             */
            static ParallelSplit compute( uint32 count, uint32 workerCount, bool bCallerRuns )
            {
                ParallelSplit split{};
                if ( count == 0 )
                    return split;
                const uint32 participantCount = workerCount + 1;
                const uint32 targetCount      = MathUtil::min( count, participantCount * kChunksPerThread );
                split._chunkSize              = MathUtil::divideAndRoundUp( count, targetCount );
                split._chunkCount             = MathUtil::divideAndRoundUp( count, split._chunkSize );
                // 티켓 하나는 스레드 하나 분이다. 청크가 티켓보다 적으면 남는 티켓은 가져가자마자 끝난다(헛된 깨우기).
                const uint32 requestedTicketCount = bCallerRuns ? split._chunkCount - 1 : split._chunkCount;
                split._ticketCount                = MathUtil::min( requestedTicketCount, workerCount );
                return split;
            }

            /** @brief [start, end) 를 이렇게 나눈 값과 만드는 스레드의 할당 태그를 그룹에 적습니다. 본문 · 우선순위 · 참조 수는 부르는 쪽이 적습니다. */
            void applyTo( ParallelGroup& group, uint32 start, uint32 end ) const
            {
                group._rangeEnd   = end;
                group._chunkSize  = _chunkSize;
                group._chunkCount = _chunkCount;
                if constexpr ( kMemoryTagScopesEnabled )
                    group._memoryTag = Memory::getCurrentMemoryTag();
                group._nextChunkStart.store( start, std::memory_order_relaxed );
            }
        };
    } // namespace

    // ------------------------------------------------------------------------------
    // 1) 수명 — 생성 · 초기화 · 종료 · 강제 정리
    // ------------------------------------------------------------------------------
    TaskSubsystem::TaskSubsystem()
        : _bInitialized{ false }
        , _subsystemWorkerCount{ 0 }
        , _mainThreadID{}
        , _bStop{ false }
        , _listWorkerSlot{}
        , _pHelperSlotPool{ make_shared<HelperSlotPool>() }
        , _instanceID{ s_instanceIDs.allocate() }
        , _idleWorkerMask{ 0 }
        , _jobEpoch{ 0 }
        , _completionBroadcast{}
        , _broadcastParkedWorkerCount{ 0 }
        , _mainThreadParkedSlot{ constant::InvalidIndex::kInt32 }
        , _globalHighQueue{}
        , _globalWorkerQueue{}
        , _globalLowQueue{}
        , _queueMainThread{}
        , _arrHelperWaiter{}
        , _activeTaskCount{ 0 }
        , _clearEpoch{ 0 }
        , _nodePool{ sw::make_unique<TaskNodePool>( this ) }
    {
    }

    // 소멸자에서 예외가 빠져나가면 프로그램이 종료된다. `shutdown()` 이 잠그는 뮤텍스는 시스템 오류일 때만 예외를 던지는데,
    // 그 상황은 소멸자에서 복구할 방법이 없으므로 종료가 맞는 동작이다.
    // NOLINTNEXTLINE(bugprone-exception-escape)
    TaskSubsystem::~TaskSubsystem()
    {
        shutdown();
        // 아직 핸들이 쥔 노드 · 태스크 그룹이 있으면 풀은 그 핸들들이 책임지고, 마지막 핸들이 놓일 때 스스로 소멸한다.
        if ( _nodePool->detachOwner() == false )
            (void)_nodePool.release(); // 소유를 핸들에 넘겼다 — 여기서 지우면 뒤늦게 놓이는 핸들이 해제된 노드를 만진다
    }

    bool TaskSubsystem::initialize( uint32 threadCount )
    {
        if ( _bInitialized )
            return false;
        if ( threadCount > kMaxWorkerCount )
        {
            SW_LOG_ERROR_ID( "TaskSubsystem.TooManyWorkers", "%# worker threads were asked for - the most is %#", threadCount, kMaxWorkerCount );
            return false;
        }

        if ( threadCount == 0 )
        {
            // 친화도 · Job Object · 컨테이너 CPU 몫으로 줄인 코어 수를 본다(부하 검증의 하드웨어 흉내가 워커 수까지 줄이는 곳이다). 코어가 상한보다 많으면 상한에서 자른다.
            threadCount = Process::getUsableProcessorCount();
            if ( threadCount > kReservedThreadCount + 1 )
                threadCount -= kReservedThreadCount;
            else
                threadCount = 1;
            threadCount = MathUtil::min( threadCount, kMaxWorkerCount );
        }

        _mainThreadID.store( ThreadUtil::getCurrentThreadID(), std::memory_order_relaxed );
        ThreadUtil::setSimulationFloatingPointMode(); // 메인 스레드도 일을 나눠 돈다 — 워커(`thread` 시작)와 같은 반올림 · 비정규 수 모드로 맞춘다
        _bStop = false;
        _idleWorkerMask.store( 0, std::memory_order_relaxed );
        _mainThreadParkedSlot.store( constant::InvalidIndex::kInt32, std::memory_order_relaxed );
        // 슬롯을 모두 만든 뒤에 스레드를 시작한다. 워커는 서로의 데크를 훔치므로, 도는 동안 목록의 크기가 바뀌면 안 된다.
        _listWorkerSlot.reserve( threadCount );
        for ( uint32 workerIndex = 0; workerIndex < threadCount; ++workerIndex )
        {
            _listWorkerSlot.push_back( make_unique<WorkerSlot>() );
        }
        for ( uint32 workerIndex = 0; workerIndex < threadCount; ++workerIndex )
        {
            // 디버거 · 프로파일러(Tracy)가 같은 이름을 본다. 번호는 워커 슬롯 번호다.
            fixed_string<constant::buffer::kMax32> threadName;
            formatstring( threadName, "Worker %#", workerIndex );
            // 워커가 이미 목록을 읽고 있으므로 const 로 꺼낸다(비 const 첨자는 레이스 탐지기에 쓰기로 잡힌다).
            std::as_const( _listWorkerSlot )[workerIndex]->_thread = sw::thread( ThreadCreationKey{}, threadName.c_str(), &TaskSubsystem::workerLoop, this, workerIndex );
        }

        _bInitialized.store( true, std::memory_order_release ); // 다른 스레드가 참을 보면 워커 · 메인 스레드 ID 도 본다
        SW_LOG_INFO_ID( "TaskSubsystem.InitializedWorkerThreads", "Initialized with %# worker threads.", threadCount );
        return true;
    }

    void TaskSubsystem::shutdown()
    {
        if ( _bInitialized == false )
            return;

        BLOCK( "Wait For Active Tasks" )
        {
            // 끝날 때까지 기다린다 — 도는 태스크를 두고 워커를 세우면 그 태스크가 곧 해제될 매니저 · 노드 풀을 만진다. 오래 걸리면 남은 태스크가 주기적으로 오류로 남는다.
            // 영구 태스크는 두지 않는 것이 계약이다(엔진 소스에는 없다).
            waitAll( "TaskSubsystem::shutdown" );
        }

        BLOCK( "Stop Worker Threads" )
        {
            _bStop.store( true, std::memory_order_seq_cst );
            // 잠든 워커는 자기 워드로, 스핀 중인 워커는 세대로 알아챈다. 모두 깨운다.
            wakeSleepingWorkers();

            for ( const unique_ptr<WorkerSlot>& slot : std::as_const( _listWorkerSlot ) )
            {
                if ( slot->_thread.joinable() )
                    slot->_thread.join();
            }
            clear(); // 데크가 사라지기 전에 비운다 — 합류가 기다리지 않는 남은 티켓이 그룹의 참조를 쥐고 있다
            _listWorkerSlot.clear();
        }

        BLOCK( "Cleanup Resources" )
        {
            _bInitialized.store( false, std::memory_order_release );
            _mainThreadID.store( thread::id{}, std::memory_order_relaxed );
        }
        SW_LOG_INFO_ID( "TaskSubsystem.ShutdownCleanly", "Shutdown cleanly." );
    }

    void TaskSubsystem::clear()
    {
        for ( const unique_ptr<WorkerSlot>& slot : _listWorkerSlot )
        {
            uintptr_t item{ 0 };
            while ( slot->_queue.steal( item ) )
            {
                runQueueItem( item );
            }
        }
        {
            TaskNode* pTemp{ nullptr };
            while ( _queueMainThread.dequeue( pTemp ) )
            {
                if ( pTemp != nullptr )
                    pTemp->release();
            }
        }
        {
            uintptr_t item{ 0 };
            while ( _globalHighQueue.dequeue( item ) )
            {
                runQueueItem( item );
            }
            while ( _globalWorkerQueue.dequeue( item ) )
            {
                runQueueItem( item );
            }
            while ( _globalLowQueue.dequeue( item ) )
            {
                runQueueItem( item );
            }
        }
        _activeTaskCount.store( 0, std::memory_order_release );
        _clearEpoch.fetch_add( 1, std::memory_order_acq_rel );
        // 큐를 모두 비웠으니 실행 중인 태스크가 없다. 살아 있는 태스크 그룹을 모두 돌려준다.
        _nodePool->resetAllTaskGroups();
        _completionBroadcast.notifyAll();
    }

    void TaskSubsystem::runQueueItem( uintptr_t item )
    {
        if ( item == 0 )
            return;
        if ( TaskQueueItem::isTicket( item ) )
            releaseGroupReference( TaskQueueItem::toGroup( item ) ); // 실행하지 않고 놓는다. 끝나지 못한 그룹의 부모는 준비되지 않은 채로 핸들이 놓일 때 풀로 돌아간다
        else
            TaskQueueItem::toNode( item )->release();
    }

    // ------------------------------------------------------------------------------
    // 2) 스레드 구분 — 메인 · 워커 · 스크래치/대기자 슬롯
    // ------------------------------------------------------------------------------
    bool TaskSubsystem::isMainThread() const
    {
        return _bInitialized.load( std::memory_order_acquire ) && ThreadUtil::getCurrentThreadID() == _mainThreadID.load( std::memory_order_relaxed );
    }

    void TaskSubsystem::ensureMainThread() const
    {
        SW_ASSERT( isMainThread() );
    }

    uint32 TaskSubsystem::getOrCreateCurrentThreadScratchSlot()
    {
        if ( t_currentWorkerIndex >= 0 )
            return static_cast<uint32>( t_currentWorkerIndex );
        if ( t_threadState._helperScratchSlot < 0 || t_threadState._helperSlotOwnerID != _instanceID )
        {
            t_threadState.releaseHelperSlot(); // 다른 매니저에서 받은 슬롯은 그 장부로 돌려준다
            t_threadState._helperSlotOwnerID = _instanceID;
            t_threadState._pHelperSlotPool   = _pHelperSlotPool;
            // 돌려받은 슬롯부터 다시 쓴다(가장 낮은 비트).
            uint32 freeMask = _pHelperSlotPool->_freeMask.load( std::memory_order_acquire );
            while ( freeMask != 0 )
            {
                const uint32 slot = MathUtil::countTrailingZeros( freeMask );
                if ( _pHelperSlotPool->_freeMask.compare_exchange_weak( freeMask, freeMask & ~( 1u << slot ), std::memory_order_acq_rel ) )
                {
                    t_threadState._helperScratchSlot = static_cast<int32>( slot );
                    return getWorkerCount() + slot;
                }
            }

            const uint32 assigned = _pHelperSlotPool->_count.fetch_add( 1, std::memory_order_relaxed );
            // 넘치면 멈춘다 — 마지막 슬롯을 나눠 쓰면 스크래치 벡터가 겹치고(힙 손상) 깨우기가 엉뚱한 스레드로 간다(감사 C-17). 끝나는 스레드가 슬롯을
            // 돌려주므로(`ThreadTaskState` 소멸) 동시에 살아 있는 비워커 스레드가 이만큼일 때만 닿는다.
            if ( assigned >= kMaxHelperThreadCount )
                FatalFormat::reportFatalError( "More than %# non-worker threads execute tasks at once - scratch slots would collide (raise kMaxHelperThreadCount)", kMaxHelperThreadCount );
            t_threadState._helperScratchSlot = static_cast<int32>( assigned );
        }
        return getWorkerCount() + static_cast<uint32>( t_threadState._helperScratchSlot );
    }

    void TaskSubsystem::releaseCurrentThreadHelperSlot() const
    {
        if ( t_threadState._helperSlotOwnerID != _instanceID )
            return;
        t_threadState.releaseHelperSlot();
    }

    bool TaskSubsystem::isInParallelBody()
    {
        return t_threadState._parallelBodyDepth > 0;
    }

    bool TaskSubsystem::isOnPoolWorkerThread()
    {
        return t_currentWorkerIndex >= 0;
    }

    atomic<uint32>& TaskSubsystem::getWaiterWord( uint32 slotIndex )
    {
        const uint32 workerCount = getWorkerCount();
        if ( slotIndex < workerCount )
            return std::as_const( _listWorkerSlot )[slotIndex]->_park._word;
        const uint32 helperIndex = slotIndex - workerCount;
        SW_ASSERT( helperIndex < kMaxHelperThreadCount ); // 넘치는 슬롯은 `getOrCreateCurrentThreadScratchSlot` 이 나눠 주지 않는다
        return _arrHelperWaiter[helperIndex]._word;
    }

    // ------------------------------------------------------------------------------
    // 3) 태스크 만들기 · 의존성 · 제출
    // ------------------------------------------------------------------------------
    void TaskSubsystem::freeTaskNode( TaskNode* pNode )
    {
        // 한 번도 큐에 들어가지 않고 마지막 핸들이 놓였다 — 만들기만 하고 제출하지 않은 태스크다. 취소된 태스크처럼 완료 처리한다: 활성 수를 내리고
        // 부모 · 태스크 그룹 · 후속을 해제한다. 그러지 않으면 `waitAll` · 부모 · 후속이 영영 기다린다. `clear()` 뒤라면 그 수는 이미 0 으로 놓였으니
        // 건드리지 않는다.
        const bool bNeverScheduled = pNode->_bScheduled.load( std::memory_order_acquire ) == false;
        const bool bSameEpoch      = pNode->_clearEpoch == _clearEpoch.load( std::memory_order_acquire );
        if ( bNeverScheduled && bSameEpoch )
        {
            pNode->_bCancelled.store( true, std::memory_order_release );
            // 완료 처리가 이 노드의 참조를 잠깐 잡았다 놓을 수 있다(후속이 이 노드를 가리키지는 않는다). 풀로 돌리기 전에 한 번 더 잡아 둔다.
            pNode->_refCount.store( 1, std::memory_order_relaxed );
            releaseUnlaunchedGroup( pNode );
            completeTask( pNode );
            pNode->_refCount.store( 0, std::memory_order_relaxed );
        }
        _nodePool->free( pNode );
    }

    TaskNode* TaskSubsystem::createTaskNode( string_view name, TaskThreadAffinity affinity )
    {
        if ( _bInitialized.load( std::memory_order_acquire ) == false || _bStop.load( std::memory_order_relaxed ) )
        {
            SW_LOG_WARNING_ID( "Task.EmplaceRefused", "Cannot emplace task '%#' while TaskSubsystem is not initialized or stopping.", name );
            return nullptr;
        }

        TaskNode* pNode    = _nodePool->allocate();
        pNode->_clearEpoch = _clearEpoch.load( std::memory_order_acquire );
        pNode->_name.assign( name );
        pNode->_affinity = affinity;
        // 실행하는 스레드가 이 태그로 할당하게 만든 쪽의 태그를 담는다(워커에서 하는 로드가 Unknown 으로 새지 않게).
        if constexpr ( kMemoryTagScopesEnabled )
            pNode->_memoryTag = Memory::getCurrentMemoryTag();

        // 태스크 본문 안에서 만든 태스크는 그 본문의 자식이다. 부모는 자식이 모두 끝나야 완료된다.
        if ( t_pCurrentRunningTask != nullptr )
        {
            pNode->_pParent = t_pCurrentRunningTask;
            t_pCurrentRunningTask->_pendingChildren.fetch_add( 1, std::memory_order_relaxed );
            t_pCurrentRunningTask->retain();
        }

        _activeTaskCount.fetch_add( 1, std::memory_order_relaxed );
        return pNode;
    }

    TaskHandle TaskSubsystem::emplaceTask( string_view name, const TaskDelegate& delegate, TaskThreadAffinity affinity )
    {
        TaskNode* pNode = createTaskNode( name, affinity );
        if ( pNode == nullptr )
            return TaskHandle{};
        pNode->_callable = delegate;
        return TaskHandle{ pNode };
    }

    TaskHandle TaskSubsystem::emplaceTask( string_view name, const TaskArgsDelegate& delegate, TaskArgs args, TaskThreadAffinity affinity )
    {
        TaskNode* pNode = createTaskNode( name, affinity );
        if ( pNode == nullptr )
            return TaskHandle{};
        pNode->_callable = TaskNode::ArgsPayload{ delegate, std::move( args ) };
        return TaskHandle{ pNode };
    }

    TaskHandle TaskSubsystem::whenAll( vector_reference<const TaskHandle> listTask, const TaskDelegate& continuation, TaskThreadAffinity affinity )
    {
        TaskHandle nextTask = emplaceTask( "WhenAllContinuation", continuation, affinity );
        for ( const TaskHandle& task : listTask )
        {
            if ( task.isValid() )
            {
                // 후속은 방금 만든 노드라 사이클이 될 수 없다. 걸리지 않는 경우는 후속이 비었을 때(매니저가 멈추는 중 — 위에서 이미 알렸다)뿐이다.
                const bool bLinked = task.runBefore( nextTask );
                SW_LOG_ASSERT( bLinked || nextTask.isValid() == false, "whenAll: a fresh continuation cannot form a dependency cycle." );
            }
        }
        return nextTask;
    }

    TaskHandle TaskSubsystem::whenAny( vector_reference<const TaskHandle> listTask, const TaskDelegate& continuation, TaskThreadAffinity affinity )
    {
        TaskHandle nextTask = emplaceTask( "WhenAnyContinuation", continuation, affinity );
        if ( nextTask.isValid() == false )
            return nextTask; // 초기화 전이거나 멈추는 중이다(`createTaskNode` 가 알렸다) — 노드가 없으니 아래 의존 수를 적을 곳도 없다
        shared_ptr<atomic<bool>> firedFlag = sw::make_shared<atomic<bool>>( false );

        // 의존 수는 사용자의 submit() 분 1(만들 때 값)에, 트리거 분 1 을 첫 트리거를 만든 때에만 더한다. 트리거를 하나도 못 만들면(유효한 입력이 없거나 멈추는 중)
        // 더할 몫이 없어 제출만 기다린다 — 1 을 미리 더하면 후속이 영영 돌지 않고 `waitAll` · 종료가 멈춘다.
        bool bTriggerCreated = false;
        for ( const TaskHandle& task : listTask )
        {
            if ( task.isValid() )
            {
                TaskDelegate triggerDelegate = SW_DELEGATE_LAMBDA( TaskDelegate,
                                                                   [nextTask, firedFlag, this]()
                {
                    if ( firedFlag->exchange( true, std::memory_order_acq_rel ) == false )
                        resolveDependency( nextTask.getNode(), true );
                } );

                TaskHandle triggerTask = emplaceTask( "whenAny_Trigger", triggerDelegate );
                // 트리거 → 후속은 목록 간선이 아니다(후속을 한 번만 풀어야 한다). 사이클 검사가 보도록 숨은 후속 칸에 적는다 — 아래 `runBefore` 의 잠금이 공개한다.
                if ( triggerTask.isValid() )
                {
                    if ( bTriggerCreated == false )
                        nextTask.getNode()->_unresolvedDependencies.fetch_add( 1, std::memory_order_relaxed ); // 트리거 제출(아래)보다 먼저다. 후속은 아직 아무도 모른다
                    bTriggerCreated = true;
                    nextTask.getNode()->retain();
                    triggerTask.getNode()->_pAnyOfSuccessor = nextTask.getNode();
                }
                // 트리거는 방금 만든 노드라 사이클이 될 수 없다. 걸리지 않는 경우는 트리거가 비었을 때(매니저가 멈추는 중)뿐이다.
                const bool bLinked = task.runBefore( triggerTask );
                SW_LOG_ASSERT( bLinked || triggerTask.isValid() == false, "whenAny: a fresh trigger cannot form a dependency cycle." );
                triggerTask.submit();
            }
        }
        return nextTask;
    }

    void TaskSubsystem::resolveDependency( TaskNode* pNode, bool bWakeWorker, TaskNode** ppContinuation )
    {
        if ( pNode == nullptr )
            return;
        if ( pNode->_unresolvedDependencies.fetch_sub( 1, std::memory_order_acq_rel ) != 1 )
            return;

        // 병렬 그룹의 부모가 시작 조건(제출 + 선행)을 모두 채웠다 — 지금 티켓을 큐에 넣는다. 0 을 보는 스레드는 하나뿐이므로 여기서 꺼내도 안전하다.
        // 부모는 그룹이 끝나 의존 하나가 더 풀릴 때 큐로 가고, 거기서 제 실행 스레드(메인 지정이면 메인)에서 완료된다.
        if ( pNode->_bParallelGroupParent.load( std::memory_order_acquire ) )
        {
            const ParallelGroupLaunch launch = std::get<ParallelGroupLaunch>( pNode->_callable );
            pNode->_callable                 = std::monostate{};
            pNode->_bParallelGroupParent.store( false, std::memory_order_release );
            if ( pNode->_bCancelled.load( std::memory_order_acquire ) == false && launch._pGroup != nullptr )
            {
                launchParallelGroup( pNode, launch );
                return;
            }
            // 취소됐다 — 본문(청크)은 돌지 않는다. 그룹을 돌려주고 부모는 빈 본문으로 끝낸다.
            if ( launch._pGroup != nullptr )
                _nodePool->freeGroup( launch._pGroup );
        }
        scheduleReadyTask( pNode, bWakeWorker, ppContinuation );
    }

    void TaskSubsystem::submit( const TaskHandle& handle )
    {
        (void)releaseBuilderDependency( handle.getNode(), true );
    }

    bool TaskSubsystem::releaseBuilderDependency( TaskNode* pNode, bool bWakeWorker )
    {
        if ( pNode == nullptr )
            return false;
        // 제출은 노드마다 한 번이다. 두 번 내리면 선행 몫까지 내려 선행보다 먼저 돈다. 태스크 그룹 넣기(`addTask`)도 이 표시로 제출 뒤를 가린다.
        if ( pNode->_bSubmitted.exchange( true, std::memory_order_acq_rel ) )
        {
            SW_LOG_ERROR_ID( "Task.SubmittedTwice", "Task '%#' was already submitted - a task is submitted once, so the second submit was ignored.", pNode->_name.c_str() );
            return false;
        }
        resolveDependency( pNode, bWakeWorker );
        return true;
    }

    // ------------------------------------------------------------------------------
    // 4) 병렬 그룹 — 티켓 · 청크 · 조인
    // ------------------------------------------------------------------------------

    TaskHandle TaskSubsystem::emplaceParallelBlock( uint32 start, uint32 end, const ParallelBlockDelegate& delegate, TaskThreadAffinity affinity )
    {
        return emplaceParallelGroup( "ParallelBlockTask", start, end, &delegate, nullptr, affinity );
    }

    TaskHandle TaskSubsystem::emplaceParallelGroup( string_view name, uint32 start, uint32 end, const ParallelBlockDelegate* pBlockBody, const ParallelTaskDelegate* pIndexBody, TaskThreadAffinity affinity )
    {
        if ( end <= start )
            return emplaceTask( name, TaskDelegate{}, affinity );

        // 사용자에게 보이는 태스크는 부모 노드다. 핸들 · 태스크 그룹 · 후속 태스크 · 활성 수가 모두 이 노드 하나에 연결된다.
        TaskHandle parentTask = emplaceTask( name, TaskDelegate{}, affinity );
        if ( parentTask.isValid() == false )
            return parentTask;

        const ParallelSplit split = ParallelSplit::compute( end - start, MathUtil::max( getWorkerCount(), 1u ), false );

        ParallelGroup* pGroup = _nodePool->allocateGroup();
        pGroup->_blockBody    = pBlockBody != nullptr ? *pBlockBody : ParallelBlockDelegate{};
        pGroup->_indexBody    = pIndexBody != nullptr ? *pIndexBody : ParallelTaskDelegate{};
        // 블록 본문은 자기 사본을 가리킨다. 묶이지 않은 본문이면 null 로 두어, 청크 실행이 묶였는지를 청크마다 묻지 않게 한다.
        pGroup->_pBlockBody = pGroup->_blockBody.isBound() ? &pGroup->_blockBody : nullptr;
        split.applyTo( *pGroup, start, end );

        // 티켓은 부모가 실행될 때 큐에 넣는다(`launchParallelGroup`). 그래야 부모에 건 `runAfter` · 취소 · 실행 스레드 지정을 본문도 따른다.
        // 부모는 그룹이 끝나야 완료된다(그룹 = 부모의 자식 분 하나).
        TaskNode*    pParent     = parentTask.getNode();
        const uint32 ticketCount = MathUtil::max( split._ticketCount, 1u );
        pParent->_callable       = ParallelGroupLaunch{ pGroup, ticketCount };
        pParent->_bParallelGroupParent.store( true, std::memory_order_release );

        return parentTask;
    }

    ScopedParallelForWrapper::ScopedParallelForWrapper( ParallelForWrapFunction pWrapper )
        : _pPrevious{ std::exchange( t_threadState._pParallelForWrapper, pWrapper ) }
    {
    }

    ScopedParallelForWrapper::~ScopedParallelForWrapper()
    {
        t_threadState._pParallelForWrapper = _pPrevious;
    }

    void TaskSubsystem::parallelFor( TaskSubsystem* pTasks, uint32 count, const ParallelSchedule& schedule, const ParallelBlockDelegate& body )
    {
        if ( count == 0 || body.isBound() == false )
            return;
        const ParallelForWrapFunction pWrapper = t_threadState._pParallelForWrapper;
        if ( pWrapper != nullptr )
        {
            const ScopedParallelForWrapper direct{ nullptr }; // 훅이 감싼 본문으로 다시 부르는 호출은 아래로 간다
            pWrapper( pTasks, count, schedule, body );
            return;
        }
        // 풀이 없으면 이 스레드가 한 번에 돈다. 엔진 · 에디터 · 넷 키트가 저마다 감싸던 "관리자가 없으면 직렬" 을 여기 한 곳에 둔다.
        if ( pTasks == nullptr )
        {
            body( 0, count );
            return;
        }
        // 아래 실행은 모두 이 스레드의 우선순위를 읽어 티켓의 줄 · 본문의 우선순위로 쓴다 — 정한 값이 있으면 이 호출 동안만 갈아 끼운다.
        const ScopedRollback   priorityScope{ t_threadState._runningPriority, schedule._priority.value_or( t_threadState._runningPriority ) };
        const ParallelForSite* pSite = pTasks->_parallelForSiteTable.getOrCreate( schedule._location );
        if ( schedule._split == ParallelSchedule::Split::ByCost )
            pTasks->runByCost( count, body, schedule._clock, pSite );
        else
            pTasks->runBelowThreshold( count, schedule._serialThreshold, body, pSite );
    }

    void TaskSubsystem::runSerially( uint32 start, uint32 end, const ParallelBlockDelegate& body, const ParallelForSite* pSite )
    {
        const ScopedParallelTask bodyScope{ t_threadState._runningPriority };
        ParallelForSite::addChunks( pSite, true, 1 );
        body( start, end );
    }

    void TaskSubsystem::runBelowThreshold( uint32 count, uint32 serialThreshold, const ParallelBlockDelegate& body, const ParallelForSite* pSite )
    {
        // 임계값 아래이거나 워커가 없으면 이 스레드가 한 번에 실행한다. 나누는 비용이 일보다 크다.
        const uint32 workerCount  = getWorkerCount();
        const bool   bRunSerially = _bInitialized == false || workerCount == 0 || count < serialThreshold;
        if ( bRunSerially )
            runSerially( 0, count, body, pSite );
        else
            runParallelRange( 0, count, body, pSite );
    }

    void TaskSubsystem::runByCost( uint32 count, const ParallelBlockDelegate& body, ClockReference clock, const ParallelForSite* pSite )
    {
        if ( _bInitialized == false || getWorkerCount() == 0 )
        {
            runSerially( 0, count, body, pSite );
            return;
        }

        if ( count >= kParallelThresholdCount )
        {
            runParallelRange( 0, count, body, pSite );
            return;
        }

        uint32 done = 0;
        {
            ParallelForSite::addChunks( pSite, true, 1 ); // 비용을 재며 직접 도는 앞 구간 하나
            const ScopedParallelTask   bodyScope{ t_threadState._runningPriority };
            const MonotonicNanoseconds start = clock.now();
            uint32                     chunk = 1;
            while ( true )
            {
                const uint32 end = MathUtil::min( count, done + chunk );
                body( done, end );
                done = end;
                if ( done == count )
                    return;
                const Duration elapsed = clock.now() - start;
                if ( elapsed >= kCostProbe )
                {
                    const Duration estimateRest = elapsed * static_cast<int64>( count - done ) / static_cast<int64>( done );
                    if ( estimateRest < kSerialBudget )
                    {
                        body( done, count );
                        return;
                    }
                    break;
                }
                chunk *= 2;
            }
        }
        runParallelRange( done, count, body, pSite );
    }

    void TaskSubsystem::runParallelRange( uint32 start, uint32 end, const ParallelBlockDelegate& body, const ParallelForSite* pSite )
    {
        const uint32        workerCount = getWorkerCount();
        const Priority      priority    = t_threadState._runningPriority;
        const ParallelSplit split       = ParallelSplit::compute( end - start, workerCount, true );
        const uint32        ticketCount = limitTicketCount( priority, split._ticketCount );
        if ( ticketCount == 0 )
        {
            runSerially( start, end, body, pSite );
            return;
        }

        // 그룹은 풀에 있다 — 합류 뒤에도 큐에 남은 티켓이 참조를 쥔다(나오면 남은 청크가 없는 것을 보고 놓는다).
        ParallelGroup* pGroup = _nodePool->allocateGroup();
        split.applyTo( *pGroup, start, end );
        pGroup->_pBlockBody = &body;
        pGroup->_pSite      = pSite;
        pGroup->_priority   = priority;
        pGroup->_refCount.store( ticketCount + 1, std::memory_order_relaxed );
        pGroup->_join.addPending( split._chunkCount );

        // `waitAll` 에게는 그룹 하나가 태스크 하나다. 티켓마다 활성 수를 올리고 내리지 않는다.
        _activeTaskCount.fetch_add( 1, std::memory_order_relaxed );
        pushGroupTickets( pGroup, ticketCount );

        // 워커가 깨어나기를 기다리지 않는다. 이 스레드가 첫 청크부터 가져간다. 아무도 집지 않은 티켓은 기다리지 않는다(합류는 청크를 센다).
        runGroupChunks( pGroup, true );
        // 제 청크를 다 돌고도 남의 청크가 남았을 때만 합류 대기다 — 그때만 시계를 읽고 구간을 연다(곧 스핀 · 잠들 자리라 비용이 묻힌다).
        if ( pGroup->_join.getPending() > 0 )
        {
            const TaskProfileListener::Zone zone      = TaskProfileListener::beginZone( "parallelFor", TaskProfileListener::ZoneType::WaitJoin );
            const MonotonicNanoseconds      waitStart = MonotonicClock::now();
            // 합류는 남이 도는 청크만 기다린다. 큐의 일을 하나 집으면 그 일만큼 합류가 늦어진다(`waitForJoin`).
            waitForJoin( pGroup->_join );
            _joinWaitNanos.add( static_cast<uint64>( ( MonotonicClock::now() - waitStart ).toNanoseconds() ) );
            _joinWaitCount.add();
            TaskProfileListener::endZone( zone );
        }
        withdrawLocalTickets( pGroup, ticketCount );
        releaseGroupReference( pGroup );

        if ( _activeTaskCount.fetch_sub( 1, std::memory_order_acq_rel ) == 1 )
            _completionBroadcast.notifyAll();
    }

    TaskSubsystem::WaitStats TaskSubsystem::takeWaitStats()
    {
        WaitStats stats;
        stats._joinWaitCount = _joinWaitCount.take();
        stats._joinWaitNanos = _joinWaitNanos.take();
        stats._joinParkCount = _joinParkCount.take();
        stats._idleParkCount = _idleParkCount.take();

        stats._listParallelForSite = _parallelForSiteTable.take();
        return stats;
    }

    int64 TaskSubsystem::getWorkerIdleNanos( MonotonicNanoseconds now ) const
    {
        return ScopedWorkerIdle::decode( _idleClock.get(), now );
    }

    int64 TaskSubsystem::getWorkerIdleNanos( uint32 workerIndex, MonotonicNanoseconds now ) const
    {
        return ScopedWorkerIdle::decode( _listWorkerSlot[workerIndex]->_idleClock.get(), now );
    }

    void TaskSubsystem::pushGroupTickets( ParallelGroup* pGroup, uint32 ticketCount )
    {
        // 줄은 그룹을 만든 태스크의 우선순위다 — 백그라운드(Low) 태스크의 청크가 프레임 일(Normal) 사이에 끼거나, High 태스크의 청크가 Normal 뒤에 서지 않는다.
        const uintptr_t item     = TaskQueueItem::fromTicket( pGroup );
        const Priority  priority = pGroup->_priority;
        for ( uint32 index = 0; index < ticketCount; ++index )
        {
            if ( priority == Priority::High )
                _globalHighQueue.enqueue( item );
            else if ( priority == Priority::Low )
                _globalLowQueue.enqueue( item );
            else
                pushToNormalQueue( item );
        }
        // 티켓을 모두 넣은 뒤 한 번만 세대를 올리고, 티켓 수만큼만 깨운다.
        wakeSleepingWorkers( ticketCount );
    }

    void TaskSubsystem::runHighQueueBetweenChunks()
    {
        // 워커만 비운다 — 게임 · 렌더 스레드는 제 병렬 for 가 끝나야 프레임이 나아간다. High 줄에는 겹쳐 도는 물리 스텝의 Jolt 잡도 서서, 게임 스레드가 청크마다 그것을
        // 돌면 병렬로 넘어간 순간(항목 2048 개) 짧은 구간에 물리 시간이 섞인다(`GT.GPUScene.build.collect` 45 → 589 us, 최솟값 100 us).
        if ( t_currentWorkerIndex < 0 )
            return;
        // 빈 큐의 size 는 위치 두 개를 읽는 것이라 청크마다 확인해도 비용이 거의 없다.
        if ( _globalHighQueue.empty() || ScopedHelpDepth::canHelpQueuedItem() == false )
            return;
        uintptr_t item{ 0 };
        while ( _globalHighQueue.dequeue( item ) )
        {
            const ScopedHelpDepth helpScope;
            executeItem( item, 0 );
        }
    }

    uint32 TaskSubsystem::limitTicketCount( Priority priority, uint32 ticketCount ) const
    {
        // 워커의 Normal 티켓은 자기 데크에 서고 합류 뒤 스스로 거둔다(`withdrawLocalTickets`) — 쌓이지 않는다.
        if ( priority == Priority::Normal && t_currentWorkerIndex >= 0 )
            return ticketCount;
        uint32 queuedCount = 0;
        if ( priority == Priority::High )
            queuedCount = _globalHighQueue.size();
        else if ( priority == Priority::Low )
            queuedCount = _globalLowQueue.size();
        else
            queuedCount = _globalWorkerQueue.size();
        return queuedCount > getWorkerCount() * kMaxQueuedItemPerWorker ? 0 : ticketCount;
    }

    void TaskSubsystem::withdrawLocalTickets( ParallelGroup* pGroup, uint32 ticketCount )
    {
        const int32 workerID = t_currentWorkerIndex;
        if ( workerID < 0 || pGroup->_priority != Priority::Normal )
            return;
        // 데크는 LIFO 라 이 그룹의 남은 티켓이 맨 위에 있다. 다른 항목이 나오면(본문이 넣은 일) 되돌려 놓고 멈춘다.
        WorkerSlot&     localSlot  = *std::as_const( _listWorkerSlot )[static_cast<uint32>( workerID )];
        const uintptr_t ticketItem = TaskQueueItem::fromTicket( pGroup );
        for ( uint32 index = 0; index < ticketCount; ++index )
        {
            uintptr_t item{ 0 };
            if ( localSlot._queue.pop( item ) == false || item == 0 )
                return;
            if ( item != ticketItem )
            {
                pushToNormalQueue( item );
                wakeSleepingWorkers( 1 ); // 꺼낸 사이 큐를 훑고 잠든 워커가 있으면 이 항목을 놓쳤다
                return;
            }
            releaseGroupReference( pGroup );
        }
    }

    void TaskSubsystem::runGroupChunks( ParallelGroup* pGroup, bool bCaller )
    {
        const uint32 end       = pGroup->_rangeEnd;
        const uint32 chunkSize = pGroup->_chunkSize;
        // 늦게 나온 티켓 — 남은 청크가 없다. 본문(호출한 쪽의 델리게이트)은 이미 없을 수 있어 만지지 않는다.
        if ( pGroup->_nextChunkStart.load( std::memory_order_relaxed ) >= end )
            return;

        const ScopedParallelTask bodyScope{ pGroup->_priority };
        const ScopedMemoryTag    groupMemoryTag{ pGroup->_memoryTag };
        uint32                   finishedCount = 0;
        for ( ;; )
        {
            const uint64 reservedStart = pGroup->_nextChunkStart.fetch_add( chunkSize, std::memory_order_relaxed );
            if ( reservedStart >= end )
                break;
            const uint32 chunkStart = static_cast<uint32>( reservedStart );
            const uint32 chunkEnd   = MathUtil::min( chunkStart + chunkSize, end );
            if ( pGroup->_pBlockBody != nullptr )
            {
                ( *pGroup->_pBlockBody )( chunkStart, chunkEnd );
            }
            else if ( pGroup->_indexBody.isBound() )
            {
                for ( uint32 elementIndex = chunkStart; elementIndex < chunkEnd; ++elementIndex )
                {
                    pGroup->_indexBody( elementIndex );
                }
            }
            ++finishedCount;
            // High 큐는 청크 사이에 확인한다. 티켓을 가진 워커가 그룹을 다 실행할 때까지 렌더 스레드의 패스 기록을 세워 두면
            // 그 줄이 그대로 프레임 지연이 된다. 청크 하나(참여자당 4개)가 작으므로 기다리는 시간의 상한도 짧다. 남은 청크가 없으면 먼저 합류에 알린다.
            // High 그룹은 비우지 않는다 — 자기 티켓이 그 줄에 있어 같은 스레드가 제 티켓을 겹쳐 집고, 겹침이 티켓 수(워커 수)까지 자란다.
            if ( pGroup->_priority != Priority::High && pGroup->_nextChunkStart.load( std::memory_order_relaxed ) < end )
                runHighQueueBetweenChunks();
        }
        if ( finishedCount == 0 )
            return;
        // 합류에 알리기 전에 센다. 뒤에 세면 `parallelFor` 바로 뒤에 읽는 쪽이 워커의 몫을 놓친다.
        ParallelForSite::addChunks( pGroup->_pSite, bCaller, finishedCount );
        finishGroupChunks( pGroup, finishedCount );
    }

    void TaskSubsystem::finishGroupChunks( ParallelGroup* pGroup, uint32 chunkCount )
    {
        const uint64 joinBefore = pGroup->_join.finish( chunkCount );
        if ( JoinCounter::isLastFinish( joinBefore, chunkCount ) == false )
            return;

        // 이 스레드는 그룹의 참조를 쥐고 있다. 모든 청크가 끝났으므로 본문을 보는 스레드가 없다 — 부모가 완료되기 전에 본문을 놓는다(완료를 기다려 모듈을 내리는 쪽이 있다).
        pGroup->_blockBody = ParallelBlockDelegate{};
        pGroup->_indexBody = ParallelTaskDelegate{};
        TaskNode* pParent  = pGroup->_pParent;
        pGroup->_pParent   = nullptr;
        if ( pParent != nullptr )
        {
            if ( pParent->_pParentTaskGroup != nullptr )
                pParent->_pParentTaskGroup->removeReady( pGroup->_readyItem ); // 의존을 푼 뒤에는 부모가 끝나 태스크 그룹이 사라질 수 있다
            resolveDependency( pParent, true );
            pParent->release();
        }
        const uint32 waiterPlusOne = JoinCounter::getWaiterSlotPlusOne( joinBefore );
        if ( waiterPlusOne != 0 )
            unparkSlot( waiterPlusOne - 1 );
    }

    void TaskSubsystem::releaseGroupReference( ParallelGroup* pGroup )
    {
        if ( pGroup->_refCount.fetch_sub( 1, std::memory_order_acq_rel ) != 1 )
            return;
        // 부모가 남아 있으면 끝나지 못한 그룹이다(`clear` 가 티켓을 버렸다). 준비시키지 않고 참조만 놓는다.
        TaskNode* const pParent = pGroup->_pParent;
        if ( pParent != nullptr )
        {
            if ( pParent->_pParentTaskGroup != nullptr )
                pParent->_pParentTaskGroup->removeReady( pGroup->_readyItem ); // 돌려준 그룹을 태스크 그룹이 가리키지 않게 한다
            pParent->release();
        }
        _nodePool->freeGroup( pGroup );
    }

    void TaskSubsystem::launchParallelGroup( TaskNode* pParent, const ParallelGroupLaunch& launch )
    {
        ParallelGroup* pGroup = launch._pGroup;
        if ( pGroup == nullptr )
            return;
        // 그룹이 부모를 잡고(참조 하나), 부모는 그룹이 끝나야 준비된다(의존 하나 — 마지막 청크를 끝낸 스레드가 해제한다, `finishGroupChunks`).
        pParent->retain();
        pParent->_unresolvedDependencies.fetch_add( 1, std::memory_order_acq_rel );
        pGroup->_pParent  = pParent;
        pGroup->_priority = pParent->_priority;
        pGroup->_refCount.store( launch._ticketCount, std::memory_order_relaxed );
        pGroup->_join.addPending( pGroup->_chunkCount );
        if ( pParent->_pParentTaskGroup != nullptr )
            pParent->_pParentTaskGroup->addReady( pGroup->_readyItem );
        pushGroupTickets( pGroup, launch._ticketCount );
    }

    void TaskSubsystem::releaseUnlaunchedGroup( TaskNode* pNode )
    {
        if ( pNode->_bParallelGroupParent.exchange( false, std::memory_order_acq_rel ) == false )
            return;
        ParallelGroup* pGroup = std::get<ParallelGroupLaunch>( pNode->_callable )._pGroup;
        pNode->_callable      = std::monostate{};
        if ( pGroup != nullptr )
            _nodePool->freeGroup( pGroup );
    }

    void TaskSubsystem::runGroupTicket( ParallelGroup* pGroup )
    {
        runGroupChunks( pGroup, false );
        releaseGroupReference( pGroup );
    }

    // ------------------------------------------------------------------------------
    // 5) 태스크 그룹
    // ------------------------------------------------------------------------------
#if !defined( SW_SHIPPING )
    Subscription TaskProfileListener::bind( const TaskProfileListener* pListener )
    {
        return s_profileListenerTarget.rebind( pListener );
    }

    TaskProfileListener::Zone TaskProfileListener::beginZone( const utf8* pName, ZoneType type )
    {
        const TaskProfileListener* pListener = s_profileListenerTarget.get();
        if ( pListener == nullptr || pName[0] == '\0' )
            return {};
        Zone zone       = pListener->_pBeginZone( pName, type );
        zone._pListener = pListener;
        return zone;
    }

    void TaskProfileListener::endZone( const Zone& zone )
    {
        if ( zone._pContext != nullptr )
            zone._pListener->_pEndZone( zone );
    }
#endif

    TaskGroupHandle TaskSubsystem::createTaskGroup( string_view debugName )
    {
        // 풀에서 가져온다. 프레임마다 레벨 수만큼 만드는 곳이라 힙을 쓰면 그 수만큼 할당과 해제가 반복된다(churn).
        TaskGroup* pTaskGroup = _nodePool->allocateTaskGroup();
        pTaskGroup->_name.assign( debugName );
        return TaskGroupHandle{ pTaskGroup };
    }

    void TaskSubsystem::waitTaskGroup( const TaskGroupHandle& taskGroup, const string_view owner )
    {
        waitTaskGroupReporting( taskGroup, owner, true );
    }

    void TaskSubsystem::joinTaskGroup( const TaskGroupHandle& taskGroup, const string_view owner )
    {
        waitTaskGroupReporting( taskGroup, owner, false );
    }

    void TaskSubsystem::waitTaskGroupReporting( const TaskGroupHandle& taskGroup, const string_view owner, const bool bHelpLowQueue )
    {
        if ( taskGroup._pNode == nullptr )
            return;
        // 대기자 칸(`JoinCounter`)에 적지 않고 브로드캐스트로 잔다. 진단 간격마다 깨어야 하고, 같은 태스크 그룹을 둘이 기다릴 수 있다. 태스크 그룹 완료는 늘 브로드캐스트를 보낸다.
        const JoinCounter& join       = taskGroup._pNode->_join;
        TaskGroup* const   pTaskGroup = taskGroup._pNode;
        // 이미 끝난 태스크 그룹은 구간을 열지 않는다. 배포는 남은 수를 읽지도 않는다(`kCompiled`).
        const TaskProfileListener::Zone zone = ( TaskProfileListener::kCompiled && join.getPending() > 0 )
                                                 ? TaskProfileListener::beginZone( pTaskGroup->_name.c_str(), TaskProfileListener::ZoneType::WaitTaskGroup )
                                                 : TaskProfileListener::Zone{};
        (void)waitWithProgressReport( owner, nullptr, pTaskGroup, bHelpLowQueue, [&join]
        { return join.getPending(); }, [this, pTaskGroup]
        { return _nodePool->describeFirstUnfinished( pTaskGroup ); } ); // 기한이 없으면 남은 수가 0 이 될 때만 돌아온다
        TaskProfileListener::endZone( zone );
    }

    bool TaskSubsystem::isTaskGroupComplete( const TaskGroupHandle& taskGroup ) const
    {
        return taskGroup._pNode == nullptr || taskGroup._pNode->_join.getPending() == 0;
    }

    void TaskSubsystem::addToTaskGroup( TaskGroupHandle& inoutTaskGroup, const TaskHandle& task, const string_view taskGroupName )
    {
        if ( inoutTaskGroup.isValid() == false )
            inoutTaskGroup = createTaskGroup( taskGroupName );
        inoutTaskGroup.addTask( task );
    }

    TaskHandle TaskSubsystem::launchBackground( TaskGroupHandle& inoutTaskGroup, string_view name, const TaskDelegate& delegate )
    {
        return submitBackground( inoutTaskGroup, name, emplaceTask( name, delegate ) );
    }

    TaskHandle TaskSubsystem::launchBackground( TaskGroupHandle& inoutTaskGroup, string_view name, const TaskArgsDelegate& delegate, TaskArgs args )
    {
        return submitBackground( inoutTaskGroup, name, emplaceTask( name, delegate, std::move( args ) ) );
    }

    TaskHandle TaskSubsystem::submitBackground( TaskGroupHandle& inoutTaskGroup, string_view name, TaskHandle task )
    {
        if ( task.isValid() == false )
            return task;
        task.setPriority( Priority::Low );
        addToTaskGroup( inoutTaskGroup, task, name ); // 제출 전에 넣는다
        submit( task );
        return task;
    }

    uint32 TaskSubsystem::getTaskGroupPendingCount( const TaskGroupHandle& taskGroup ) const
    {
        return taskGroup._pNode == nullptr ? 0u : taskGroup._pNode->_join.getPending();
    }

    // ------------------------------------------------------------------------------
    // 6) 기다리기 — 다른 일을 돕다가 자기 워드에서 잠들기, 브로드캐스트, 메인 스레드 깨우기
    // ------------------------------------------------------------------------------
    bool TaskSubsystem::helpOrSpin( WaitSpinState& inoutState, const bool bHelpLowQueue )
    {
        if ( isMainThread() )
            dispatchMainThreadTasks();

        // 세대를 먼저 읽고 큐를 본다(워커 루프와 같은 순서). 읽은 뒤에 들어온 일은 세대를 바꿔 다음 걸음이 보고, 읽기 전에 들어온 일은 바로 아래에서 본다.
        const uint32 jobEpoch      = _jobEpoch.load( std::memory_order_acquire );
        const bool   bQueueChanged = inoutState._bQueueCheckDue || jobEpoch != inoutState._observedJobEpoch;
        if ( bQueueChanged )
        {
            inoutState._observedJobEpoch = jobEpoch;
            inoutState._bQueueCheckDue   = false;
            const bool bExecuted         = tryHelpTaskGroup( inoutState._pTaskGroup ) || ( inoutState._bHelpsQueue && tryHelpAndExecute( bHelpLowQueue ) );
            if ( bExecuted )
            {
                // 같은 세대에 일이 더 남았을 수 있다(배치 하나에 세대는 한 번 오른다). 다음 걸음도 큐를 본다.
                inoutState._spinCount      = 0;
                inoutState._bQueueCheckDue = true;
                return true;
            }
        }

        if ( inoutState._spinCount < kIdleSpinCount )
        {
            ThreadUtil::pauseCPU();
            ++inoutState._spinCount;
            return true;
        }

        inoutState._spinCount      = 0;
        inoutState._bQueueCheckDue = true; // 잠들었다 깨면 무엇이 바뀌었는지 모른다 — 첫 걸음에 큐를 본다
        return false;
    }

    void TaskSubsystem::waitForJoin( JoinCounter& join )
    {
        // 남은 청크는 모두 다른 스레드가 이미 돌고 있어 큐의 일을 도와도 합류가 빨라지지 않는다. 워커는 놀지 않으려고 돕지만, 게임 · 렌더 · 로더 스레드가 긴 일(물리 스텝의
        // Jolt 잡 · 오디오 렌더)을 집으면 그 일이 프레임에 그대로 얹힌다. 청크 안의 대기(`waitTaskGroup`)는 그 청크를 도는 스레드가 스스로 돕는다.
        WaitSpinState spinState{};
        spinState._bHelpsQueue = t_currentWorkerIndex >= 0;
        while ( join.getPending() > 0 )
        {
            if ( helpOrSpin( spinState, false ) == false )
                parkOnJoin( join );
        }
    }

    void TaskSubsystem::waitAll( const string_view owner )
    {
        (void)waitAllInternal( owner, nullptr ); // 기한이 없으면 남은 태스크가 0 이 될 때만 돌아온다
    }

    bool TaskSubsystem::waitAll( const string_view owner, const Deadline& deadline )
    {
        return waitAllInternal( owner, &deadline );
    }

    bool TaskSubsystem::waitAllInternal( const string_view owner, const Deadline* pDeadline )
    {
        // 대상이 전체라 대기자 하나를 적어 둘 곳이 없다. 브로드캐스트를 기다리며 잠든다(활성 수 0 · 메인 작업 · clear 가 알린다).
        return waitWithProgressReport( owner, pDeadline, nullptr, true, [this]
        { return _activeTaskCount.load( std::memory_order_seq_cst ); }, [this]
        { return describeUnfinishedTask(); } );
    }

    template <typename FnPendingCount, typename FnDescribe>
    bool TaskSubsystem::waitWithProgressReport( const string_view owner, const Deadline* pDeadline, TaskGroup* const pTaskGroup, const bool bHelpLowQueue, FnPendingCount&& pendingCount, FnDescribe&& describeUnfinished )
    {
        Stopwatch     reportWatch;
        WaitSpinState spinState{};
        // 게임 · 렌더 · 로더 스레드는 기다리는 태스크 그룹의 일만 대신 돈다(언리얼 TaskGraph 의 이름 붙은 스레드도 워커의 일을 집지 않는다). 남의 일을 집으면 그 길이가 프레임에
        // 얹힌다. 워커는 남의 일도 돕는다 — 모든 워커가 대기에 들면 그룹이 기다리는 자식 · 선행을 돌릴 스레드가 없다. `waitAll` 은 모든 태스크가 제 일이다.
        spinState._pTaskGroup  = pTaskGroup;
        spinState._bHelpsQueue = pTaskGroup == nullptr || t_currentWorkerIndex >= 0;
        while ( pendingCount() > 0 )
        {
            if ( pDeadline != nullptr && pDeadline->isExpired() )
                return false;
            if ( helpOrSpin( spinState, bHelpLowQueue ) )
                continue;
            const Duration elapsed = reportWatch.getElapsed();
            if ( elapsed >= kTaskGroupWaitReport )
            {
                // 진행 알림이다(정보) — 판정이 아니다. 고정 벽시계로 오류를 내면 느린 구성 · 부하에서 제때 끝난 긴 일(Debug 의 메시 LOD 짓기)도 실패가 됐다. 멈춤 판정은
                // 기계 배율을 읽는 행 감시(`AutomationHangWatchdog`, `gv_scenarioWallScale`) 하나다 — 언리얼도 대기가 아니라 `FThreadHeartBeat`(HangDuration 배율)가 판정한다.
                SW_LOG_INFO_ID( "TaskSubsystem.StillWaitingTaskAfter", "%#: still waiting for %# task(s) after %# ms (first unfinished: '%#')", owner, pendingCount(), kTaskGroupWaitReport.toMilliseconds(),
                                describeUnfinished() );
                reportWatch = Stopwatch{};
                continue;
            }
            // 진단 주기와 기한 가운데 이른 쪽에 깬다.
            Duration parkTime = kTaskGroupWaitReport - elapsed;
            if ( pDeadline != nullptr && pDeadline->getRemaining() < parkTime )
                parkTime = pDeadline->getRemaining();
            // 1 ms 아래로 내리지 않는다 — `commitWait` 은 0 을 무제한으로 읽어 진단 · 기한을 지나쳐 잠든다.
            const uint32 parkMilli = static_cast<uint32>( MathUtil::max( parkTime.toWaitMilliseconds(), 1 ) );
            parkOnBroadcast( [&pendingCount]
            { return pendingCount() > 0; }, parkMilli, bHelpLowQueue );
        }
        return true;
    }

    template <typename FnPending>
    void TaskSubsystem::parkOnBroadcast( FnPending&& isPending, const uint32 timeoutMilli, const bool bHelpLowQueue )
    {
        const uint32 epoch       = _completionBroadcast.prepareWait();
        const int32  workerIndex = t_currentWorkerIndex;
        // 돕기 상한에 닿은 워커는 큐를 보지 않고 자는 워커로도 세지 않는다(`parkOnJoin` 의 유휴 비트와 같은 규칙) — 세면 넣는 쪽의 깨우기를 돕지 않을 이 스레드가 받는다.
        const bool bHelpsQueue = workerIndex >= 0 && ScopedHelpDepth::canHelpQueuedItem();
        if ( bHelpsQueue )
        {
            // 순서는 `parkOnJoin` 의 유휴 비트와 같다(수 올리기 → 큐 다시 보기). 넣는 쪽의 "넣기 → 세대 올리기 → 수 보기" 와 짝이라 둘 중 하나는 상대를 본다.
            _broadcastParkedWorkerCount.fetch_add( 1, std::memory_order_seq_cst );
            std::atomic_thread_fence( std::memory_order_seq_cst );
            uintptr_t item{ 0 };
            if ( tryTakeItem( workerIndex, bHelpLowQueue, item ) )
            {
                _broadcastParkedWorkerCount.fetch_sub( 1, std::memory_order_seq_cst );
                _completionBroadcast.cancelWait();
                const ScopedHelpDepth helpScope; // 기다리며 돕기다(`parkOnJoin` 과 같은 깊이 셈 · 후속 이어 실행 없음)
                executeItem( item, 0 );
                return;
            }
        }
        if ( isPending() )
        {
            ScopedWorkerIdle idle{ *this, workerIndex };
            idle.begin();
            _completionBroadcast.commitWait( epoch, timeoutMilli );
        }
        else
        {
            _completionBroadcast.cancelWait();
        }
        if ( bHelpsQueue )
            _broadcastParkedWorkerCount.fetch_sub( 1, std::memory_order_seq_cst );
    }

    string TaskSubsystem::describeUnfinishedTask()
    {
        return _nodePool->describeFirstUnfinished( nullptr );
    }

    void TaskSubsystem::parkOnJoin( JoinCounter& join )
    {
        const uint32    slotIndex = getOrCreateCurrentThreadScratchSlot();
        atomic<uint32>& word      = getWaiterWord( slotIndex );
        // 등록하기 전에 읽는다. 등록한 뒤에 온 깨우기는 워드를 바꾸므로 아래 wait 가 바로 돌아온다.
        const uint32 observed = word.load( std::memory_order_acquire );

        switch ( join.tryRegisterWaiter( slotIndex + 1 ) )
        {
            case JoinCounter::RegistrationResult::AlreadyDone:
            {
                return;
            }
            case JoinCounter::RegistrationResult::Busy:
            {
                // 같은 것을 두 번째로 기다린다. 드문 경우다. 브로드캐스트를 기다리며 잠들되 짧게 끊어 폴링한다(완료되면 브로드캐스트도 보낸다).
                parkOnBroadcast( [&join]
                { return join.getPending() > 0; }, kSecondWaiterPollMilli, false );
                return;
            }
            case JoinCounter::RegistrationResult::Registered:
            {
                break;
            }
        }

        const bool bMainThread = isMainThread();
        if ( bMainThread )
        {
            // 메인 작업을 넣는 쪽이 이 값을 보고 깨운다. 적은 뒤에 큐를 다시 확인해야 그 사이에 들어온 작업을 놓치지 않는다.
            _mainThreadParkedSlot.store( static_cast<int32>( slotIndex ), std::memory_order_seq_cst );
            std::atomic_thread_fence( std::memory_order_seq_cst );
            if ( _queueMainThread.empty() == false )
            {
                _mainThreadParkedSlot.store( constant::InvalidIndex::kInt32, std::memory_order_seq_cst );
                return;
            }
        }

        // 합류로 잠드는 워커도 유휴 마스크에 올린다 — 올리지 않으면 모든 워커가 합류로 잠든 뒤 워커 밖에서 넣은 일(그 합류가 기다리는 일일 수 있다)이
        // 큐에 남아 교착한다(감사 C-3, 워커 1 개 구성에서 닿기 쉽다). 깨운 쪽은 비트를 내리고 워드를 바꾼다 → 돌아가 `waitForJoin` 이 돕는다. 순서는
        // `workerLoop` 의 잠들기와 같다(워드 읽기 → 비트 올리기 → 큐 다시 보기). UE Tasks 의 기다리는 워커가 유휴 워커와 같은 대기 큐에 서는 자리.
        // 돕기 상한에 닿은 워커는 유휴 마스크에 오르지 않는다. 올라가면 큐에 넣는 쪽의 깨우기를 돕지 않을 이 스레드가 받아, 그 일을 돌릴 유휴 워커가 깨지 않는다.
        const int32  workerIndex = t_currentWorkerIndex;
        const uint64 idleBit     = workerIndex >= 0 && ScopedHelpDepth::canHelpQueuedItem() ? static_cast<uint64>( 1 ) << static_cast<uint32>( workerIndex ) : 0;
        if ( idleBit != 0 )
        {
            _idleWorkerMask.fetch_or( idleBit, std::memory_order_seq_cst );
            std::atomic_thread_fence( std::memory_order_seq_cst );
            uintptr_t item{ 0 };
            if ( tryTakeItem( workerIndex, false, item ) )
            {
                _idleWorkerMask.fetch_and( ~idleBit, std::memory_order_seq_cst );
                const ScopedHelpDepth helpScope;
                executeItem( item, 0 );
                return;
            }
        }

        _joinParkCount.add();
        {
            ScopedWorkerIdle idle{ *this, workerIndex };
            idle.begin();
            Futex::wait( word, observed );
        }

        if ( idleBit != 0 )
            _idleWorkerMask.fetch_and( ~idleBit, std::memory_order_seq_cst ); // 합류가 끝나 깨었으면 비트가 아직 켜져 있다
        if ( bMainThread )
            _mainThreadParkedSlot.store( constant::InvalidIndex::kInt32, std::memory_order_seq_cst );
    }

    void TaskSubsystem::wakeParkedMainThread()
    {
        std::atomic_thread_fence( std::memory_order_seq_cst );
        const int32 parkedSlot = _mainThreadParkedSlot.load( std::memory_order_seq_cst );
        if ( parkedSlot >= 0 )
            unparkSlot( static_cast<uint32>( parkedSlot ) );
        // 메인이 브로드캐스트(`waitAll`)를 기다리며 잠들어 있을 수도 있다.
        _completionBroadcast.notifyAll();
    }

    void TaskSubsystem::unparkSlot( uint32 slotIndex )
    {
        atomic<uint32>& word = getWaiterWord( slotIndex );
        word.fetch_add( 1, std::memory_order_release );
        Futex::wakeOne( word );
    }

    // ------------------------------------------------------------------------------
    // 7) 실행 — 메인 큐 · 항목 · 태스크 · 완료
    // ------------------------------------------------------------------------------
    void TaskSubsystem::dispatchMainThreadTasks()
    {
        ensureMainThread();

        TaskNode* pNode{ nullptr };
        while ( _queueMainThread.dequeue( pNode ) )
        {
            if ( pNode == nullptr )
                continue;
            // 돕기 상한에서도 돌린다. 메인 전용 작업은 메인만 돌릴 수 있어, 미루면 그 작업을 기다리는 합류와 메인이 서로를 기다린다.
            const ScopedHelpDepth helpScope;
            executeTask( pNode, 0 );
        }
    }

    void TaskSubsystem::executeItem( uintptr_t item, uint32 continuationBudget )
    {
        if ( item == 0 )
            return;
        if ( TaskQueueItem::isTicket( item ) )
        {
            runGroupTicket( TaskQueueItem::toGroup( item ) );
            return;
        }
        TaskNode* const pNode = TaskQueueItem::toNode( item );
        if ( pNode->_bClaimed.exchange( true, std::memory_order_acq_rel ) )
        {
            pNode->release(); // 태스크 그룹을 기다리던 스레드가 먼저 돌렸다 — 큐의 참조만 놓는다
            return;
        }
        if ( pNode->_pParentTaskGroup != nullptr )
            pNode->_pParentTaskGroup->removeReady( pNode->_readyItem );
        executeTask( pNode, continuationBudget );
    }

    void TaskSubsystem::executeTask( TaskNode* pNode, uint32 continuationBudget )
    {
        // 이어 실행은 재귀가 아니라 이 루프로 돈다. 사슬이 길어도 스택이 쌓이지 않는다.
        while ( pNode != nullptr )
        {
            if ( pNode->_bCancelled.load( std::memory_order_acquire ) == false )
            {
                // 끝나면 "지금 실행 중인 태스크" 를 되돌린다 — 남겨 두면 끝난 태스크가 이 스레드의 현재 태스크로 남아 뒤에 만드는 태스크가 그
                // 자식이 된다(영영 끝나지 않는다).
                TaskNode* pPreviousRunningTask  = t_pCurrentRunningTask;
                t_pCurrentRunningTask           = pNode;
                const Priority previousPriority = t_threadState._runningPriority;
                t_threadState._runningPriority  = pNode->_priority; // 본문 안의 `parallelFor` 이 물려받는다
                const ScopedMemoryTag           taskMemoryTag{ pNode->_memoryTag };
                const TaskProfileListener::Zone zone = TaskProfileListener::beginZone( pNode->_name.c_str(), TaskProfileListener::ZoneType::Execute );

                BLOCK( "Execute Task Delegate" )
                {
                    TaskExecutionVisitor visitor{};
                    std::visit( visitor, pNode->_callable );
                }

                TaskProfileListener::endZone( zone );
                t_threadState._runningPriority = previousPriority;
                t_pCurrentRunningTask          = pPreviousRunningTask;
            }

            // 본문 분(1)을 차감한다. 0 이 되면 자식도 모두 끝난 것이고, 아니면 마지막 자식이 완료를 처리한다.
            TaskNode* pContinuation{ nullptr };
            if ( pNode->_pendingChildren.fetch_sub( 1, std::memory_order_acq_rel ) == 1 )
                completeTask( pNode, continuationBudget > 0 ? &pContinuation : nullptr );

            pNode->release(); // 큐가 잡고 있던 참조를 놓는다
            pNode = pContinuation;
            if ( pNode != nullptr )
                --continuationBudget;
        }
    }

    void TaskSubsystem::completeTask( TaskNode* pNode, TaskNode** ppContinuation )
    {
        // 활성 수는 태스크 그룹 · 부모보다 먼저 내린다. 맨 끝(후속 트리거 뒤)에서 내리면 `waitTaskGroup` 가 태스크 그룹 완료 통지를 받고
        // 돌아온 순간에도 이 태스크는 아직 활성으로 세어져 있다. 그 직후 `clear()` 가 수를 0 으로 놓으면 뒤늦은 fetch_sub 가
        // 0xFFFFFFFF 로 돌아가 이후의 `waitAll` 이 영원히 기다린다(스케줄링에 따라 CTest 아래에서만 드러난다). 후속 태스크는 만들 때
        // 이미 세어져 있으므로 여기서 내려도 `waitAll` 이 일찍 돌아오지 않는다.
        //
        // 마지막 자식이 끝나면 부모도 끝난다. 부모 사슬은 재귀하지 않고 두 번 훑는다 — 본문에서 다음 태스크를 자식으로 만드는 사슬은 깊이에 끝이 없어,
        // 재귀하면 맨 끝 자식의 완료가 깊이만큼 스택을 쌓는다(`executeTask` 의 이어 실행을 루프로 도는 것과 같은 까닭).
        TaskNode* pLastCompleted = pNode;
        BLOCK( "Count Completed Ancestors" )
        {
            // 끝나는 조상마다 활성 수를 먼저 내린다(위 까닭 — 어느 태스크 그룹의 완료 통지보다도 앞선다).
            for ( TaskNode* pCompleted = pNode; pCompleted != nullptr; )
            {
                if ( _activeTaskCount.fetch_sub( 1, std::memory_order_acq_rel ) == 1 )
                    _completionBroadcast.notifyAll();
                pLastCompleted                = pCompleted;
                TaskNode* const pParent       = pCompleted->_pParent;
                const bool      bParentIsDone = pParent != nullptr && pParent->_pendingChildren.fetch_sub( 1, std::memory_order_acq_rel ) == 1;
                pCompleted                    = bParentIsDone ? pParent : nullptr;
            }
        }

        // 자식부터 조상 차례로 태스크 그룹 · 후속을 처리한다. 이어 실행 칸은 맨 처음 태스크의 후속만 받는다(조상의 후속은 큐로 간다).
        TaskNode** ppReadySlot = ppContinuation;
        for ( TaskNode* pCompleted = pNode; pCompleted != nullptr; )
        {
            TaskNode* const pParent       = pCompleted->_pParent;
            const bool      bParentIsDone = pCompleted != pLastCompleted; // 위에서 함께 끝난 것으로 센 부모다
            pCompleted->_pParent          = nullptr;

            BLOCK( "Update TaskGroup" )
            {
                TaskGroup* pTaskGroup         = pCompleted->_pParentTaskGroup;
                pCompleted->_pParentTaskGroup = nullptr;
                if ( pTaskGroup != nullptr && JoinCounter::isLastFinish( pTaskGroup->_join.finish( 1 ), 1 ) )
                {
                    // 마지막 태스크가 끝났다. 대기자를 브로드캐스트로 깨우고(`waitTaskGroupReporting` 은 대기자 칸을 쓰지 않는다), addTask 에서 잡은 자기 참조를 놓는다.
                    _completionBroadcast.notifyAll();
                    pTaskGroup->release();
                }
            }

            BLOCK( "Trigger Successors and Cleanup" )
            {
                // 목록을 닫고 해제한다. 닫은 뒤에 `runBefore` 로 붙으려는 후속은 "이미 끝났다" 를 듣고 스스로 의존을 되돌린다(`tryPushBack`).
                // 닫지 않고 훑으면 그 사이에 붙은 후속이 영영 풀리지 않거나 너무 일찍 돈다.
                // 이어 실행할 칸이 있으면 처음 준비된 후속 하나가 그 칸으로 가고, 나머지는 평소처럼 큐(워커면 제 데크)에 들어가 다른 워커가 훔친다.
                pCompleted->_successors.closeAndForEach( [this, ppReadySlot]( TaskNode* pSuccessor )
                {
                    resolveDependency( pSuccessor, true, ppReadySlot );
                } );

                pCompleted->_callable = std::monostate{};
            }

            // 부모 참조는 자식이 쥐고 있었다. 함께 끝난 부모는 그 완료 처리를 마친 뒤에(다음 바퀴 끝에서), 자식이 더 남은 부모는 지금 놓는다.
            if ( pCompleted != pNode )
                pCompleted->release();
            if ( pParent != nullptr && bParentIsDone == false )
                pParent->release();
            pCompleted  = bParentIsDone ? pParent : nullptr;
            ppReadySlot = nullptr;
        }
    }

    // ------------------------------------------------------------------------------
    // 8) 큐와 워커 — 우선순위 큐 · 훔치기 · 깨우기 · 워커 루프
    // ------------------------------------------------------------------------------
    void TaskSubsystem::pushToNormalQueue( uintptr_t item )
    {
        // 워커는 자기 데크(LIFO 라 방금 만든 것이 캐시에 남아 있다)에, 바깥 스레드(게임 · 렌더)는 전역 큐에 넣는다.
        // 데크가 가득 차면 전역 큐로 넘긴다. 전역 큐는 링이 차면 넘침 목록이 받아 넣는 쪽이 기다리지 않는다(`QueueFullPolicy::Overflow`) —
        // 예전에는 가득 찬 큐 앞에서 워커가 그 자리 실행(겹침 상한 16)을, 바깥 스레드는 깨우고 양보하는 바쁜 대기를 했다.
        const int32 workerID = t_currentWorkerIndex;
        if ( workerID >= 0 )
        {
            WorkerSlot& localSlot = *std::as_const( _listWorkerSlot )[static_cast<uint32>( workerID )];
            if ( localSlot._queue.push( item ) )
                return;
        }
        _globalWorkerQueue.enqueue( item );
    }

    bool TaskSubsystem::tryTakeItem( int32 workerID, const bool bTakeLowQueue, uintptr_t& outItem )
    {
        outItem                  = 0;
        const uint32 workerCount = getWorkerCount();
        if ( workerCount == 0 )
            return false;

        // 큐 순서: High -> 내 데크 -> Normal 전역 -> 훔치기 -> Low. 빈 큐의 dequeue 는 시퀀스 하나를 읽는 것이라
        // High 를 매번 먼저 확인해도 비용이 거의 없다.
        if ( _globalHighQueue.dequeue( outItem ) && outItem != 0 )
            return true;

        WorkerSlot* const pLocalSlot   = workerID >= 0 ? std::as_const( _listWorkerSlot )[static_cast<uint32>( workerID )].get() : nullptr;
        const bool        bPoppedLocal = pLocalSlot != nullptr && pLocalSlot->_queue.pop( outItem );
        if ( bPoppedLocal && outItem != 0 )
            return true;

        if ( _globalWorkerQueue.dequeue( outItem ) && outItem != 0 )
            return true;

        if ( pLocalSlot != nullptr )
        {
            // 마지막으로 훔친 곳부터 본다. 일을 쏟아내는 워커는 한동안 같은 워커다(Taskflow `_explore_task` 의 sticky victim).
            const uint32 selfID          = static_cast<uint32>( workerID );
            const uint32 lastVictim      = pLocalSlot->_lastStealVictim;
            const bool   bLastVictimGave = lastVictim != selfID && std::as_const( _listWorkerSlot )[lastVictim]->_queue.steal( outItem );
            if ( bLastVictimGave && outItem != 0 )
                return true;
            // 실패하면 워커마다 다른 난수 자리에서 한 바퀴를 돈다. 모두 같은 순서로 돌면 깨어난 워커들이 같은 데크의 top 에 CAS 를 겨룬다.
            // 한 바퀴를 다 도는 것은 그대로다. 잠들기 직전의 재확인이 모든 데크를 봐야 넣은 일이 잠든 워커 뒤에 남지 않는다.
            pLocalSlot->_stealRandomState = DeterministicRandom32::step( pLocalSlot->_stealRandomState );
            uint32 targetID               = pLocalSlot->_stealRandomState % workerCount;
            for ( uint32 step = 0; step < workerCount; ++step )
            {
                const bool bNewVictim  = targetID != selfID && targetID != lastVictim;
                const bool bVictimGave = bNewVictim && std::as_const( _listWorkerSlot )[targetID]->_queue.steal( outItem );
                if ( bVictimGave && outItem != 0 )
                {
                    pLocalSlot->_lastStealVictim = targetID;
                    return true;
                }
                targetID = targetID + 1 == workerCount ? 0 : targetID + 1;
            }
        }
        else
        {
            // 바깥 스레드(메인 · 렌더 · 로더)는 몇 안 되므로 처음부터 모두 돈다.
            for ( uint32 targetID = 0; targetID < workerCount; ++targetID )
            {
                if ( std::as_const( _listWorkerSlot )[targetID]->_queue.steal( outItem ) && outItem != 0 )
                    return true;
            }
        }

        const bool bLowQueueItemTaken = bTakeLowQueue && _globalLowQueue.dequeue( outItem ) && outItem != 0;
        if ( bLowQueueItemTaken )
            return true;

        outItem = 0;
        return false;
    }

    bool TaskSubsystem::tryHelpAndExecute( const bool bHelpLowQueue )
    {
        uintptr_t item{ 0 };
        if ( ScopedHelpDepth::canHelpQueuedItem() == false || tryTakeItem( t_currentWorkerIndex, bHelpLowQueue, item ) == false )
            return false;
        const ScopedHelpDepth helpScope;
        executeItem( item, 0 );
        return true;
    }

    bool TaskSubsystem::tryHelpTaskGroup( TaskGroup* const pTaskGroup )
    {
        if ( pTaskGroup == nullptr || ScopedHelpDepth::canHelpQueuedItem() == false )
            return false;
        const TaskGroupReadyItem* const pItem = pTaskGroup->tryTakeReady();
        if ( pItem == nullptr )
            return false;
        const ScopedHelpDepth helpScope;
        if ( pItem->_pParallelGroup != nullptr )
            runGroupTicket( pItem->_pParallelGroup );
        else
            executeTask( pItem->_pNode, 0 );
        return true;
    }

    void TaskSubsystem::scheduleReadyTask( TaskNode* pNode, bool bWakeWorker, TaskNode** ppContinuation )
    {
        if ( pNode == nullptr )
            return;

        // 워커가 없으면(종료 뒤 제출) 아무 큐도 받지 않는다. 표시 · 참조를 잡기 전에 돌아가야 마지막 핸들이 놓일 때 노드가 풀로 돌아간다(잡은 뒤 돌아가면 샌다).
        const bool bMainThreadTask = pNode->_affinity == TaskThreadAffinity::MainThread;
        if ( bMainThreadTask == false && getWorkerCount() == 0 )
            return;

        if ( pNode->_bScheduled.exchange( true, std::memory_order_acq_rel ) )
            return;

        pNode->retain(); // 큐가 참조를 하나 잡는다

        if ( bMainThreadTask )
        {
            _queueMainThread.enqueue( pNode ); // 링이 차면 넘침 목록이 받는다 — 메인이 비우기를 기다리며 양보하지 않는다
            // 이 작업을 실행할 수 있는 것은 메인 스레드뿐이다(`dispatchMainThreadTasks`). 메인이 어느 대기에서든 잠들어 있으면 깨워야
            // 한다(아무나 하나 깨우면 엉뚱한 스레드가 깨어 메인과 태스크가 서로를 기다린다).
            wakeParkedMainThread();
            return;
        }

        // 연속 실행은 Normal 만 받는다. High · Low 는 전역 큐의 차례가 계약이다(위에서 메인 전용은 이미 메인 큐로 갔다).
        const bool bContinuationFree = ppContinuation != nullptr && *ppContinuation == nullptr;
        if ( bContinuationFree && pNode->_priority == Priority::Normal )
        {
            *ppContinuation = pNode; // 큐의 참조(위 retain)는 이어 실행하는 `executeTask` 가 놓는다
            return;
        }

        if ( pNode->_pParentTaskGroup != nullptr )
            pNode->_pParentTaskGroup->addReady( pNode->_readyItem );

        // 큐는 우선순위로 정한다. High · Low 는 워커가 넣어도 자기 데크가 아니라 전역 큐로 간다. 데크는 LIFO 라
        // "먼저" 도 "나중" 도 보장하지 못한다.
        const uintptr_t item = TaskQueueItem::fromNode( pNode );
        if ( pNode->_priority == Priority::High )
            _globalHighQueue.enqueue( item );
        else if ( pNode->_priority == Priority::Low )
            _globalLowQueue.enqueue( item );
        else
            pushToNormalQueue( item );

        if ( bWakeWorker )
            wakeSleepingWorkers( 1 );
    }

    void TaskSubsystem::wakeSleepingWorkers()
    {
        wakeSleepingWorkers( 0xFFFFFFFFu );
    }

    void TaskSubsystem::wakeSleepingWorkers( uint32 requestedCount )
    {
        // 스핀 중인 워커는 세대로 알아챈다. seq_cst 인 이유는 워커 쪽의 "유휴 비트 올리기 → 큐 확인" 과 Dekker 식 짝을 이루기 때문이다.
        _jobEpoch.fetch_add( 1, std::memory_order_seq_cst );
        if ( requestedCount == 0 )
            return;

        // 태스크 안에서 브로드캐스트로 잠든 워커는 유휴 비트 대신 이 수로 보인다(`parkOnBroadcast`). 드물어 다른 브로드캐스트 대기자를 함께 깨워도 된다.
        if ( _broadcastParkedWorkerCount.load( std::memory_order_seq_cst ) > 0 )
            _completionBroadcast.notifyAll();
        uint64 mask = _idleWorkerMask.load( std::memory_order_seq_cst );
        if ( mask == 0 )
            return;

        // 필요한 수만큼, 비트를 내린 쪽이 깨운다. 두 제출자가 같은 워커를 두 번 깨우지 않고, 깨우기 하나는 주소 하나에 대한
        // 것이다(조건 변수의 `notify_one` × n 이면 깨어난 n 개가 뮤텍스를 다시 잡느라 줄을 선다).
        uint32 wokenCount = 0;
        while ( mask != 0 && wokenCount < requestedCount )
        {
            const uint32 workerID = MathUtil::countTrailingZeros( mask );
            const uint64 bit      = static_cast<uint64>( 1 ) << workerID;
            const uint64 previous = _idleWorkerMask.fetch_and( ~bit, std::memory_order_seq_cst );
            if ( ( previous & bit ) != 0 )
            {
                unparkSlot( workerID ); // 워커의 대기자 슬롯 번호는 곧 워커 번호다
                ++wokenCount;
            }
            // 처음 읽은 마스크 안에서만 고른다(남이 먼저 내린 비트는 뺀다). 부른 뒤에 잠든 워커는 잠들기 전에 큐를 한 번 더 보므로
            // 깨울 필요가 없다. 주의: `previous` 로 마스크를 새로 채워 그 워커까지 쫓으면, 할 일 없이 깨어난 워커가 스핀(2 us) 뒤 곧바로
            // 다시 잠들어서 깨우기 시스템 호출이 그보다 느린 곳(WSL)에서는 모두 깨우기 한 번이 1~90 초를 돈다.
            mask &= previous & ~bit;
        }
    }

    void TaskSubsystem::workerLoop( uint32 workerID )
    {
        t_currentWorkerIndex = static_cast<int32>( workerID );

        WorkerSlot&  slot    = *std::as_const( _listWorkerSlot )[workerID];
        const uint64 idleBit = static_cast<uint64>( 1 ) << workerID;
        // 훔칠 곳을 고르는 난수의 씨앗은 워커 번호다. 워커마다 수열이 달라 깨어난 워커들이 같은 데크부터 보지 않는다.
        slot._lastStealVictim  = workerID;
        slot._stealRandomState = ( static_cast<uint32>( t_currentWorkerIndex ) + 1u ) * kStealSeedMultiplier;

        ScopedWorkerIdle idle{ *this, t_currentWorkerIndex };
        while ( _bStop.load( std::memory_order_relaxed ) == false )
        {
            uintptr_t item{ 0 };
            if ( tryTakeItem( static_cast<int32>( workerID ), true, item ) )
            {
                idle.end();
                executeItem( item, kMaxContinuationCount );
                continue;
            }
            idle.begin(); // 큐가 비었다. 잠들었다 깨어도 일을 집을 때까지는 한 구간이다

            // 세대를 먼저 읽고 큐를 본다. 그래야 그 사이에 들어온 작업이 세대를 올려 스핀이 알아챈다.
            // (읽은 뒤에 들어온 작업은 세대를 바꾸고, 읽기 전에 들어온 작업은 바로 아래 tryTakeItem 이 본다.)
            bool            bFoundInSpin  = false;
            uint32          observedEpoch = _jobEpoch.load( std::memory_order_acquire );
            const Stopwatch spinStopwatch;
            for ( ;; )
            {
                if ( _jobEpoch.load( std::memory_order_acquire ) != observedEpoch )
                {
                    observedEpoch = _jobEpoch.load( std::memory_order_acquire );
                    if ( tryTakeItem( static_cast<int32>( workerID ), true, item ) )
                    {
                        bFoundInSpin = true;
                        break;
                    }
                }
                if ( _bStop.load( std::memory_order_relaxed ) )
                    break;
                // 시계는 32번에 한 번만 확인한다. 매번 보면 그것 자체가 스핀 비용이다.
                for ( uint32 spin = 0; spin < kSpinCountPerClockCheck; ++spin )
                {
                    ThreadUtil::pauseCPU();
                }
                const int64 spentMicro = spinStopwatch.getElapsed().toMicroseconds();
                if ( spentMicro >= kWorkerIdleSpinMicro )
                    break;
            }

            if ( bFoundInSpin && item != 0 )
            {
                idle.end();
                executeItem( item, kMaxContinuationCount );
                continue;
            }

            // 잠드는 순서: 워드를 읽고 → 유휴 비트를 올리고 → 큐를 한 번 더 본다. 제출하는 쪽은 큐에 넣고 → 세대를 올리고 → 유휴
            // 비트를 본다. 양쪽 모두 seq_cst 라 둘 중 하나는 반드시 상대를 본다. 그래서 넣은 작업이 잠든 워커 뒤에 남지 않는다.
            const uint32 observedParkWord = slot._park._word.load( std::memory_order_acquire );
            _idleWorkerMask.fetch_or( idleBit, std::memory_order_seq_cst );
            std::atomic_thread_fence( std::memory_order_seq_cst );
            if ( tryTakeItem( static_cast<int32>( workerID ), true, item ) )
            {
                _idleWorkerMask.fetch_and( ~idleBit, std::memory_order_seq_cst );
                idle.end();
                executeItem( item, kMaxContinuationCount );
                continue;
            }
            if ( _bStop.load( std::memory_order_seq_cst ) )
            {
                _idleWorkerMask.fetch_and( ~idleBit, std::memory_order_seq_cst );
                break;
            }
            _idleParkCount.add();
            Futex::wait( slot._park._word, observedParkWord );
            // 깨운 쪽이 비트를 내렸다. 이유 없이 깨어났다면 비트가 아직 켜져 있으니 여기서 내린다. 다시 잠들지는 다음 회차가 정한다.
            _idleWorkerMask.fetch_and( ~idleBit, std::memory_order_seq_cst );
        }

        t_currentWorkerIndex = constant::InvalidIndex::kInt32;
    }

    SubsystemInitResult TaskSubsystem::initializeSubsystem()
    {
        return initialize( _subsystemWorkerCount ) ? SubsystemInitResult::Succeeded : SubsystemInitResult::Failed;
    }

    void TaskSubsystem::shutdownSubsystem()
    {
        shutdown();
    }
} // namespace sw
