/**
 * @file TaskSubsystem.h
 * @brief 멀티스레드 작업(Task) 큐를 관리하고 스케줄링하는 비동기 프레임워크입니다.
 * @details 방향성 비순환 그래프(DAG) 형태의 의존성을 가진 작업 실행을 지원합니다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Base/source_location.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Concurrency/Futex.h"
#include "Core/Concurrency/Queue/ConcurrentQueue.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"
#include "Core/Task/ParallelForSiteTable.h"
#include "Core/Task/TaskArgs.h"
#include "Core/Task/TaskHandle.h"
#include "Core/Task/WorkStealingDeque.h"
#include "Core/Time/IClock.h"
#include "Core/Time/TimePoint.h"

namespace sw
{
    struct JoinCounter;
    struct ParallelGroup;
    struct ParallelGroupLaunch;
    struct TaskNode;

    class Deadline;
    class TaskNodePool;

    /**
     * @struct ParallelSchedule
     * @brief 병렬 for(`TaskSubsystem::parallelFor`)가 일을 나눌지 정하는 방식입니다. 입구는 하나이고, 나누는 방식은 이 값으로 받습니다.
     * @details `serialBelow( n )` 은 일의 수가 n 보다 적으면 나누지 않습니다(호출처가 항목 비용을 알 때). `byCost()` 는 호출 스레드가 앞 항목을 1, 2, 4, … 개씩
     *          직접 돌며 비용을 재고, 남은 일의 예상 직렬 시간으로 정합니다(항목 비용을 모를 때, 대부분의 시스템). 테스트는 `byCost( 가짜 시계 )` 로 판정을 결정적으로 만든다.
     *          언리얼 `ParallelFor( Num, Body, EParallelForFlags )` 의 플래그 자리다. 방식은 호출마다 한 번만 갈리고 디스패치(7~34 us)에 견줘 작아 템플릿 인자로 올리지 않았다.
     */
    struct SW_API ParallelSchedule
    {
        /** @brief 나눌지 정하는 기준입니다. */
        enum class Split : uint8
        {
            BelowCount, ///< 일의 수가 `_serialThreshold` 보다 적으면 직렬
            ByCost,     ///< 앞 항목을 직접 돌며 잰 비용으로 정한다
        };

        Split              _split{ Split::BelowCount };
        uint32             _serialThreshold{ 0 }; ///< `BelowCount` 의 경계
        ClockReference     _clock;                ///< `ByCost` 가 비용을 재는 시계
        optional<Priority> _priority{};           ///< 티켓이 설 줄(`withPriority`). 없으면 지금 실행 중인 태스크의 줄이다
        SW_DEV_MEMBER( build::PresentInDev<source_location> )
        _location{}; ///< 방식을 만든 자리. 청크 수를 이 자리로 센다(`WaitStats::_listParallelForSite`)

        /** @brief 일의 수가 @p serialThreshold 보다 적으면 나누지 않습니다. @p location 은 넘기지 않습니다(부른 자리가 들어온다). */
        static ParallelSchedule serialBelow( uint32 serialThreshold, source_location location = source_location::current() )
        {
            ParallelSchedule schedule{ Split::BelowCount, serialThreshold, ClockReference::realTime(), nullopt };
            schedule._location = location;
            return schedule;
        }
        /** @brief 잰 비용으로 나눌지 정합니다. 제품은 인자 없이(실제 단조 시계), 테스트는 제 시계를 넣습니다. @p location 은 넘기지 않습니다. */
        static ParallelSchedule byCost( ClockReference clock = ClockReference::realTime(), source_location location = source_location::current() )
        {
            ParallelSchedule schedule{ Split::ByCost, 0, clock, nullopt };
            schedule._location = location;
            return schedule;
        }
        /**
         * @brief 같은 방식에 티켓이 설 줄만 @p priority 로 바꾼 값입니다(언리얼 `EParallelForFlags::HighPriority` 자리).
         * @details 태스크 밖의 스레드(렌더 스레드)는 물려받을 우선순위가 없어 Normal 이다. 그 스레드가 곧바로 기다리는 일은 High 로 내야 게임 스레드의 대량 잡 뒤에 서지 않는다.
         */
        ParallelSchedule withPriority( Priority priority ) const
        {
            ParallelSchedule schedule = *this;
            schedule._priority        = TaskHandle::toQueuePriority( priority );
            return schedule;
        }
    };

    /**
     * @brief 이 스레드가 부른 `TaskSubsystem::parallelFor` 를 대신 받아, 본문을 감싼 뒤 다시 `TaskSubsystem::parallelFor` 를 부르는 함수입니다.
     * @details 본문은 블록마다 한 번 감싼다(항목마다가 아니다). 이 함수 안에서 부른 `parallelFor` 는 훅을 다시 거치지 않는다.
     */
    using ParallelForWrapFunction = void ( * )( TaskSubsystem* pTasks, uint32 count, const ParallelSchedule& schedule, const ParallelBlockDelegate& body );

    /**
     * @class ScopedParallelForWrapper
     * @brief 이 범위 동안 이 스레드의 `parallelFor` 에 훅을 겁니다. 부른 스레드의 문맥(스레드 지역 값)을 본문을 도는 스레드에 물려줄 때 씁니다.
     * @details Core 는 어떤 문맥이 있는지 모른다. 문맥의 주인이 훅에서 제 값을 복사해 블록 앞에 세우고 뒤에 되돌린다(언리얼 `ParallelFor` 가 본문마다 여는 `FInheritedContextBase` 의 자리).
     *          훅은 워커로 물려지지 않는다. 블록 안의 중첩 `parallelFor` 도 받으려면 감싼 본문이 이 범위를 다시 연다.
     */
    class SW_API ScopedParallelForWrapper
    {
    public:
        /** @param pWrapper 걸 훅. nullptr 이면 이 범위의 `parallelFor` 는 훅 없이 돈다 */
        explicit ScopedParallelForWrapper( ParallelForWrapFunction pWrapper );
        ~ScopedParallelForWrapper();

        ScopedParallelForWrapper( const ScopedParallelForWrapper& )            = delete;
        ScopedParallelForWrapper& operator=( const ScopedParallelForWrapper& ) = delete;

    private:
        ParallelForWrapFunction _pPrevious;
    };

    /**
     * @class TaskSubsystem
     * @brief 워커 스레드 풀을 만들어 관리하고, 큐에 등록된 태스크를 나눠 비동기로 실행합니다.
     * @details
     * - 작업 훔치기 데크: 워커마다 고정 크기 lock-free 데크를 따로 가지며, 할 일이 없는 워커는 다른 워커의 작업을 훔쳐
     *   옵니다(work stealing).
     * - DAG 의존성 기반 자동 스케줄링: 선행 태스크가 끝나면 카운트다운을 거쳐 후속 태스크가 자동으로 큐에 들어갑니다.
     * - 대기 중 돕기(work helping): 태스크 그룹을 기다리는 스레드는 잠들기 전에 그 그룹의 준비된 일을 직접 실행합니다. 워커는 큐의
     *   다른 작업도 실행해 데드락을 막습니다. 워커가 아닌 스레드(게임 · 렌더 · 로더)는 남의 작업을 집지 않습니다 — 그 길이가 프레임에 얹힙니다.
     * - 주소 대기: 할 일이 없는 워커와 대기자는 잠깐 스핀한 뒤 자기 워드 하나에서 잠들고(`Futex`), 제출 · 완료하는 쪽은
     *   그 주소만 깨웁니다. 뮤텍스도 조건 변수도 없습니다. 워커 n 개를 깨우는 일이 서로 독립적인 n 번의 깨우기이고, 깨어난 쪽이
     *   다시 잡아야 할 잠금도 없습니다.
     * - 병렬 그룹은 티켓 방식: `parallelFor` · `emplaceParallel*` 은 청크마다 노드를 만들지 않습니다. 그룹 하나에 티켓 몇
     *   장을 큐에 넣고, 티켓을 가져간 스레드는 원자 카운터로 남은 청크를 계속 가져와 실행합니다. 호출 스레드도 바로 함께
     *   실행합니다.
     */
    class SW_API TaskSubsystem : public Subsystem
    {
        friend struct TaskNode;
        friend struct TaskSubsystemTestAccess; ///< 테스트만 잠든 · 유휴 워커 수를 본다. 배포 공개 API 에 진단 조회를 두지 않는다

    public:
        TaskSubsystem();
        ~TaskSubsystem() override;

        /** @brief 유휴 비트마스크가 담을 수 있는 워커 수입니다. 명령줄 `-workers=N` 의 상한이기도 하다. */
        static constexpr uint32 kMaxWorkerCount = 64;

        /**
         * @brief 태스크 매니저와 워커 스레드 풀을 초기화합니다.
         * @param threadCount 만들 워커 스레드 수(0 이면 시스템의 논리 CPU 코어 수에 맞춰 자동으로 정하고 `kMaxWorkerCount` 에서 자른다)
         * @return 초기화에 성공하면 true. 이미 초기화했거나 @p threadCount 가 `kMaxWorkerCount` 를 넘으면(조용히 줄이지 않는다) false 입니다.
         */
        [[nodiscard]] bool initialize( uint32 threadCount = 0 );
        /** @brief 서브시스템 기동(`initializeSubsystem`)이 만들 워커 수를 정합니다(명령줄 `-workers=N`). 기동 전에만 부릅니다. */
        void setSubsystemWorkerCount( uint32 workerCount ) { _subsystemWorkerCount = workerCount; }

        /** @brief 모든 워커 스레드를 멈추고 풀을 종료합니다. */
        void shutdown();

        /** @brief 서브시스템 이름입니다(다른 선언의 의존 항목이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( "Task", MemoryTag::Task );
        /** @brief 기동 순서 위치 — 워커 수는 논리 CPU 수입니다. 소멸자가 태스크를 기다리는 객체는 이것에 의존해 먼저 놓는다. */
        SubsystemInitResult initializeSubsystem() override;
        void                shutdownSubsystem() override;

        /**
         * @brief 매개변수가 없는 기본 태스크를 만듭니다.
         * @param name 디버깅 · 프로파일링용 태스크 이름
         * @param delegate 실행할 함수 · 람다 델리게이트
         * @param affinity 실행할 스레드
         * @return 만든 태스크의 핸들
         */
        TaskHandle emplaceTask( string_view name, const TaskDelegate& delegate, TaskThreadAffinity affinity = TaskThreadAffinity::Any );

        /**
         * @brief 임의 타입의 인자 팩(TaskArgs)을 받는 태스크를 만듭니다.
         * @param name 디버깅 · 프로파일링용 태스크 이름
         * @param delegate 실행할 함수 · 람다 델리게이트
         * @param args 태스크에 넘길 인자 팩
         * @param affinity 실행할 스레드
         * @return 만든 태스크의 핸들
         */
        TaskHandle emplaceTask( string_view name, const TaskArgsDelegate& delegate, TaskArgs args, TaskThreadAffinity affinity = TaskThreadAffinity::Any );

        /**
         * @brief 범위를 여러 청크 블록([start, end))으로 나눠 병렬 처리하는 블록 태스크를 만듭니다.
         * @param start 시작 인덱스(포함)
         * @param end 끝 인덱스(제외)
         * @param delegate 블록 범위마다 실행할 델리게이트
         * @param affinity 실행할 스레드
         * @return 만든 부모 병렬 태스크의 핸들
         */
        TaskHandle emplaceParallelBlock( uint32 start, uint32 end, const ParallelBlockDelegate& delegate, TaskThreadAffinity affinity = TaskThreadAffinity::Any );

        /**
         * @brief 포크-조인 병렬 for 의 입구입니다. [0, count) 를 청크로 나눠 실행하고 끝날 때까지 기다립니다(언리얼 `ParallelFor`).
         * @details 본문 모양은 오버로드 셋이고 나누는 방식은 @p schedule 하나로 받는다.
         *          - `parallelFor( pTasks, count, schedule, body )`: 본문은 `( start, end )` 구간.
         *          - `parallelFor( pTasks, count, schedule, body, span<T0>, span<T1>, … )`: 본문은 `( start, end, span<T0>, … )` 이고 각 출력의 제 구간 조각만 받는다.
         *          - `parallelFor( pTasks, span<T>( list ), schedule, body )`: 본문은 `( uint32 index, T& slot )` 이고 제 칸 하나만 받는다.
         *          @p pTasks 가 nullptr(서비스가 없는 테스트 · 도구 · 작은 서버)이면 현재 스레드가 한 번에 돈다. 워커가 없거나 `serialBelow` 경계보다 일이 적어도 그렇다.
         *          나누면 풀에서 꺼낸 그룹 하나와 티켓 몇 장만 큐에 넣는다(노드도 태스크 그룹도 쓰지 않는다). 호출 스레드는 워커가 깨어나기를 기다리지 않고 바로 첫 청크를
         *          가져가고, 합류는 남이 돌고 있는 청크만 기다린다(아무도 집지 않은 티켓은 기다리지 않는다). 티켓은 지금 실행 중인 태스크의 우선순위 줄에 선다(태스크 밖이면 Normal, 직접 정하려면 `ParallelSchedule::withPriority`).
         *          `byCost` 는 경과가 `kCostProbe` 를 넘으면 남은 일의 예상 직렬 시간을 `kSerialBudget`(디스패치 손익분기)와 견줘, 짧으면 이어서 직렬로 돌고
         *          아니면 남은 구간만 나눈다. 앞에서 직접 돈 일은 버리지 않는 실제 일이고, 저장하는 추정이 없어 낡을 일도 없다. 본문은 임의 구간 순서로 불려도 되어야 한다.
         *          엔진 코드는 엔진의 풀을 넣어 주는 `EngineThreadAccess::parallelFor` 를 쓰십시오.
         */
        static void parallelFor( TaskSubsystem* pTasks, uint32 count, const ParallelSchedule& schedule, const ParallelBlockDelegate& body );

        /**
         * @struct ParallelIntoJob
         * @brief `parallelFor` 의 본문 어댑터입니다. 출력 칸의 시작 포인터를 호출 스레드에서 한 번 집고, 구간의 항목마다 `body( index, slot )` 을 부릅니다.
         */
        template <typename T, typename Body>
        struct ParallelIntoJob
        {
            T*          _pOutput{ nullptr }; ///< 출력 칸의 시작(호출 스레드가 span 에서 집었다)
            const Body* _pBody{ nullptr };   ///< 항목 하나를 처리하는 본문 — `( uint32 index, T& slot )`

            /** @brief [start, end) 의 항목마다 본문에 제 칸을 건넵니다. */
            void runRange( uint32 start, uint32 end ) const
            {
                for ( uint32 index = start; index < end; ++index )
                {
                    ( *_pBody )( index, _pOutput[index] );
                }
            }
        };

        /**
         * @struct ParallelReduceJob
         * @brief `parallelReduce` 의 블록 본문입니다. 블록 하나의 항목을 번호 순서로 그 블록의 부분값 칸에 접습니다.
         * @details 블록 경계는 항목 수와 블록 크기로만 정해진다(워커 수 · 도착 순서와 무관) — 그래서 부분값과 그 합치기 순서가 직렬과 같다.
         */
        template <typename T, typename Body>
        struct ParallelReduceJob
        {
            uint32      _count{ 0 };       ///< 전체 항목 수
            uint32      _blockSize{ 1 };   ///< 블록 하나의 항목 수
            const Body* _pBody{ nullptr }; ///< 항목 하나를 부분값에 접는 본문 — `( uint32 index, T& partial )`

            /** @brief 블록 @p blockIndex 의 항목을 순서대로 @p outPartial 에 접습니다. */
            void operator()( uint32 blockIndex, T& outPartial ) const
            {
                const uint32 start = blockIndex * _blockSize;
                const uint32 end   = ( _count - start < _blockSize ) ? _count : start + _blockSize;
                for ( uint32 index = start; index < end; ++index )
                {
                    ( *_pBody )( index, outPartial );
                }
            }

            /** @brief @p count 항목을 @p blockSize 씩 자른 블록 수입니다. */
            static uint32 computeBlockCount( uint32 count, uint32 blockSize ) { return count / blockSize + ( count % blockSize != 0 ? 1u : 0u ); } // 올림 — `count + blockSize - 1` 은 큰 수에서 넘친다

            /** @brief 부분값을 블록 순서로 합칩니다. 첫 블록부터 왼쪽으로 접는다 — 부동소수 합도 실행마다 같은 비트다. */
            template <typename Combine>
            static T combineInOrder( vector<T>& inoutListPartial, const Combine& combine )
            {
                T result = std::move( inoutListPartial[0] );
                for ( size_t blockIndex = 1; blockIndex < inoutListPartial.size(); ++blockIndex )
                {
                    result = combine( std::move( result ), std::move( inoutListPartial[blockIndex] ) );
                }
                return result;
            }
        };

        /**
         * @brief 항목 하나가 출력 칸 하나를 쓰는 병렬 for 입니다(Taskflow `for_each_index` + 결과 배열, 언리얼 `ParallelFor` 의 결과 배열 모양).
         * @details 본문은 `body( uint32 index, T& slot )` 이고 @p listOutput 의 제 칸만 받습니다. 칸을 형식으로 건네므로 본문이 출력 컨테이너를 잡을 일이 없다.
         *          벡터를 람다로 잡으면 다른 칸이라도 컨테이너 쓰기 접근이라 경합 감지기에 걸리고(반사 프로브 거르기), 호출부마다 `.data()` 포인터를 손으로 받던 모양이
         *          여기 한 곳으로 모인다. 공유 쓰기는 끝난 뒤 호출 스레드가 목록 순서로 한다. 출력은 `span<T>( list )` 로 넘긴다.
         */
        template <typename T, typename Body>
        static void parallelFor( TaskSubsystem* pTasks, span<T> listOutput, const ParallelSchedule& schedule, const Body& body )
        {
            using Job = ParallelIntoJob<T, Body>;
            SW_ASSERT( listOutput.size() == static_cast<uint32>( listOutput.size() ) );
            const Job job{ listOutput.data(), &body };
            parallelFor( pTasks, static_cast<uint32>( listOutput.size() ), schedule, SW_DELEGATE_METHOD( ParallelBlockDelegate, &Job::runRange, &job ) );
        }

        /**
         * @struct ParallelRangeIntoJob
         * @brief `parallelFor` 의 본문 어댑터입니다. 구간 [start, end) 마다 출력 span 들을 그 구간으로 잘라 `body( start, end, span<T0>, span<T1>, … )` 에 건넵니다.
         * @details 빈 출력은 "그 스트림이 없다" 는 뜻이라 빈 채로 건넵니다(법선 · UV 처럼 고를 수 있는 SoA 스트림).
         */
        template <typename Body, typename... Ts>
        struct ParallelRangeIntoJob
        {
            std::tuple<span<Ts>...> _listOutput;       ///< 항목 수와 같은 길이이거나 빈 출력들(호출 스레드가 만들었다)
            const Body*             _pBody{ nullptr }; ///< 구간 하나를 처리하는 본문 — `( uint32 start, uint32 end, span<Ts>... )`

            /** @brief 출력마다 [start, end) 를 잘라 본문을 부릅니다. */
            void runRange( uint32 start, uint32 end ) const
            {
                std::apply( [this, start, end]( const span<Ts>&... listOutput )
                { ( *_pBody )( start, end, sliceOutput( listOutput, start, end )... ); }, _listOutput );
            }

            /** @brief 출력이 모두 @p count 길이이거나 비었는지입니다. 길이가 다른 출력을 자르면 남의 칸을 쓴다 — 부르는 쪽 잘못이라 단언으로 멈춘다. */
            static bool hasItemCount( uint32 count, const span<Ts>&... listOutput ) { return ( ( listOutput.empty() || listOutput.size() == count ) && ... ); }

        private:
            /** @brief @p listOutput 의 [start, end) 입니다. 빈 출력은 빈 채로 둡니다. */
            template <typename T>
            static span<T> sliceOutput( const span<T>& listOutput, uint32 start, uint32 end )
            {
                return listOutput.empty() ? listOutput : listOutput.subspan( start, end - start );
            }
        };

        /**
         * @brief 출력 칸이 여럿이거나 본문이 구간째 도는 병렬 for 입니다. 본문은 `body( start, end, span<T0> out0, span<T1> out1, … )` 이고 각 출력의 [start, end) 조각만 받습니다.
         * @details 항목 하나가 칸 여럿을 쓰거나(후보 + 표시), 구간째 일괄 처리하는 백엔드 호출(바디 상태 묶음 읽기)이나 SoA 스트림(위치 · 법선)처럼 구간이 일의 모양인 곳에 씁니다.
         *          출력 시작 포인터를 호출부마다 손으로 받던 모양을 형식으로 막는다(본문은 제 구간 밖의 칸을 볼 수 없다). 출력은 길이가 @p count 이거나 비어야 하고(빈 것은
         *          "없는 스트림"), 원소 타입은 span 으로 넘겨 정해진다(`vector_reference<float3>( list )`). 읽기 입력은 지금처럼 const 포인터로 잡습니다.
         *          출력이 없고 본문이 델리게이트면 위의 델리게이트 오버로드가 골라진다. 람다 본문은 이 오버로드가 델리게이트로 감싼다.
         */
        template <typename Body, typename... Ts>
        static void parallelFor( TaskSubsystem* pTasks, uint32 count, const ParallelSchedule& schedule, const Body& body, span<Ts>... listOutput )
        {
            using Job = ParallelRangeIntoJob<Body, Ts...>;
            SW_ASSERT( Job::hasItemCount( count, listOutput... ) );
            const Job job{ std::tuple<span<Ts>...>{ listOutput... }, &body };
            parallelFor( pTasks, count, schedule, SW_DELEGATE_METHOD( ParallelBlockDelegate, &Job::runRange, &job ) );
        }

        /**
         * @brief 결정적 병렬 리듀스입니다(Taskflow `reduce` · `transform_reduce`). [0, count) 를 @p blockSize 씩 블록으로 자르고, 블록마다 @p identity 에서 시작해
         *        `body( index, T& partial )` 로 항목을 번호 순서로 접은 뒤, 부분값을 블록 순서로 `combine( T, T )` 해 돌려줍니다.
         * @details 블록 경계가 항목 수와 블록 크기로만 정해지므로 워커 수 · 스케줄 · 풀 유무와 무관하게 결과가 같다(부동소수 합도 같은 비트. 원자 더하기나 스레드별 칸은
         *          도착 순서 · 스레드 수에 따라 합 순서가 바뀐다). 직렬로 돌아도 같은 블록 · 같은 순서다. 블록은 비용을 재어 나눈다(`ParallelSchedule::byCost`).
         *          부분값 칸은 블록 수만큼 한 번 잡는다. 블록 크기는 블록 하나가 디스패치 비용보다 커지게 고른다. @p location 은 넘기지 않는다(청크 수를 부른 자리로 센다).
         */
        template <typename T, typename Body, typename Combine>
        [[nodiscard]] static T parallelReduce( TaskSubsystem* pTasks, uint32 count, uint32 blockSize, const T& identity, const Body& body, const Combine& combine,
                                               source_location location = source_location::current() )
        {
            using Job = ParallelReduceJob<T, Body>;
            SW_ASSERT( blockSize > 0 );
            if ( count == 0 )
                return identity;
            vector<T> listPartial( Job::computeBlockCount( count, blockSize ), identity );
            parallelFor( pTasks, span<T>( listPartial ), ParallelSchedule::byCost( ClockReference::realTime(), location ), Job{ count, blockSize, &body } );
            return Job::combineInOrder( listPartial, combine );
        }

        /**
         * @brief 골라 모으기입니다. 본문 `body( index, vector<T>& outList )` 가 덧붙인 것을 항목 번호 순서로 이어 붙여 돌려줍니다(직렬 반복의 `push_back` 과 같은 목록).
         * @details 병렬로 계산하고 순서가 결과인 뒷일(난수 · 알림 · 지우기)은 이 목록을 호출 스레드가 차례로 돈다. `parallelReduce` 위에 있어 블록 규칙이 같다.
         */
        template <typename T, typename Body>
        [[nodiscard]] static vector<T> parallelCollect( TaskSubsystem* pTasks, uint32 count, uint32 blockSize, const Body& body, source_location location = source_location::current() )
        {
            const auto append = []( vector<T> front, const vector<T>& back )
            {
                front.insert( front.end(), back.begin(), back.end() );
                return front;
            };
            return parallelReduce( pTasks, count, blockSize, vector<T>{}, body, append, location );
        }

        /**
         * @struct ParallelSortJob
         * @brief `parallelSort` 의 본문입니다. 구간 하나를 제자리에서 정렬하거나, 정렬된 이웃 구간 둘을 다른 배열의 같은 자리에 합칩니다.
         * @details 읽는 것은 원본의 제 구간(합치기는 구간 둘)이고 쓰는 것은 그 구간의 자리뿐이다. 구간끼리 겹치지 않아 공유 쓰기가 없다.
         */
        template <typename T, typename Compare>
        struct ParallelSortJob
        {
            T*             _pSource{ nullptr };   ///< 정렬할 배열, 합칠 때는 정렬된 구간들이 든 배열
            T*             _pTarget{ nullptr };   ///< 합친 결과를 쓰는 배열(원본과 다른 메모리)
            size_t         _count{ 0 };           ///< 전체 원소 수
            size_t         _runLength{ 1 };       ///< 지금 정렬된 구간 하나의 길이(마지막 구간은 짧을 수 있다)
            const Compare* _pIsBefore{ nullptr }; ///< 앞에 설 원소인지 판정하는 비교자

            /** @brief 길이 @p length 로 자른 구간의 수입니다. */
            uint32 computeRangeCount( size_t length ) const { return static_cast<uint32>( _count / length + ( _count % length != 0 ? 1u : 0u ) ); }

            /** @brief @p index 를 원소 수에서 자릅니다(마지막 구간의 끝). */
            size_t clampToCount( size_t index ) const { return index < _count ? index : _count; }

            /** @brief 구간 [@p start, @p end) 를 저마다 제자리에서 정렬합니다. */
            void sortRuns( uint32 start, uint32 end ) const
            {
                for ( uint32 runIndex = start; runIndex < end; ++runIndex )
                {
                    const size_t first = runIndex * _runLength;
                    VectorUtil::sortRange( _pSource + first, _pSource + clampToCount( first + _runLength ), *_pIsBefore );
                }
            }

            /** @brief 구간 짝 [@p start, @p end) 를 저마다 `_pTarget` 에 합칩니다. 짝이 없는 마지막 구간은 그대로 옮깁니다. */
            void mergeRunPairs( uint32 start, uint32 end ) const
            {
                for ( uint32 pairIndex = start; pairIndex < end; ++pairIndex )
                {
                    const size_t first  = pairIndex * _runLength * 2;
                    const size_t middle = clampToCount( first + _runLength );
                    const size_t last   = clampToCount( middle + _runLength );
                    std::merge( std::make_move_iterator( _pSource + first ), std::make_move_iterator( _pSource + middle ), std::make_move_iterator( _pSource + middle ),
                                std::make_move_iterator( _pSource + last ), _pTarget + first, *_pIsBefore );
                }
            }
        };

        /**
         * @brief 결정적 병렬 정렬입니다. @p runLength 씩 자른 구간을 저마다 정렬하고, 이웃 구간을 짝지어 합치기를 한 구간이 될 때까지 되풀이합니다.
         * @details @p isBefore 가 전순서(같은 원소가 없다)면 결과는 `VectorUtil::sort` 와 같다. 전순서가 아니어도 구간 경계가 원소 수와 @p runLength 로만 정해져 워커 수 · 풀 유무와
         *          무관하게 같은 결과다. 비교자는 람다처럼 형식이 곧 함수인 것을 넘긴다(함수 포인터는 비교마다 간접 호출이다). 한 구간 이하면 나누지 않는다.
         * @param inoutListScratch 합치기가 번갈아 쓰는 작업 배열입니다(크기는 여기서 맞추고 용량이 남는다). 끝난 뒤의 내용에는 뜻이 없다.
         * @param runLength        처음 자르는 구간의 길이입니다. 구간 하나의 정렬이 디스패치 비용보다 커지게 고른다.
         */
        template <typename T, typename Compare>
        static void parallelSort( TaskSubsystem* pTasks, vector<T>& inoutList, vector<T>& inoutListScratch, uint32 runLength, const Compare& isBefore,
                                  source_location location = source_location::current() )
        {
            SW_ASSERT( runLength > 0 );
            if ( inoutList.size() <= runLength )
            {
                VectorUtil::sort( inoutList, isBefore );
                return;
            }
            using Job = ParallelSortJob<T, Compare>;
            inoutListScratch.resize( inoutList.size() );
            // 구간 하나가 이미 디스패치보다 크다. 비용을 재는 동안 호출 스레드 혼자 돌지 않게 바로 나눈다.
            const ParallelSchedule schedule = ParallelSchedule::serialBelow( 2, location );
            Job                    job{ inoutList.data(), inoutListScratch.data(), inoutList.size(), runLength, &isBefore };
            parallelFor( pTasks, job.computeRangeCount( job._runLength ), schedule, SW_DELEGATE_METHOD( ParallelBlockDelegate, &Job::sortRuns, &job ) );
            bool bInScratch = false;
            while ( job._runLength < job._count )
            {
                parallelFor( pTasks, job.computeRangeCount( job._runLength * 2 ), schedule, SW_DELEGATE_METHOD( ParallelBlockDelegate, &Job::mergeRunPairs, &job ) );
                std::swap( job._pSource, job._pTarget );
                job._runLength *= 2;
                bInScratch = bInScratch == false;
            }
            if ( bInScratch )
                inoutList.swap( inoutListScratch );
        }

        /**
         * @struct WaitStats
         * @brief 작업 시스템의 대기 계기입니다(측정 먼저 — 묶음 제출 · 우선순위 레인을 정하기 전의 근거). `takeWaitStats` 가 지난번 이후의 몫을 돌려줍니다.
         */
        struct WaitStats
        {
            uint64 _joinWaitCount{ 0 }; ///< `parallelFor` 계열에서 호출 스레드가 제 청크를 다 돌고도 남의 청크를 기다린 횟수
            uint64 _joinWaitNanos{ 0 }; ///< 그 합류 대기 구간의 합(ns, 기다리며 도운 시간 포함)
            uint64 _joinParkCount{ 0 }; ///< 병렬 그룹의 합류 대기 중 스핀으로 못 끝나 잠든(futex) 횟수
            uint64 _idleParkCount{ 0 }; ///< 할 일이 없어 워커가 잠든 횟수
            /// `parallelFor` 를 부른 자리마다 부른 스레드 · 워커가 돈 청크 수(그사이 돈 자리만). 다음 `takeWaitStats` 까지 유효하다
            span<const ParallelForSiteStats> _listParallelForSite;
        };

        /**
         * @brief 지난 호출 이후 쌓인 대기 계기를 돌려주고 0 으로 되돌립니다. 읽는 쪽은 하나입니다(엔진 프레임 끝 — `Task.*` 카운터).
         * @details 칸마다 exchange 라 그 사이에 더해진 몫은 다음 호출로 넘어간다(버리지 않는다). 배포는 세지 않아 늘 0 이다.
         */
        [[nodiscard]] WaitStats takeWaitStats();
        /**
         * @brief 모든 워커가 할 일 없이 보낸 시간의 합(ns)입니다. @p now 에 아직 놀고 있는 몫도 듭니다. 두 시각의 차를 그 사이의 길이로 나누면 놀던 평균 워커 수입니다.
         * @details 노는 시간은 큐가 빈 뒤 다음 일을 집기까지(스핀 · 잠)와 합류를 기다리며 잠든 구간이다. 원자 하나를 읽으므로 계측 구간마다 불러도 된다(`ScopedFrameProfile`). 배포는 재지 않아 늘 0 이다.
         */
        [[nodiscard]] int64 getWorkerIdleNanos( MonotonicNanoseconds now ) const;
        /** @brief 워커 @p workerIndex 하나의 `getWorkerIdleNanos( now )` 입니다. */
        [[nodiscard]] int64 getWorkerIdleNanos( uint32 workerIndex, MonotonicNanoseconds now ) const;

        /**
         * @brief 태스크 그룹을 만듭니다. 풀에서 꺼내므로 프레임이 안정된 상태에서는 힙을 건드리지 않습니다.
         * @details 이름으로 찾는 태스크 그룹은 두지 않습니다. 태스크 그룹을 나눠 쓰려면 핸들을 복사해 건네십시오.
         *          @p debugName 은 디버거 · 프로파일러(태스크 그룹 대기 구간)가 봅니다(Shipping 에서는 버립니다).
         */
        TaskGroupHandle createTaskGroup( string_view debugName = {} );

        /**
         * @brief 태스크 그룹에 속한 모든 태스크가 끝날 때까지 호출 스레드를 막고 기다립니다. 오래 걸리면 진행 정보를 남깁니다.
         * @param owner 진단 로그에 표시할 작업 이름입니다.
         * @details
         *          - 기다리는 동안 이 그룹의 준비된 일을 대신 실행합니다. 워커가 아닌 스레드는 다른 일을 실행하지 않습니다. 워커는 그룹에 준비된 일이 없으면 큐의 일을 돕습니다.
         *          - 종료·취소를 처리하는 주인이 자신이 제출한 태스크 집합을 기다릴 때 씁니다. 시간 초과로 반환하지 않습니다.
         *            태스크가 주인의 상태를 계속 사용할 수 있으므로, 오래 걸리는 작업은 먼저 `StopSource`로 중단을 요청해야 합니다.
         *          - `kTaskGroupWaitReport` 간격의 기록은 진행 알림일 뿐 멈춤 판정이 아닙니다. 실제 멈춤은 프로세스의 행 감시가 판정합니다.
         *          - 기다리는 동안에도 `addTask`로 태스크 그룹에 일을 더할 수 있습니다. 오래 사는 주인은 태스크 그룹을 재사용하십시오.
         *          - `waitAll`은 다른 주인이 제출한 태스크까지 기다리므로 이 용도에 쓰지 않습니다.
         */
        void waitTaskGroup( const TaskGroupHandle& taskGroup, string_view owner );
        /**
         * @brief `waitTaskGroup( taskGroup, owner )` 와 같되 워커가 기다리며 Low 줄(백그라운드 I/O)은 돕지 않습니다(`parallelFor` 의 합류와 같다). 워커가 아닌 스레드에게는 둘이 같습니다.
         * @details 프레임 안에서 합류하는 쪽이 씁니다. @p taskGroup 에는 Low 태스크를 넣지 않습니다 — 워커가 모두 여기서 기다리면 그 태스크의 자식 · 선행을 돌릴 스레드가 없습니다.
         */
        void joinTaskGroup( const TaskGroupHandle& taskGroup, string_view owner );
        /** @brief `waitTaskGroup( taskGroup, owner )` 가 진단을 남기는 간격입니다. */
        static constexpr Duration kTaskGroupWaitReport = Duration::fromSeconds( 10 );

        /** @brief 태스크 그룹의 모든 작업이 끝났는지 확인합니다. */
        bool isTaskGroupComplete( const TaskGroupHandle& taskGroup ) const;
        /**
         * @brief @p task 를 @p inoutTaskGroup 에 넣습니다(제출 전에 부른다). 태스크 그룹이 아직 없으면 @p taskGroupName 으로 만듭니다 — 오래 사는 주인이 처음 낼 때 만든다.
         * @details @p inoutTaskGroup 를 쓰는 일은 부르는 쪽이 직렬로 한다(주인의 잠금 · 한 스레드). 만들어진 뒤의 `addTask` 는 원자 연산이라 어느 스레드든 된다.
         */
        void addToTaskGroup( TaskGroupHandle& inoutTaskGroup, const TaskHandle& task, string_view taskGroupName );
        /**
         * @brief 여러 프레임에 걸쳐 도는 일(파일 읽기 · 굽기 · 디코드 · 해시)을 Low 줄에 내고 @p inoutTaskGroup 에 넣습니다. 그룹이 없으면 @p name 으로 만듭니다.
         * @details 그 일을 Normal 로 내면 프레임의 태스크가 그 뒤에 줄을 서고, 태스크 안에서 합류하는 워커(`parallelFor` · `joinTaskGroup`)가 집어 그 합류가 늦어집니다. 그룹은 뺄 수 없는
         *          인자입니다. 주인이 `waitTaskGroup` 으로 기다린 뒤 사라지게 하려는 것입니다(`joinTaskGroup` 은 Low 를 돕지 않으므로 쓰지 않습니다).
         *          프레임의 정해진 자리에서 합류하는 일은 여기로 내지 않습니다(`FrameJob`). 선행 태스크를 걸어야 하면 `emplaceTask` 뒤에 `setPriority( Priority::Low )` 를 직접 부릅니다.
         * @return 낸 태스크의 핸들. 종료 중이라 받지 않았으면 빈 핸들이고 본문은 돌지 않습니다.
         */
        TaskHandle launchBackground( TaskGroupHandle& inoutTaskGroup, string_view name, const TaskDelegate& delegate );
        /** @brief 인자 팩을 받는 본문의 `launchBackground` 입니다. */
        TaskHandle launchBackground( TaskGroupHandle& inoutTaskGroup, string_view name, const TaskArgsDelegate& delegate, TaskArgs args );
        /** @brief 태스크 그룹에 아직 끝나지 않은 태스크 수입니다. */
        uint32 getTaskGroupPendingCount( const TaskGroupHandle& taskGroup ) const;

        /**
         * @brief 만들 때(빌더) 걸어 둔 임시 잠금 의존성을 해제하고 태스크를 스케줄러에 제출합니다.
         * @details runBefore · runAfter 같은 의존성 설정을 마친 뒤 불러, 작업이 준비됐음을 알립니다.
         */
        void submit( const TaskHandle& handle );
        /**
         * @class SubmitBatch
         * @brief 여러 태스크를 깨우지 않고 넣고, 범위가 끝날 때 넣은 수만큼만 한 번에 깨웁니다.
         * @details 태스크마다 깨우면 깨우기가 태스크 수만큼 반복됩니다(청크 32개를 넣는 디스패치에서 실제 일은 몇 us 인데 깨우기가 100 us 넘게 듭니다). 모두 깨우면 워커 열넷이
         *          작업 여섯을 두고 다투는 thundering herd 입니다(렌더 그래프 병렬 기록 150~192 -> 329~380 us). 깨우지 않는 제출을 따로 열면 깨우기를 잊을 수 있어
         *          (잠든 풀에 일이 남는다) 범위 형식으로만 둔다. Jolt `JobSystemThreadPool::QueueJobs` 가 잡을 모두 넣은 뒤 세마포어를 한 번 올리는 자리.
         */
        class SubmitBatch
        {
        public:
            explicit SubmitBatch( TaskSubsystem& manager )
                : _manager{ manager }
                , _submittedCount{ 0 }
            {
            }
            /** @brief 넣은 수만큼 잠든 워커를 깨우고 스핀 중인 워커에게 알립니다. */
            ~SubmitBatch()
            {
                if ( _submittedCount > 0 )
                    _manager.wakeSleepingWorkers( _submittedCount );
            }

            SubmitBatch( const SubmitBatch& )            = delete;
            SubmitBatch& operator=( const SubmitBatch& ) = delete;

            /** @brief 태스크를 깨우지 않고 제출합니다(`TaskSubsystem::submit` 과 같은 계약). */
            void submit( const TaskHandle& handle )
            {
                if ( _manager.releaseBuilderDependency( handle.getNode(), false ) )
                    ++_submittedCount;
            }

        private:
            TaskSubsystem& _manager;
            uint32         _submittedCount;
        };

        /** @brief 만들어졌지만 아직 끝나지 않은 태스크 수입니다. `waitTaskGroup` · `waitAll` 이 돌아온 직후에는 그 태스크가 빠져 있어야 합니다(테스트용). */
        uint32 getActiveTaskCount() const { return _activeTaskCount.load( std::memory_order_acquire ); }

        /**
         * @brief 만들어진 태스크가 모두 끝날 때까지 기다립니다(기다리는 동안 다른 일을 돕는다). 기한은 없다 — `kTaskGroupWaitReport` 마다 @p owner 와 남은 수 ·
         *        남은 태스크 이름 하나를 정보로 남긴다(`waitTaskGroup` 와 같은 정책 — 시간으로 포기하면 해제된 코드 · 객체를 태스크가 만지게 된다).
         * @details 남이 낸 일까지 기다리므로 주인이 자기 일만 기다릴 때는 태스크 그룹을 쓴다. 엔진 종료 · 모듈 언로드처럼 "어떤 태스크도 남으면 안 되는" 자리만 쓴다.
         */
        void waitAll( string_view owner );
        /**
         * @brief `waitAll( owner )` 과 같이 기다리되 @p deadline 이 지나면 그만 기다리고 false 를 돌려줍니다. 남은 태스크가 0 이 되면 true 입니다.
         * @details 기한을 넘긴 채 이어 가면 도는 태스크가 곧 해제될 코드 · 객체를 만진다. false 를 받은 쪽은 남은 태스크를 적고 멈춘다(`FatalFormat::reportFatalError`).
         *          모듈 언로드처럼 끝없이 기다리면 프로세스가 말없이 매달리는 자리가 쓴다.
         */
        [[nodiscard]] bool waitAll( string_view owner, const Deadline& deadline );

        /** @brief 아직 끝나지 않은 태스크 하나의 이름입니다(없으면 빈 문자열, Shipping 은 이름이 없다). `waitAll` 이 시간 초과일 때 원인을 로그에 적는 진단용입니다. */
        [[nodiscard]] string describeUnfinishedTask();

        /**
         * @brief 메인 스레드 전용(`MainThread`)으로 등록된 태스크를 한꺼번에 실행합니다.
         * @note 메인 렌더 · 게임 루프에서 틱마다 불러야 합니다.
         */
        void dispatchMainThreadTasks();

        /** @brief 만든 워커 스레드 수를 반환합니다. */
        uint32 getWorkerCount() const { return static_cast<uint32>( _listWorkerSlot.size() ); }

        /** @brief 현재 스레드가 TaskSubsystem 를 초기화한 메인 스레드인지 확인합니다. */
        bool isMainThread() const;
        /** @brief Debug: 메인 스레드가 아니면 assert 합니다(UE 의 `check( IsInGameThread() )` 에 해당). */
        void ensureMainThread() const;
        /**
         * @brief 현재 스레드가 어느 매니저든 그 풀의 워커인지 확인합니다. 워커 번호는 스레드마다 하나라 매니저를 가리지 않는다.
         */
        static bool isOnPoolWorkerThread();
        /**
         * @brief 현재 스레드가 병렬 본문(`parallelFor` · `emplaceParallel*` 의 본문)을 실행 중인지 확인합니다.
         * @details 병렬 단계 중에는 락 없는 전역(`AssetPaths` 의 검색 목록 · 루트)을 바꾸지 않는다는 계약의 Debug 가드가 읽는다.
         */
        static bool isInParallelBody();

        /**
         * @brief 태스크 본문을 실행할 수 있는 스레드의 최대 수입니다. 워커 수 + 기다리는 동안 다른 일을 돕는 스레드 분(`kMaxHelperThreadCount`).
         * @details 스레드마다 하나씩 쓰는 스크래치(플러시 DFS 스택 · 더티 루트 · 트랜스폼 쓰기 큐) 배열의 크기입니다. **워커가 아닌
         *          스레드도 태스크를 실행합니다.** `waitTaskGroup` 은 제 그룹의 준비된 일을, `waitAll` 은 아무 일이나 기다리는
         *          동안 돕는데(`helpOrSpin`), 메인 스레드뿐 아니라 렌더 스레드(메시 갱신 대기) · 로더 스레드(스트리밍 대기)도 그 경로를
         *          지납니다. 그래서 그 스레드들도 각자 슬롯을 받습니다. 한 슬롯을 나눠 쓰면 메인과 렌더가 같은 프레임에 같은 슬롯 벡터에
         *          push 해 벡터가 깨집니다(틱 중 트랜스폼 쓰기 큐에서 세그폴트).
         */
        uint32 getScratchSlotCount() const { return getWorkerCount() + kMaxHelperThreadCount; }

        /**
         * @struct HelperSlotPool
         * @brief 워커가 아닌 스레드에 나눠 주는 도우미 슬롯의 장부입니다(매니저와 슬롯을 받은 스레드가 함께 쥔다).
         */
        struct HelperSlotPool
        {
            atomic<uint32> _count{ 0 };    ///< 한 번이라도 나눠 준 슬롯 수(돌려받은 슬롯은 `_freeMask` 로 다시 쓴다)
            atomic<uint32> _freeMask{ 0 }; ///< 돌려받아 다시 나눠 줄 수 있는 슬롯의 비트마스크
        };

        /**
         * @brief 현재 스레드의 스크래치 슬롯입니다. 워커면 그 번호이고, 아니면 처음 물을 때 받는 고유한 도우미 번호(워커 수 + n)입니다.
         * @details 도우미 번호는 스레드마다 한 번 배정되어 그 스레드가 사는 동안 바뀌지 않습니다. 상한(`kMaxHelperThreadCount`)을
         *          넘으면 치명 오류로 멈춥니다(슬롯을 나눠 쓰면 스크래치가 겹친다 — 엔진에서 태스크를 기다리는 스레드는 메인 · 렌더 ·
         *          로더 · 업로드 정도라 넘지 않습니다). 대기자 슬롯(잠드는 워드)도 같은 번호를 씁니다.
         */
        uint32 getOrCreateCurrentThreadScratchSlot();
        /**
         * @brief 이 스레드가 받은 도우미 슬롯을 지금 돌려줍니다. 스레드가 끝나면 저절로 돌려주므로, 스레드가 살아 있는 채 이 매니저를 그만 도울 때만 부릅니다.
         * @details 돌려받지 않으면 백엔드 교체 · `gv_useRenderThread` 토글로 렌더 스레드를 새로 만들 때마다 새 슬롯을 받아, 상한(8)을 넘을 때
         *          두 스레드가 마지막 슬롯을 나눠 써 스크래치 벡터가 겹치고(힙 손상) 깨우기 하나가 엉뚱한 스레드로 갑니다.
         */
        void releaseCurrentThreadHelperSlot() const;
        /** @brief 워커가 아니면서 태스크를 실행할 수 있는 스레드의 상한입니다(메인 · 렌더 · 로더 · 업로드 · 에디터 등). */
        static constexpr uint32 kMaxHelperThreadCount = 8;
        /**
         * @brief 한 스레드가 기다리는 동안 남의 항목을 돕는 겹침 깊이의 상한입니다(`waitTaskGroup` · 합류 대기 · 청크 사이 High 큐).
         * @details 돕는 항목이 다시 기다리며 돕기를 되풀이하면 스택이 호출 모양이 아니라 큐에 무엇이 있었느냐에 묶인다. 상한에 닿은 스레드는 큐의 항목을 돕지
         *          않고 제 합류만 기다린다(그 일은 다른 워커가 돌린다). 메인 전용 작업은 메인만 돌릴 수 있어 상한에서도 돌리고, 그때 넘은 깊이를 단언으로 알린다.
         *          합법적인 겹침은 2 ~ 3 겹이라 넉넉히 잡았다. 깊이 D 의 재귀 대기는 워커 수 × 이 수 겹까지만 끝까지 간다(워커가 아닌 스레드는 제 그룹만 도우므로 세지 않는다).
         */
        static constexpr uint32 kMaxHelpDepth = 16;

    private:
        // --- 수명 · 정리 ---
        /** @brief 워커 스레드의 메인 루프입니다. 큐 소비 · 훔치기 · 세대 스핀 · 자기 워드에서 잠들기를 합니다. */
        void workerLoop( uint32 workerID );
        /** @brief `clear` 가 큐에서 꺼낸 항목 하나를 실행하지 않고 놓습니다(노드는 참조를 해제하고, 티켓은 그룹의 참조를 놓습니다). */
        void runQueueItem( uintptr_t item );

        // --- 태스크 만들기 · 의존성 ---
        /** @brief 노드를 꺼내 이름 · 실행 스레드를 적고, 태스크 안이면 그 태스크의 자식으로 연결하고, 활성 수를 올립니다. 만들지 못하면 nullptr 입니다. */
        TaskNode* createTaskNode( string_view name, TaskThreadAffinity affinity );
        /** @brief 두 `launchBackground` 의 몸통입니다. 방금 만든 @p task 를 Low 로 낮추고 그룹에 넣은 뒤 제출합니다. */
        TaskHandle submitBackground( TaskGroupHandle& inoutTaskGroup, string_view name, TaskHandle task );
        /**
         * @brief 의존성 하나를 풉니다. 마지막이었으면 큐에 넣습니다(`submit` · 선행 태스크 완료 · 병렬 그룹 완료가 모두 이 함수를 거칩니다).
         * @param ppContinuation `scheduleReadyTask` 에 그대로 넘깁니다.
         */
        void resolveDependency( TaskNode* pNode, bool bWakeWorker, TaskNode** ppContinuation = nullptr );
        /** @brief 제출(`submit` · `SubmitBatch::submit`)이 빌더 의존 하나를 풉니다. 이미 제출한 노드면 오류를 남기고 false 입니다. */
        bool releaseBuilderDependency( TaskNode* pNode, bool bWakeWorker );
        /**
         * @brief 의존성이 모두 풀린 태스크 노드를 우선순위 큐(High · 로컬 데크 · Normal 전역 · Low · 메인)에 넣습니다.
         * @param bWakeWorker false 면 잠든 워커를 깨우지 않습니다(`SubmitBatch`).
         * @param ppContinuation null 이 아니고 가리키는 칸이 비어 있으면, Normal · Any 태스크는 큐 대신 이 칸에 넣습니다. 방금 선행을 끝낸 워커가
         *        이어서 실행합니다(Taskflow 의 연속 실행 캐시). 큐 넣기 · 세대 올리기 · 깨우기가 없고, 데크를 거치다 다른 워커가 훔쳐 캐시가 옮겨 가는 일도 없습니다.
         */
        void scheduleReadyTask( TaskNode* pNode, bool bWakeWorker, TaskNode** ppContinuation = nullptr );
        /**
         * @brief 마지막 참조가 놓인 노드를 풀로 돌려줍니다(`TaskNode::release` 가 부릅니다).
         * @details 만들기만 하고 제출하지 않은 채 버려진 태스크(큐에 한 번도 들어가지 않았다)는 취소된 태스크로 완료 처리한 뒤 돌려줍니다
         *          (안 그러면 활성 수 · 부모의 자식 수 · 후속이 영영 풀리지 않아 `waitAll` 과 종료가 멈춥니다).
         */
        void freeTaskNode( TaskNode* pNode );

        // --- 병렬 그룹 ---
        /** @brief `emplaceParallel` · `emplaceParallelBlock` 의 공통 본체입니다. 부모 노드 하나 + 풀 그룹 하나 + 티켓으로 이루어집니다. */
        TaskHandle emplaceParallelGroup( string_view name, uint32 start, uint32 end, const ParallelBlockDelegate* pBlockBody, const ParallelTaskDelegate* pIndexBody, TaskThreadAffinity affinity );
        /** @brief 티켓 @p ticketCount 장을 그룹의 우선순위 줄(Normal 이면 이 스레드의 큐)에 넣고, 그만큼 워커를 깨웁니다. 참조는 부르는 쪽이 잡아 둔다. */
        void pushGroupTickets( ParallelGroup* pGroup, uint32 ticketCount );
        /**
         * @brief 병렬 그룹의 부모가 시작 조건(제출 + 선행)을 채웠을 때 그룹을 띄웁니다: 부모에 그룹 의존 하나를 걸고 티켓을 큐에 올립니다.
         * @details `resolveDependency` 가 부릅니다(`ParallelGroupLaunch`). 부모가 취소됐으면 띄우지 않고, 한 번도 준비되지 않고 버려지면
         *          `releaseUnlaunchedGroup` 이 그룹을 돌려줍니다.
         */
        void launchParallelGroup( TaskNode* pParent, const ParallelGroupLaunch& launch );
        /** @brief 띄우지 않은 병렬 그룹이 노드에 남아 있으면 돌려줍니다(취소 · 버려진 부모). */
        void releaseUnlaunchedGroup( TaskNode* pNode );
        /**
         * @brief 그룹의 청크가 남지 않을 때까지 가져와 실행하고, 실행한 만큼 합류에 알립니다(티켓을 받은 워커와 호출 스레드가 함께 씁니다). 남은 청크가 없으면 아무 일도 없다.
         * @param bCaller `parallelFor` 를 부른 스레드가 제 그룹을 돌면 true, 티켓으로 돌면 false 입니다(자리별 청크 수를 가른다).
         */
        void runGroupChunks( ParallelGroup* pGroup, bool bCaller );
        /** @brief 청크 @p chunkCount 개를 끝냈다고 알립니다. 마지막이면 본문을 놓고, 부모의 의존성을 풀고, 기다리는 스레드를 깨웁니다. */
        void finishGroupChunks( ParallelGroup* pGroup, uint32 chunkCount );
        /** @brief 그룹의 참조 하나(티켓 · 호출 스레드)를 놓습니다. 마지막이면 그룹을 돌려줍니다(끝나지 못한 그룹이면 부모의 참조도 놓는다). */
        void releaseGroupReference( ParallelGroup* pGroup );
        /**
         * @brief `parallelFor` 이 낼 티켓 수입니다 — 그룹의 줄에 이미 쌓인 일이 워커마다 `kMaxQueuedItemPerWorker` 개를 넘으면 0 입니다.
         * @details 워커가 모두 긴 일을 하는 동안 호출마다 티켓을 내면 나올 때까지 큐에 쌓인다(합류는 기다리지 않는다). 그때 낸 티켓은 줄 끝에 서므로 어차피 이 그룹을 돕지 못한다.
         */
        [[nodiscard]] uint32 limitTicketCount( Priority priority, uint32 ticketCount ) const;
        /** @brief 이 워커의 데크 위쪽에 남은 그룹의 티켓을 거둬들입니다 — 합류 뒤에는 쓸모가 없고, 긴 태스크가 `parallelFor` 을 되풀이하면 데크가 찬다. */
        void withdrawLocalTickets( ParallelGroup* pGroup, uint32 ticketCount );
        /** @brief 잠든 워커 중 @p requestedCount 개만 깨우고 세대를 올립니다. 넣은 일의 수만큼 부릅니다. */
        void wakeSleepingWorkers( uint32 requestedCount );
        /** @brief `ParallelSchedule::serialBelow` 의 몸입니다. 일이 @p serialThreshold 보다 적거나 워커가 없으면 이 스레드가 한 번에 돈다. */
        void runBelowThreshold( uint32 count, uint32 serialThreshold, const ParallelBlockDelegate& body, const ParallelForSite* pSite );
        /** @brief `ParallelSchedule::byCost` 의 몸입니다. 앞 항목을 직접 돌며 @p clock 으로 잰 비용으로 나눌지 정한다. */
        void runByCost( uint32 count, const ParallelBlockDelegate& body, ClockReference clock, const ParallelForSite* pSite );
        /** @brief [start, end) 를 워커와 나눠 돌고 합류까지 기다립니다(`parallelFor` 의 병렬 부분). 워커가 있어야 합니다. */
        void runParallelRange( uint32 start, uint32 end, const ParallelBlockDelegate& body, const ParallelForSite* pSite );
        /** @brief [start, end) 를 이 스레드가 한 번에 돕니다. 그래도 병렬 본문이다 — 본문에서 만든 태스크가 최상위인 것이 개수 · 워커 수에 따라 달라지지 않게 한다. */
        static void runSerially( uint32 start, uint32 end, const ParallelBlockDelegate& body, const ParallelForSite* pSite );
        /** @brief 워커가 청크 사이에 High 큐를 비웁니다. 그룹을 실행하는 동안에도 렌더 패스 기록이 줄을 서지 않게 하기 위해서입니다. 워커가 아닌 스레드는 비우지 않습니다. */
        void runHighQueueBetweenChunks();
        /** @brief 병렬 그룹의 티켓 하나를 처리합니다. 청크가 남아 있는 동안 가져와 실행하고 티켓의 참조를 놓습니다. */
        void runGroupTicket( ParallelGroup* pGroup );

        // --- 기다리기 ---
        struct WaitSpinState;
        class ScopedWorkerIdle;
        /** @brief 기다리는 태스크 그룹의 준비된 항목 하나를 대신 실행합니다. 했으면 true 입니다. @p pTaskGroup 이 nullptr 이거나 돕기 상한이면 하지 않습니다. */
        bool tryHelpTaskGroup( TaskGroup* pTaskGroup );
        /**
         * @brief 기다리는 동안의 한 걸음입니다. 메인이면 메인 작업을 돌리고, 세대가 바뀌었으면 준비된 일을 하나 돕고(기다리는 태스크 그룹의 것부터), 아니면 잠깐 스핀합니다.
         * @param bHelpLowQueue false 면 Low 줄(백그라운드 I/O)은 돕지 않습니다(`parallelFor` 의 합류 대기 — 그 줄은 합류를 앞당기지 않는다).
         * @return 계속 돌아야 하면 true, 스핀 예산을 다 써서 이제 잠들 차례면 false(예산은 다시 채우고, 깬 뒤 첫 걸음에 큐를 보게 해 둡니다)
         * @details `waitForJoin` 과 `waitWithProgressReport` 가 함께 씁니다. 둘이 다른 것은 잠드는 방법뿐입니다. 큐에 넣는 쪽은 모두 세대를 올립니다(`submit` ·
         *          티켓 · 배치 끝의 `wakeSleepingWorkers`). 아직 닫히지 않은 `SubmitBatch` 의 일은 대기자도 깨우기 전까지 보지 않습니다 — 워커와 같습니다.
         */
        bool helpOrSpin( WaitSpinState& inoutState, bool bHelpLowQueue );
        /** @brief @p join 이 0 이 될 때까지 기다립니다. 메인 작업을 실행하고, 워커면 다른 일을 돕고(Low 줄은 빼고. 워커가 아닌 스레드는 돕지 않는다), 잠깐 스핀하다가 자기 슬롯에서 잠듭니다. */
        void waitForJoin( JoinCounter& join );
        /** @brief 두 `waitAll` 의 몸통입니다. @p pDeadline 이 nullptr 면 끝없이 기다린다. */
        bool waitAllInternal( string_view owner, const Deadline* pDeadline );
        /** @brief `waitTaskGroup( taskGroup, owner )` · `joinTaskGroup` 의 몸통입니다. */
        void waitTaskGroupReporting( const TaskGroupHandle& taskGroup, string_view owner, bool bHelpLowQueue );
        /**
         * @brief @p pendingCount 가 0 이 될 때까지 돕다가 브로드캐스트에서 잠들며 기다립니다(`waitTaskGroupReporting` · 두 `waitAll` 의 몸통).
         * @details `kTaskGroupWaitReport` 마다 @p owner · 남은 수 · @p describeUnfinished 가 준 이름을 정보로 남깁니다. @p pTaskGroup 은 기다리는 태스크 그룹입니다(nullptr 이면 모든 태스크를
         *          기다리는 것이라 아무 일이나 돕는다). 어느 스레드가 남의 일을 돕는지는 여기 한 곳에서 정합니다. @p bHelpLowQueue 가 false 면 Low 줄은 돕지 않습니다.
         *          @p pDeadline 이 nullptr 면 끝없이 기다리고, 지나면 false 를 돌려줍니다. @p pendingCount 는 잠들기 직전 확인에도 쓰이므로 완료 쪽의 브로드캐스트와 짝이 맞는 순서로 읽어야 합니다.
         */
        template <typename FnPendingCount, typename FnDescribe>
        bool waitWithProgressReport( string_view owner, const Deadline* pDeadline, TaskGroup* pTaskGroup, bool bHelpLowQueue, FnPendingCount&& pendingCount, FnDescribe&& describeUnfinished );
        /** @brief 이 스레드를 @p join 의 대기자로 등록하고 잠듭니다. 깨어나면 부르는 쪽이 조건을 다시 확인합니다. */
        void parkOnJoin( JoinCounter& join );
        /**
         * @brief 완료 브로드캐스트에서 잠듭니다(`waitTaskGroup( owner )` · `waitAll` · 두 번째 대기자). 잠들기 직전 @p isPending 이 false 면 잠들지 않습니다.
         * @details 브로드캐스트로 잠드는 길은 모두 여기를 지난다. 워커면 잠들기 전에 `_broadcastParkedWorkerCount` 를 올리고 큐를 다시 본다. 일을 넣는 쪽
         *          (`wakeSleepingWorkers`)은 이 수를 보고 브로드캐스트를 보낸다. 올리지 않으면 워커가 기다리는 태스크 그룹의 일이 잠든 워커 뒤에 남는다(`parkOnJoin` 의 유휴 비트와 같은 자리).
         */
        template <typename FnPending>
        void parkOnBroadcast( FnPending&& isPending, uint32 timeoutMilli, bool bHelpLowQueue );
        /** @brief 메인 스레드가(어느 대기에서든) 잠들어 있으면 깨웁니다. 메인 전용 작업이 들어왔을 때 부릅니다. */
        void wakeParkedMainThread();
        /** @brief 대기자 슬롯 @p slotIndex 의 스레드를 깨웁니다. 할 일 없는 워커(슬롯 = 워커 번호)와 기다리는 스레드 모두 이 함수 하나로 깨웁니다. */
        void unparkSlot( uint32 slotIndex );
        /** @brief 대기자 슬롯 @p slotIndex 의 워드입니다. 번호는 `getOrCreateCurrentThreadScratchSlot` 과 같습니다. */
        atomic<uint32>& getWaiterWord( uint32 slotIndex );

        // --- 실행 ---
        /** @brief 큐 항목 하나를 실행합니다. 태스크 노드이거나 병렬 그룹의 티켓입니다. @p continuationBudget 은 `executeTask` 에 넘깁니다. */
        void executeItem( uintptr_t item, uint32 continuationBudget );
        /**
         * @brief 태스크 노드 하나의 본문을 실행하고, 자식들의 조인 뒤 완료를 처리합니다.
         * @param continuationBudget 완료가 준비시킨 후속을 큐에 넣지 않고 이 자리에서 이어 실행할 수 있는 횟수입니다. 워커 루프만 0 이 아닌 값을 줍니다.
         *        대기 중에 돕는 스레드가 남의 사슬을 이어 돌면 제 합류를 늦게 본다.
         */
        void executeTask( TaskNode* pNode, uint32 continuationBudget );
        /**
         * @brief 본문과 자식이 모두 끝난 태스크의 완료를 처리합니다(활성 수 · 태스크 그룹 · 부모 · 후속 태스크).
         * @param ppContinuation null 이 아니면 준비된 후속 하나를 큐 대신 여기에 받습니다(`scheduleReadyTask`).
         */
        void completeTask( TaskNode* pNode, TaskNode** ppContinuation = nullptr );

        // --- 큐 ---
        /** @brief Normal 큐에 넣습니다. 워커면 자기 데크(가득 차면 전역 큐), 아니면 전역 큐에 넣습니다. */
        void pushToNormalQueue( uintptr_t item );
        /** @brief 큐 순서(High → 내 데크 → Normal 전역 → 훔치기 → Low)대로 항목 하나를 가져옵니다. @p workerID 가 음수면 워커가 아닙니다. @p bTakeLowQueue 가 false 면 Low 는 보지 않습니다. */
        [[nodiscard]] bool tryTakeItem( int32 workerID, bool bTakeLowQueue, uintptr_t& outItem );
        /** @brief 이 스레드가 가져올 수 있는 항목 하나를 가져와 실행합니다. 기다리는 동안 다른 일을 돕는 곳입니다. */
        [[nodiscard]] bool tryHelpAndExecute( bool bHelpLowQueue );
        /**
         * @brief 넘긴 태스크가 모두 끝나면 실행될 후속 태스크(continuation)를 만듭니다.
         * @param listTask 먼저 끝나야 하는 태스크 핸들들(vector · array · C 배열 무엇이든)
         * @param continuation 모두 끝나면 실행할 델리게이트
         * @param affinity 실행할 스레드
         * @return 만든 후속 태스크의 핸들
         * @note 후속은 새로 만든 노드라 사이클이 될 수 없습니다. 선행 중 취소된 것도 끝난 것으로 세어 후속이 돕니다(`TaskHandle::cancel`).
         */
        TaskHandle whenAll( vector_reference<const TaskHandle> listTask, const TaskDelegate& continuation, TaskThreadAffinity affinity = TaskThreadAffinity::Any );
        /**
         * @brief 넘긴 태스크 중 하나라도 먼저 끝나면 바로 실행되는 후속 태스크를 만듭니다.
         * @param listTask 지켜볼 태스크 핸들들(vector · array · C 배열 무엇이든)
         * @param continuation 처음으로 끝난 태스크가 나오면 실행할 델리게이트
         * @param affinity 실행할 스레드
         * @return 만든 후속 태스크의 핸들
         * @note 반환된 후속을 입력의 선행으로 거는 간선(`후속.runBefore( 태스크 )`)은 사이클로 거부됩니다(트리거의 숨은 후속을 검사가 따라간다, `TaskHandle::runBefore`).
         */
        TaskHandle whenAny( vector_reference<const TaskHandle> listTask, const TaskDelegate& continuation, TaskThreadAffinity affinity = TaskThreadAffinity::Any );
        /**
         * @brief 부른 순간 잠들어 있던 워커를 모두 깨웁니다(정지 · 진단). 태스크를 넣는 쪽은 `submit` · `SubmitBatch` 가 깨운다.
         * @details 부른 뒤에 잠드는 워커는 깨우지 않습니다. 그 워커는 잠들기 전에 큐를 한 번 더 보므로 넣은 작업을 놓치지 않습니다.
         */
        void wakeSleepingWorkers();
        /** @brief 내부 큐와 태스크 그룹 상태를 강제로 정리합니다. 아무것도 돌고 있지 않을 때만 부르십시오. */
        void clear();

    private:
        /**
         * @brief 대기자 하나가 잠드는 워드입니다. 스레드마다 하나이고, 캐시 라인 하나를 혼자 씁니다.
         * @details `waitTaskGroup` · `parallelFor` · 워커의 유휴 잠들기가 모두 이 방식입니다. 잠드는 쪽은 자기 워드에서 잠들고, 깨우는
         *          쪽은 그 주소로 깨웁니다. 조건 변수 하나에 게임 · 렌더 · 로더 스레드를 함께 재우면 어떤 완료든 모두를 깨우고,
         *          깨어난 쪽은 뮤텍스를 다시 잡아야 돌아옵니다.
         */
        struct alignas( constant::memory::kCacheLineBytes ) WaiterSlot
        {
            atomic<uint32> _word; ///< 0 에서 시작한다(래퍼의 기본 생성). 값 자체에는 의미가 없고 바뀌었는지만 본다
        };

        /** @brief 워커 하나의 슬롯입니다. 고정 크기 lock-free 데크 · 잠드는 워드 · 스레드 핸들을 가집니다. */
        struct WorkerSlot
        {
            WorkStealingDeque<uintptr_t> _queue{ 4096 };         ///< 항목은 태스크 노드(짝수)이거나 병렬 그룹의 티켓(홀수)이다
            WaiterSlot                   _park;                  ///< 유휴 워커가 잠드는 워드이자, 이 워커가 태스크 안에서 기다릴 때 쓰는 대기 워드
            sw::thread                   _thread;                ///< 이 슬롯을 도는 워커 스레드. `shutdown` 이 합류한다
            uint32                       _lastStealVictim{ 0 };  ///< 마지막으로 훔치기에 성공한 워커 번호(자기 번호면 없음). 이 워커 스레드만 읽고 쓴다
            uint32                       _stealRandomState{ 1 }; ///< 훔칠 곳의 시작 자리를 고르는 xorshift32 상태. 이 워커 스레드만 읽고 쓴다(`workerLoop` 가 씨앗을 넣는다)
            SW_DEV_MEMBER( DevCounter )
            _idleClock; ///< 이 워커의 노는 시간(`ScopedWorkerIdle` 이 이 워커 스레드에서만 더한다)
        };

        atomic<bool>                   _bInitialized;         ///< 매니저를 초기화했는지 여부. 로더 · IO 스레드의 `emplaceTask` · `isMainThread` 가 `initialize` · `shutdown` 과 함께 읽는다
        uint32                         _subsystemWorkerCount; ///< 서브시스템 기동이 만들 워커 수(0 = 코어 수에서 정한다, `setSubsystemWorkerCount`)
        atomic<thread::id>             _mainThreadID;         ///< 메인 스레드의 ID. `_bInitialized` 와 같은 까닭으로 원자다
        atomic<bool>                   _bStop;                ///< 워커 스레드 종료 플래그. `StopSource` 가 아닌 이유: 깨우기 프로토콜이 이 칸을 seq_cst 로 쓰고 읽는다(잠들기 직전 재확인과 짝)
        vector<unique_ptr<WorkerSlot>> _listWorkerSlot;       ///< 워커마다 데크 + 잠드는 워드 + 스레드. 워커가 도는 동안 크기가 바뀌지 않는다
        /// 도우미 슬롯 장부 — 슬롯을 받은 스레드의 상태도 쥔다. 그 스레드가 끝날 때 매니저가 먼저 사라졌어도 돌려줄 자리가 남는다.
        shared_ptr<HelperSlotPool> _pHelperSlotPool;
        uint32                     _instanceID; ///< 매니저마다 다른 번호. 스레드에 캐시한 슬롯 번호가 이 매니저 것인지 가린다
        /**
         * @brief 잠든 워커의 비트마스크입니다. 깨우는 쪽은 비트를 원자적으로 내리고 그 워커만 깨웁니다.
         * @details 비트를 내린 쪽만 깨우므로 두 제출자가 같은 워커를 두 번 깨우지 않고, n 번의 깨우기는 서로 독립적인 n 번의 주소
         *          깨우기입니다(조건 변수의 `notify_one` 은 누구를 깨울지 고를 수 없고, 깨어난 워커가 모두 뮤텍스를 다시 잡아야 합니다).
         */
        alignas( constant::memory::kCacheLineBytes ) atomic<uint64> _idleWorkerMask;
        /**
         * @brief 작업이 들어올 때마다 오르는 세대입니다. 스핀 중인 워커는 이 값만 읽습니다.
         * @details 스핀 중에 매번 큐를 뒤지면(`tryTakeItem`) 전역 MPMC 큐의 CAS 와 데크마다의 steal 을 워커 전부가 동시에 반복해서
         *          건드려, 스핀을 늘릴 때 게임 · 렌더 스레드의 코어까지 빼앗습니다. 읽기 전용 캐시 라인 하나만 보면 경합이 없고,
         *          세대가 바뀌었을 때만 큐를 건드립니다. `SubmitBatch` 는 넣는 동안 세대를 올리지 않고 범위 끝에
         *          한 번 올립니다.
         */
        alignas( constant::memory::kCacheLineBytes ) atomic<uint32> _jobEpoch;
        /**
         * @brief 완료 브로드캐스트입니다(태스크 그룹 완료 · 활성 수 0 · 메인 작업 · clear). `waitAll` 과 "두 번째 대기자" 가 잠듭니다.
         * @details 태스크 그룹 · 병렬 그룹은 대기자 하나를 자기 조인 카운터에 적어 두고, 마지막 태스크가 그 스레드만 깨웁니다. 같은
         *          태스크 그룹을 둘이 기다리거나 `waitAll` 처럼 대상이 전체인 대기만 여기서 잠듭니다.
         */
        alignas( constant::memory::kCacheLineBytes ) EventCount _completionBroadcast;
        /// @brief 완료 브로드캐스트에서 잠든(또는 잠들려는) 워커 수입니다. 0 이 아니면 일을 넣는 쪽이 브로드캐스트로 깨운다(`parkOnBroadcast`).
        atomic<uint32> _broadcastParkedWorkerCount;
        /**
         * @brief 메인 스레드가 잠들어 있으면 그 대기자 슬롯이고, 아니면 -1 입니다.
         * @details 메인 전용 작업(`MainThread` 지정)은 메인 스레드만 실행할 수 있습니다. 메인이 태스크 그룹을 기다리다 잠든 사이에 그
         *          태스크 그룹의 태스크가 메인 작업을 만들면, 메인을 깨우지 않는 한 둘 다 영원히 기다립니다(아무나 하나 깨우면 엉뚱한
         *          스레드가 깹니다). 메인은 어느 대기에서든 잠들기 전에 여기에 자기 슬롯을 적고, 메인 작업을 넣는 쪽은
         *          여기를 봅니다.
         */
        atomic<int32> _mainThreadParkedSlot;

        static constexpr uint32 kHighQueueCapacity       = 1024;
        static constexpr uint32 kWorkerQueueCapacity     = 4096;
        static constexpr uint32 kLowQueueCapacity        = 1024;
        static constexpr uint32 kMainThreadQueueCapacity = 1024;
        /**
         * @brief `Priority::High` 전용 전역 큐입니다. 모든 워커가 자기 데크보다 먼저 봅니다.
         * @details 게임 스레드의 대량 잡(트랜스폼 플러시 · 씬 수집)과 렌더 스레드의 병렬 패스 기록이 같은 풀을 씁니다. 우선순위 큐가 없으면
         *          렌더 스레드가 방금 넣은 기록 태스크가 게임 스레드의 청크 수십 개 뒤에 줄을 서고, 렌더 스레드는 그 태스크 그룹을 바로
         *          기다리므로 그 줄이 그대로 프레임 지연이 됩니다(큐브 8000개 벤치에서 렌더 스레드의 그래프 기록이 약 1.5 배로 늘어납니다).
         *          상용 엔진이 렌더 · 오디오 잡을 별도 큐에 두는 이유입니다.
         */
        ConcurrentQueue<uintptr_t, kHighQueueCapacity, QueueMode::MultiProducerMultiConsumer, QueueFullPolicy::Overflow>   _globalHighQueue;
        ConcurrentQueue<uintptr_t, kWorkerQueueCapacity, QueueMode::MultiProducerMultiConsumer, QueueFullPolicy::Overflow> _globalWorkerQueue; ///< `Normal` 전역 큐. 워커가 아닌 스레드(게임 · 렌더 스레드)가 넣는 곳
        /** @brief `Priority::Low` 전용 전역 큐입니다. 훔쳐 올 것도 없을 때만 봅니다. 백그라운드 I/O · 통계용입니다. */
        ConcurrentQueue<uintptr_t, kLowQueueCapacity, QueueMode::MultiProducerMultiConsumer, QueueFullPolicy::Overflow> _globalLowQueue;
        /** @brief 메인 스레드 전용 태스크 큐입니다. 평소에는 잠금 없는 링이고, 차면 넘침 목록이 받아 넣는 쪽이 메인을 기다리지 않는다. */
        ConcurrentQueue<TaskNode*, kMainThreadQueueCapacity, QueueMode::MultiProducerMultiConsumer, QueueFullPolicy::Overflow> _queueMainThread;
        /** @brief 워커가 아닌 스레드(메인 · 렌더 · 로더 …)의 대기자 슬롯입니다. 번호는 `getOrCreateCurrentThreadScratchSlot` 의 도우미 칸과 같습니다. */
        WaiterSlot _arrHelperWaiter[kMaxHelperThreadCount];

        alignas( constant::memory::kCacheLineBytes ) atomic<uint32> _activeTaskCount; ///< 지금 실행 중이거나 대기 중인 활성 태스크의 총 수
        /// 대기 계기(`WaitStats`)의 칸 — 잠드는 길(futex 앞)과 합류 대기 끝에서만 relaxed 로 더한다. 태스크마다 쓰는 `_activeTaskCount` 와 같은 줄에 두어 새로 오가는 캐시 줄을 만들지 않는다.
        /// 배포는 세지 않고 객체에 칸도 없다(`SW_DEV_MEMBER( DevCounter )`). 읽는 쪽은 프로파일 카운터뿐이다.
        SW_DEV_MEMBER( DevCounter )
        _joinWaitCount;
        SW_DEV_MEMBER( DevCounter )
        _joinWaitNanos;
        SW_DEV_MEMBER( DevCounter )
        _joinParkCount;
        SW_DEV_MEMBER( DevCounter )
        _idleParkCount;
        SW_DEV_MEMBER( DevCounter )
        _idleClock; ///< 모든 워커의 노는 시간의 합(`ScopedWorkerIdle`). 일과 일 사이를 쉬지 않고 잇는 워커는 더하지 않는다
        SW_DEV_MEMBER( build::PresentInDev<ParallelForSiteTable> )
        _parallelForSiteTable; ///< `parallelFor` 를 부른 자리마다의 청크 수
        /**
         * @brief `clear()` 가 활성 수를 0 으로 놓을 때마다 올리는 세대입니다. 노드는 만들 때의 값을 적어 둡니다(`TaskNode::_clearEpoch`).
         * @details 그 전에 만든 노드가 나중에 버려져도 이미 0 으로 놓은 수를 한 번 더 내리지 않게 가립니다(내리면 0xFFFFFFFF 로 돌아 `waitAll` 이 멈춘다).
         */
        atomic<uint32>           _clearEpoch;
        unique_ptr<TaskNodePool> _nodePool; ///< 태스크 노드 · 태스크 그룹 · 병렬 그룹 풀

        SW_SUBSYSTEM_SLOT( TaskSubsystem, Required, GameVisible );
    };
} // namespace sw
