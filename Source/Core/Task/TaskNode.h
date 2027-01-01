/**
 * @file TaskNode.h
 * @brief TaskSubsystem 의 내부 노드입니다(태스크 · 태스크 그룹 · 병렬 그룹 · 조인 카운터 · 후속 목록).
 * @details 공개 API 가 아닙니다. `Core/Task` 안의 구현 파일만 include 합니다. 바깥에서는 `TaskHandle.h` 의 핸들과
 *          `TaskSubsystem.h` 만 봅니다. 스케줄러(`TaskSubsystem.cpp`) · 풀(`TaskNode.cpp`) · 핸들 구현(`TaskHandle.cpp`)이
 *          같은 노드와 그 풀(`TaskNodePool` — 프레임이 안정되면 힙을 건드리지 않는다)을 다루므로, 셋이 공유하는 정의를 여기 둡니다.
 */
#pragma once
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/Queue/ConcurrentQueue.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/spin_lock.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Memory/MemoryBlock.h"
#include "Core/Memory/MemoryTag.h"
#include "Core/String/fixed_string.h"
#include "Core/Task/LockFreeObjectPool.h"
#include "Core/Task/TaskArgs.h"
#include "Core/Task/TaskHandle.h"
#include "Core/Task/TaskProfileListener.h"

#include <variant>

namespace sw
{
    struct ParallelForSite;
    struct ParallelGroup;
    struct TaskNode;

    class TaskSubsystem;
    class TaskNodePool;

    /**
     * @brief 병렬 그룹의 부모가 시작 조건(제출 + 선행)을 채웠을 때 띄울 그룹입니다.
     * @details 부모의 의존 수가 0 이 되는 순간 티켓을 올립니다(`TaskSubsystem::resolveDependency` → `launchParallelGroup`) — README 의
     *          "만들기 → 의존 연결 → 제출" 순서대로, 부모 태스크에 건 `runAfter` 와 취소를 본문(청크)도 따릅니다. 만드는 순간 올리면
     *          그것들을 무시합니다. 부모의 완료는 그룹이 끝난 뒤 제 실행 스레드에서 합니다.
     */
    struct ParallelGroupLaunch
    {
        ParallelGroup* _pGroup{ nullptr };
        uint32         _ticketCount{ 0 };
    };

    /**
     * @struct JoinCounter
     * @brief 남은 수와 대기자 하나를 한 워드에 담은 조인 카운터입니다.
     * @details 하위 32비트는 남은 수, 상위 32비트는 대기자 슬롯 + 1(0 이면 없음)입니다. 마지막으로 끝내는 쪽의 CAS 하나가
     *          "0 이 됐는가" 와 "누구를 깨울까" 에 함께 답하고 대기자 슬롯을 비웁니다. 그 뒤로는 이 워드를 다시 건드리지 않습니다. 대기자
     *          등록도 같은 워드의 CAS 라서 "등록했는데 이미 끝났다" 는 경우를 놓치지 않습니다.
     */
    struct JoinCounter
    {
        static constexpr uint64 kCountMask   = 0xFFFFFFFFull;
        static constexpr uint32 kWaiterShift = 32;

        enum class RegistrationResult : uint8
        {
            Registered,  ///< 이 스레드가 대기자로 등록됐다(또는 이미 등록돼 있었다)
            AlreadyDone, ///< 남은 것이 없다. 잠들 필요가 없다
            Busy,        ///< 다른 스레드가 대기자 슬롯을 잡고 있다. 브로드캐스트로 깨우는 방식으로 넘어간다
        };

        atomic<uint64> _packed{ 0 };

        void   reset() { _packed.store( 0, std::memory_order_relaxed ); }
        uint32 getPending() const { return static_cast<uint32>( _packed.load( std::memory_order_acquire ) & kCountMask ); }

        /** @brief 남은 수를 @p count 만큼 올리고 이전의 남은 수를 반환합니다. */
        uint32 addPending( uint32 count )
        {
            return static_cast<uint32>( _packed.fetch_add( count, std::memory_order_acq_rel ) & kCountMask );
        }

        /**
         * @brief @p count 개를 끝냅니다. 마지막이면 대기자 칸까지 비우고, 이전 워드를 반환합니다.
         * @details 반환값이 같은 @p count 로 `isLastFinish` 를 만족하면 이 호출이 마지막이고, `getWaiterSlotPlusOne` 이 깨울 대기자(+1)입니다.
         */
        uint64 finish( uint32 count )
        {
            uint64 current = _packed.load( std::memory_order_relaxed );
            for ( ;; )
            {
                const uint64 pending = current & kCountMask;
                SW_ASSERT( pending >= count );
                const uint64 next = ( pending == count ) ? 0 : ( current - count );
                if ( _packed.compare_exchange_weak( current, next, std::memory_order_acq_rel, std::memory_order_relaxed ) )
                    return current;
            }
        }

        /** @brief @p count 개를 끝낸 `finish` 가 반환한 워드가 "마지막을 끝냈다" 를 뜻하는지 확인합니다. */
        static bool isLastFinish( uint64 packedBeforeFinish, uint32 count ) { return ( packedBeforeFinish & kCountMask ) == count; }
        /** @brief `finish` 가 반환한 워드에 적힌 대기자 슬롯 + 1 입니다(0 이면 없음). */
        static uint32 getWaiterSlotPlusOne( uint64 packedBeforeFinish ) { return static_cast<uint32>( packedBeforeFinish >> kWaiterShift ); }

        /** @brief 이 스레드(슬롯 + 1)를 대기자로 등록합니다. 남은 것이 없거나 다른 대기자가 있으면 그렇다고 알려 줍니다. */
        RegistrationResult tryRegisterWaiter( uint32 slotPlusOne )
        {
            uint64 current = _packed.load( std::memory_order_acquire );
            for ( ;; )
            {
                if ( ( current & kCountMask ) == 0 )
                    return RegistrationResult::AlreadyDone;
                const uint32 waiter = static_cast<uint32>( current >> kWaiterShift );
                if ( waiter == slotPlusOne )
                    return RegistrationResult::Registered;
                if ( waiter != 0 )
                    return RegistrationResult::Busy;
                const uint64 next = current | ( static_cast<uint64>( slotPlusOne ) << kWaiterShift );
                if ( _packed.compare_exchange_weak( current, next, std::memory_order_acq_rel, std::memory_order_acquire ) )
                    return RegistrationResult::Registered;
            }
        }
    };

    /**
     * @brief 태스크 그룹의 준비 목록(`TaskGroup::_listReady`)에 드는 항목입니다. 태스크 노드와 병렬 그룹이 제 것을 하나씩 품으므로 등록에 할당이 없습니다.
     * @details 둘 중 하나만 채워져 있습니다. `_listIndex` 는 태스크 그룹의 잠금 아래에서만 읽고 씁니다(목록 가운데서 바로 빼려고 든다).
     */
    struct TaskGroupReadyItem
    {
        TaskNode*      _pNode{ nullptr };
        ParallelGroup* _pParallelGroup{ nullptr };
        uint32         _listIndex{ constant::InvalidIndex::kUint32 };
    };

    /** @brief 동시에 살아 있는 병렬 그룹 수의 상한입니다(청크 수가 아닙니다). 넘치면 힙을 씁니다. */
    constexpr uint32 kParallelGroupPoolCapacity = 512;
    using ParallelGroupPool                     = LockFreeObjectPool<ParallelGroup, kParallelGroupPoolCapacity>;

    /**
     * @struct ParallelGroup
     * @brief 병렬 for 하나입니다(본문 · 범위 · 다음 청크 카운터 · 청크 조인).
     * @details 청크마다 태스크 노드를 만들지 않습니다. 큐에는 티켓 몇 장(워커 수 이하)만 들어가고, 티켓을 가져간 스레드는
     *          `_nextChunkStart` 를 올려 가며 남은 청크를 모두 실행합니다. 청크 하나의 비용이 원자 덧셈 하나입니다. 먼저 끝난
     *          스레드가 남은 청크를 이어서 가져가므로 부하 균형이 저절로 맞습니다(Unreal ParallelFor · TBB 와 같은 방식).
     *
     *          합류는 청크를 셉니다 — 티켓이 아닙니다. `_join` 은 아직 끝나지 않은 청크 수이고, 마지막 청크를 끝낸 스레드가 대기자를 깨우고 부모의 의존성을
     *          풉니다. 아무도 집지 않은 티켓은 합류를 늦추지 않습니다. 예전에는 티켓을 세어, 워커가 모두 긴 일을 하는 동안 호출 스레드가 자기 티켓이 큐에서 나올
     *          때까지 앞에 선 남의 일(수 ms)을 대신 돌았습니다(언리얼 `ParallelFor` 도 시작하지 않은 도우미 태스크를 기다리지 않는다).
     *          늦게 나온 티켓은 남은 청크가 없는 것을 보고 참조만 놓으므로 그룹은 풀(바닥나면 힙)에 있고 참조 수(`_refCount`)로 삽니다. 어디로 돌려줄지는
     *          풀이 주소로 가립니다(`LockFreeObjectPool::isOwnerOf`).
     */
    struct ParallelGroup
    {
        SW_DEV_MEMBER( build::PresentInDev<const ParallelForSite*> )
        _pSite{};                         ///< 청크 수를 셀 `parallelFor` 자리. `emplaceParallel*` 은 세지 않아 null
        ParallelBlockDelegate _blockBody; ///< `emplaceParallelBlock` 용 사본
        ParallelTaskDelegate  _indexBody; ///< `emplaceParallel` 용 사본
        /**
         * @brief 청크마다 부를 블록 본문입니다. null 이면 `_indexBody` 를 인덱스마다 부릅니다.
         * @details `parallelFor` 은 호출하는 쪽의 델리게이트(호출이 끝날 때까지 살아 있다)를, `emplaceParallelBlock` 은 자기
         *          사본(`_blockBody`)을 가리킵니다. 그래서 청크 실행의 분기가 블록 · 인덱스 둘뿐입니다. 청크를 가져간 뒤에만 읽습니다 — 늦은 티켓이
         *          나올 때는 호출한 쪽의 델리게이트가 이미 없습니다.
         */
        const ParallelBlockDelegate* _pBlockBody{ nullptr };
        uint32                       _rangeEnd{ 0 };
        uint32                       _chunkSize{ 1 };
        uint32                       _chunkCount{ 0 };
        Priority                     _priority{ Priority::Normal };    ///< 티켓이 서는 줄(만든 태스크의 우선순위 — 언리얼 `ETaskPriority::Inherit`)
        MemoryTag                    _memoryTag{ MemoryTag::Unknown }; ///< 그룹을 만든 스레드의 할당 태그. 청크를 실행하는 동안 그 스레드의 태그가 된다
        TaskNode*                    _pParent{ nullptr };              ///< `emplaceParallel*`: 청크가 모두 끝나면 의존성을 풀 부모(참조를 하나 잡는다). `parallelFor` 은 null
        atomic<uint32>               _refCount{ 0 };                   ///< 큐에 든 티켓 수 + (`parallelFor` 이면) 호출 스레드 + 준비 목록에서 가져가 돕는 스레드
        TaskGroupReadyItem           _readyItem{ nullptr, this };      ///< 부모가 태스크 그룹에 들었으면 청크가 끝날 때까지 그 그룹의 준비 목록에 든다
        /** @brief 다음에 가져갈 청크의 시작입니다. 64비트인 이유: 티켓마다 끝을 지나서 한 번 더 더하므로 32비트는 넘칠 수 있습니다. */
        alignas( constant::memory::kCacheLineBytes ) atomic<uint64> _nextChunkStart{ 0 };
        alignas( constant::memory::kCacheLineBytes ) JoinCounter _join; ///< 아직 끝나지 않은 청크 수 + 기다리는 스레드
    };

    /**
     * @class TaskDebugName
     * @brief 태스크 · 태스크 그룹의 디버그 · 프로파일 이름 칸입니다. 배포는 칸이 없고 빈 글을 돌려준다 — 두 노드가 `#if` 를 따로 두지 않게 한 곳에 모았다.
     */
    class TaskDebugName
    {
        SW_DEV_MEMBER_GUARD( TaskDebugName )

    public:
        /** @brief 이름을 담습니다(넘치면 글자 경계에서 잘라 표지를 붙인다). 풀에서 다시 쓰는 노드라 빈 이름도 덮어쓴다. */
        void assign( [[maybe_unused]] string_view name )
        {
#if !defined( SW_SHIPPING )
            _text.assignTruncated( name );
#endif
        }
        /** @brief 이름입니다. 없으면(배포 포함) 빈 글입니다. */
        const utf8* c_str() const
        {
#if !defined( SW_SHIPPING )
            return _text.c_str();
#else
            return "";
#endif
        }

    private:
#if !defined( SW_SHIPPING )
        fixed_string<TaskProfileListener::kNameCapacity> _text;
#endif
    };

    /**
     * @brief 태스크 그룹입니다. 여러 태스크의 완료를 함께 기다리는 단위로, 매니저의 풀에서 오고 침입형 참조 계수로 수명을 관리합니다.
     * @details 태스크 그룹은 남은 수만 셉니다. 태스크를 붙들지 않습니다. 태스크의 수명은 핸들과 큐가 잡은 참조가 정하고,
     *          태스크 그룹은 완료 통지가 올 곳일 뿐입니다(태스크 목록을 들지 않으므로 `addTask` 마다 잠금 · 참조 계수 왕복이 없습니다).
     *
     *          참조는 두 쪽이 잡습니다. 핸들 사본과, 남은 태스크가 있는 동안의 태스크 그룹 자신입니다(0→1 에서 잡고 1→0 에서
     *          놓습니다). 태스크 노드는 참조를 잡지 않습니다. 노드의 `_pParentTaskGroup` 는 남은 태스크가 있는 동안만 유효하고,
     *          그동안은 태스크 그룹이 스스로를 잡고 있으므로 안전합니다. 대기자는 마지막 태스크가 브로드캐스트로
     *          깨웁니다(`_join` 의 대기자 칸은 병렬 그룹만 쓴다). 뮤텍스도 조건 변수도 없습니다.
     *
     *          큐에 들어간 제 항목은 `_listReady` 로도 찾습니다. 큐에서만 꺼내면 기다리는 스레드가 앞에 선 남의 일(Jolt 잡 · 오디오 렌더)을 대신 돌아야
     *          제 태스크에 닿습니다. 목록은 참조를 잡지 않습니다 — 큐가 잡고 있고, 큐에서 꺼낸 쪽이 놓기 전에 목록에서 뺍니다(`removeReady`).
     */
    struct TaskGroup
    {
        JoinCounter   _join;
        atomic<int32> _refCount{ 0 };
        TaskNodePool* _pPool{ nullptr };
        SW_DEV_MEMBER( TaskDebugName )
        _name; ///< 디버그 · 프로파일 이름(`createTaskGroup( name )`). 비어 있으면 대기 구간을 내지 않는다

        void retain() { _refCount.fetch_add( 1, std::memory_order_relaxed ); }
        /** @brief 마지막 참조가 놓이면 풀로 돌아갑니다. */
        void release();

        /** @brief 큐에 넣을 항목을 준비 목록에 올립니다. 큐에 넣기 **전에** 부릅니다(꺼낸 쪽이 먼저 빼려 들면 목록에 남는다). */
        void addReady( TaskGroupReadyItem& item );
        /** @brief 준비 목록에서 뺍니다. 기다리는 스레드가 이미 가져갔으면 아무 일도 없습니다. */
        void removeReady( TaskGroupReadyItem& item );
        /**
         * @brief 기다리는 스레드가 대신 돌 이 그룹의 항목 하나를 가져갑니다(없으면 nullptr).
         * @details 태스크 노드면 실행할 권리(`TaskNode::_bClaimed`)와 참조 하나를, 병렬 그룹이면 참조 하나를 함께 얻습니다. 부르는 쪽이 실행한 뒤 놓습니다.
         */
        [[nodiscard]] TaskGroupReadyItem* tryTakeReady();
        /** @brief 준비 목록을 비웁니다. `clear` 가 큐를 버리면 목록의 포인터는 이미 풀로 돌아간 것이라 읽지 않습니다. */
        void clearReady();

    private:
        spin_lock                              _readyLock;
        vector<TaskGroupReadyItem*> _listReady SW_GUARDED_BY( _readyLock ); ///< 큐에 있고 아직 아무도 돌리지 않은 태스크 + 청크가 남은 병렬 그룹
    };

    /**
     * @struct TaskNode
     * @brief 사용자에게 보이는 태스크 하나입니다. 핸들 · 태스크 그룹 · 후속 태스크 · 활성 수가 모두 여기에 연결됩니다.
     */
    struct TaskNode
    {
        /**
         * @brief 임의의 매개변수 팩(TaskArgs)과 함께 호출되는 델리게이트 페이로드입니다.
         */
        struct ArgsPayload
        {
            TaskArgsDelegate _delegate;
            TaskArgs         _args;
        };

        /**
         * @brief 타입을 지운 태스크 호출 대상 variant 입니다. 병렬 본문은 여기 없고 그룹이 가집니다.
         */
        using Callable = std::variant<
            std::monostate,
            TaskDelegate,
            ArgsPayload,
            ParallelGroupLaunch>;

        /**
         * @struct InlineSuccessorList
         * @brief 후속 태스크 목록입니다. 넷까지는 노드 안 인라인 버퍼(`small_vector`)라 힙 할당이 없다. 닫힘 표시와 잠금을 함께 든다.
         */
        struct InlineSuccessorList
        {
            static constexpr uint32 kInlineCapacity = 4;

            small_vector<TaskNode*, kInlineCapacity> _listNode;
            bool                                     _bClosed{ false }; ///< 이 태스크가 끝나 후속을 이미 풀었다. 더 붙일 수 없다(`tryPushBack` 이 false)
            mutable spin_lock                        _lock;

            void unlock() const noexcept SW_RELEASE_LOCK( _lock ) { _lock.unlock(); }

            /**
             * @brief 후속을 붙입니다. 이 태스크가 이미 끝나 목록이 닫혔으면 붙이지 않고 false 를 돌려줍니다.
             * @details 닫힘을 모르는 `push_back` 이면 끝나 가는 태스크에 `runBefore` · `whenAll` 로 후속을 붙일 때, 완료 쪽이 이미 목록을
             *          훑은 뒤라 후속이 영영 풀리지 않거나(유실), 붙이는 쪽이 의존 수를 올리기 전에 완료 쪽이 내려 너무 일찍 돕니다.
             *          언리얼 `FGraphEvent::AddSubsequent` 도 같은 방식(닫힌 목록 = 이미 끝남)입니다.
             */
            [[nodiscard]] bool tryPushBack( TaskNode* pNode )
            {
                lock();
                if ( _bClosed )
                {
                    unlock();
                    return false;
                }
                _listNode.push_back( pNode );
                unlock();
                return true;
            }

            /**
             * @brief 지금 붙어 있는 후속을 @p outList 뒤에 덧붙입니다(목록은 닫지 않고 바꾸지 않는다).
             * @details 사이클 검사(`TaskHandle::runBefore`)가 후속을 따라가려고 씁니다. 잠금은 복사하는 동안만 잡고 놓으므로,
             *          부르는 쪽이 다른 노드의 잠금을 겹쳐 잡지 않습니다. 후속 노드는 이 목록이 참조를 잡고 있어 이 노드가 살아 있는 동안 유효합니다.
             */
            void appendTo( vector<TaskNode*>& outList ) const
            {
                lock();
                for ( TaskNode* pNode : _listNode )
                {
                    outList.push_back( pNode );
                }
                unlock();
            }

            /** @brief 목록을 닫고(이후 `tryPushBack` 은 false) 닫기 전에 붙은 후속마다 func 를 부릅니다. 완료 경로가 한 번 부릅니다. */
            template <typename Func>
            void closeAndForEach( Func&& func )
            {
                // 잠금 밖에서 부르려고 사본을 뜬다(넷까지는 사본도 인라인이다). 닫힌 뒤로는 목록이 바뀌지 않는다.
                small_vector<TaskNode*, kInlineCapacity> listCopy;
                lock();
                _bClosed = true;
                listCopy = _listNode;
                unlock();

                for ( TaskNode* pNode : listCopy )
                {
                    func( pNode );
                }
            }

            /** @brief 목록의 모든 참조를 놓고 비웁니다. */
            void clearAndRelease();

        private:
            void lock() const noexcept SW_ACQUIRE_LOCK( _lock ) { _lock.lock(); }
        };

        SW_DEV_MEMBER( TaskDebugName )
        _name; ///< 디버깅 · 프로파일링 이름
        InlineSuccessorList _successors;
        /**
         * @brief `whenAny` 트리거만 채우는 숨은 후속입니다(트리거가 후속의 의존 수를 직접 내리는 간선 — 후속 목록에 없다). 참조를 하나 잡는다.
         * @details 완료 경로는 이 칸을 읽지 않는다. 사이클 검사(`runBefore` 의 `canReachThroughSuccessors`)만 의존 잠금 아래에서 따라가
         *          "입력 → 트리거 → 후속 → 입력" 을 거부한다. 트리거를 목록에 걸기 전에 적고(그 `runBefore` 의 잠금이 공개한다), 노드가 풀로 돌아갈 때 놓는다.
         */
        TaskNode*  _pAnyOfSuccessor{ nullptr };
        Callable   _callable;
        TaskGroup* _pParentTaskGroup{ nullptr }; ///< 남은 태스크가 있는 동안만 유효하다. 그동안 태스크 그룹이 스스로를 잡고 있다

        atomic<int32> _unresolvedDependencies{ 1 }; ///< 1 = 빌더 의존성(`submit` 이 해제한다) + 선행 태스크 수 + 병렬 그룹 1

        /**
         * @brief 큐에 한 번 넣었는지입니다. 두 번 넣지 않게 막는 문 하나입니다.
         * @details 의존성 수는 0 을 한 번만 지나지만, 이미 제출한 태스크에 `runBefore` 로 선행을 더 걸면 수가 다시 올랐다가
         *          내려와 한 번 더 0 을 봅니다. 상태 기계는 두지 않습니다(밖에서 물을 수 있는 "끝났나" 는 `TaskHandle::isCompleted` 가
         *          `_pendingChildren` 으로 답합니다).
         */
        atomic<bool> _bScheduled{ false };
        /** @brief 실행할 스레드가 정해졌는지입니다. 큐와 태스크 그룹의 준비 목록 두 곳에서 꺼낼 수 있어, 먼저 참으로 바꾼 쪽만 돌리고 진 쪽은 제 참조만 놓는다. */
        atomic<bool> _bClaimed{ false };
        /** @brief `submit` 으로 빌더 의존을 풀었는지입니다. 선행을 기다리느라 아직 큐에 없는 노드도 참이다(`_bScheduled` 는 거짓). */
        atomic<bool> _bSubmitted{ false };
        atomic<bool> _bCancelled{ false };
        /**
         * @brief `_callable` 이 `ParallelGroupLaunch` 인 부모인지입니다. 시작 조건을 채운 스레드가 꺼내며 내린다.
         * @details `resolveDependency` 는 후속 노드가 이미 돌고 있을 수도 있는 때(제출 뒤 `runBefore`)에도 불린다. 그때 `_callable` 을 읽으면
         *          완료 처리의 `_callable` 비우기와 데이터 레이스다. 그래서 변수 본체 대신 이 원자 값으로 가른다.
         */
        atomic<bool> _bParallelGroupParent{ false };

        /**
         * @brief 이 노드가 든 풀입니다(슬랩을 만들 때 한 번 정한다). 매니저는 풀이 압니다(`TaskNodePool::getOwner`).
         * @details 노드가 매니저를 직접 가리키지 않는 까닭: 핸들이 매니저보다 오래 살면 풀이 그 핸들들이 책임지고 남고(`detachOwner`),
         *          그때 매니저가 사라졌다는 것을 노드마다 고치지 않고 풀 하나가 알린다.
         */
        TaskNodePool* _pPool{ nullptr };
        /** @brief 이 태스크를 본문 안에서 만든 태스크. 그쪽이 이 태스크의 완료를 기다린다. 완료 경로가 비우는 동시에 사이클 검사(`runBefore`)가 읽으므로 원자 값이다. */
        atomic<TaskNode*> _pParent{ nullptr };
        uint32            _clearEpoch{ 0 }; ///< 만들 때의 `TaskSubsystem::_clearEpoch`. `clear()` 가 활성 수를 0 으로 놓은 뒤의 노드를 가린다
        /**
         * @brief 본문 하나 + 아직 끝나지 않은 자식 수입니다. 0 으로 내리는 쪽(본문이든 마지막 자식이든)이 완료를 처리합니다.
         * @details 주의: "자식 수" 와 "상태 = 자식 대기" 를 따로 두면, 본문이 상태를 적고 자식 수를 읽는 사이에 마지막 자식이 수를 내리고
         *          상태를 읽어 둘 다 완료를 처리할 수 있습니다. 본문 자신을 1 로 세어 두면 카운터 하나로 끝나고 seq_cst 도 필요 없습니다. `TaskHandle::isCompleted` 도 이 값이 0 인지를 봅니다.
         */
        atomic<int32>      _pendingChildren{ 1 };
        atomic<int32>      _refCount{ 1 };
        TaskThreadAffinity _affinity = TaskThreadAffinity::Any;
        Priority           _priority{ Priority::Normal };
        /**
         * @brief 만든 스레드의 할당 태그입니다. 본문을 실행하는 동안 실행 스레드의 태그가 됩니다(워커의 로드가 Unknown 으로 새지 않게).
         * @details 마지막 카운터 뒤의 패딩 영역에 둡니다 — 노드 크기가 늘지 않습니다(프레임마다 수백 개를 기록하는 노드다).
         */
        MemoryTag          _memoryTag{ MemoryTag::Unknown };
        TaskGroupReadyItem _readyItem{ this, nullptr }; ///< 큐에 든 동안 태스크 그룹의 준비 목록에 드는 칸

        /** @brief @p item(제 것이거나 제가 기다리는 병렬 그룹의 것)을 제 태스크 그룹의 준비 목록에 올립니다(`TaskGroup::addReady`). 그룹에 들지 않았으면 아무 일도 없습니다. */
        void addToGroupReady( TaskGroupReadyItem& item )
        {
            if ( _pParentTaskGroup != nullptr )
                _pParentTaskGroup->addReady( item );
        }
        /** @brief `addToGroupReady` 로 올린 @p item 을 뺍니다(`TaskGroup::removeReady`). */
        void removeFromGroupReady( TaskGroupReadyItem& item )
        {
            if ( _pParentTaskGroup != nullptr )
                _pParentTaskGroup->removeReady( item );
        }

        void retain() { _refCount.fetch_add( 1, std::memory_order_relaxed ); }
        /**
         * @brief 참조가 하나라도 남아 있을 때만 하나를 더 잡습니다(자유 노드 `_refCount == 0` 은 되살리지 않는다).
         * @details 노드를 가리키는 핸들 없이 풀을 훑는 진단(`TaskNodePool::describeFirstUnfinished`)이 쓴다. 성공하면 `release` 로 짝을 맞춘다.
         */
        [[nodiscard]] bool tryRetain()
        {
            int32 current = _refCount.load( std::memory_order_relaxed );
            while ( current > 0 )
            {
                if ( _refCount.compare_exchange_weak( current, current + 1, std::memory_order_acq_rel, std::memory_order_relaxed ) )
                    return true;
            }
            return false;
        }
        /** @brief 마지막 참조가 놓이면 풀로 돌아갑니다(매니저가 살아 있으면 매니저를 거친다). */
        void release();
        /** @brief 선행 하나가 채워졌음을 알립니다. 마지막이었으면 소유 매니저가 큐에 넣습니다. */
        void resolveOneDependency();
    };

    /**
     * @class TaskNodePool
     * @brief 태스크 노드는 64개 슬랩으로, 태스크 그룹은 소유 목록 + 자유 목록으로, 병렬 그룹은 lock-free 풀로 재사용합니다.
     * @details 매니저가 소유하지만, 매니저가 사라질 때 핸들이 쥔 노드 · 태스크 그룹이 남아 있으면 그 핸들들의 책임이 됩니다(`detachOwner`).
     *          나가 있는 노드 · 태스크 그룹 수를 늘 세고(`_liveCount`), 떼어진 뒤 마지막으로 돌아온 것이 풀을 소멸시킵니다.
     *          매니저가 사라질 때 슬랩을 훑어 세면 세는 도중 돌아온 노드가 셈과 떼기 표시 중 한쪽에만 걸려 풀이 새므로, 할당 · 반납마다 원자 연산 하나를 치르고 늘 센다.
     */
    class TaskNodePool
    {
    public:
        /** @brief @p pOwner 가 소유하는 풀입니다. 노드는 매니저를 이 풀로 찾습니다(`getOwner`). */
        explicit TaskNodePool( TaskSubsystem* pOwner );
        /**
         * @brief 태스크 슬랩을 돌려줍니다. 태스크 그룹은 `_listTaskGroupAll` 이 소유하므로 여기서 할 일이 없습니다.
         * @details 슬랩은 `MemoryBlock` 하나에 원소 64개를 한 번에 잡고 placement new 로 만듭니다. 블록은 형식이 풀지만 원소의 소멸자는
         *          블록이 모르므로 여기서 먼저 부릅니다.
         */
        ~TaskNodePool();

        TaskNodePool( const TaskNodePool& )            = delete;
        TaskNodePool& operator=( const TaskNodePool& ) = delete;

        /** @brief 태스크 노드를 꺼내 기본 상태로 되돌려 줍니다(소유자 · 이름 · 호출 대상은 부르는 쪽이 채웁니다). */
        TaskNode* allocate();
        /** @brief 태스크 노드를 비우고 돌려줍니다(후속 태스크의 참조를 놓고 호출 대상을 파괴합니다). */
        void free( TaskNode* pNode );

        /** @brief 태스크 그룹 노드를 꺼냅니다. 풀에 남은 것이 없을 때만 새로 만듭니다(늘어난 용량은 그 뒤로도 남습니다). */
        TaskGroup* allocateTaskGroup();
        /** @brief 마지막 참조가 놓인 태스크 그룹을 돌려줍니다. */
        void freeTaskGroup( TaskGroup* pTaskGroup );
        /** @brief 강제 정리(`clear`)용입니다. 남은 태스크가 있는 태스크 그룹의 수를 비우고 그 참조를 놓습니다(핸들의 참조는 둔다). 아무것도 돌고 있지 않을 때만 부르십시오. */
        void resetAllTaskGroups();

        /** @brief 병렬 그룹을 꺼냅니다. 풀이 비어 있으면 힙에서 만듭니다. */
        ParallelGroup* allocateGroup();
        /** @brief 병렬 그룹을 돌려줍니다. 풀의 주소면 풀로, 아니면 힙으로 돌려줍니다. */
        void freeGroup( ParallelGroup* pGroup );

        /**
         * @brief 아직 끝나지 않은 태스크 하나의 이름입니다(없으면 빈 문자열, Shipping 은 이름이 없다). 대기 시간 초과 때 원인을 로그에 적는 진단용입니다.
         * @details 슬랩을 훑어 제출됐고(`_bScheduled`) 본문이 안 끝난(`_pendingChildren` > 0) 이름 있는 노드를 찾는다. 만들기만 하고 제출하지 않은 노드는 잡히지 않는다.
         *          이름은 노드의 참조를 하나 잡은 뒤(`TaskNode::tryRetain`)에 읽는다 — 참조가 있는 동안 노드는 풀로 돌아가 이름이 지워지거나 새 태스크로 쓰이지 않고,
         *          제출 뒤에는 이름이 바뀌지 않으므로 이름 읽기에 데이터 레이스가 없다. 오류 경로에서만 부른다.
         */
        [[nodiscard]] string describeFirstUnfinished( const TaskGroup* pTaskGroup );

        /** @brief 노드를 낸 매니저입니다. 매니저가 사라졌으면(`detachOwner` 뒤) nullptr 입니다. */
        TaskSubsystem* getOwner() const { return _pOwner.load( std::memory_order_acquire ); }
        /**
         * @brief 매니저가 사라질 때 부릅니다(`shutdown` 뒤, 아무것도 돌지 않을 때). 매니저를 잊고, 아직 나가 있는 노드 · 태스크 그룹이 있는지 봅니다.
         * @return 남은 것이 없으면 true — 소유자가 지금 지웁니다. false 면 소유자는 풀을 놓고(지우지 않고), 마지막 참조가 풀을 소멸시킵니다.
         */
        [[nodiscard]] bool detachOwner();

        /**
         * @brief 의존 간선을 거는 일(사이클 검사 + 후속 목록에 붙이기)을 한 번에 하나씩만 하게 하는 잠금입니다.
         * @details 두 스레드가 `A→B` 와 `B→A` 를 동시에 걸면 각자 검사할 때 상대 간선이 아직 없어 둘 다 통과합니다. 검사와 붙이기를
         *          같은 잠금 안에 두어야 사이클 검사가 정확합니다. 간선을 거는 일은 드물어(만드는 단계) 경합 비용은 무시할 만합니다.
         *          풀마다 하나라서 전역 상태가 아니고, 매니저가 사라진 뒤에도(핸들이 노드를 쥔 동안) 풀과 함께 삽니다.
         *          잠금 안에서는 후속 목록의 스핀락을 한 번에 하나만 잡습니다(그 반대로 이 잠금을 잡는 곳은 없다 — 순서 역전 없음).
         */
        mutex& getDependencyMutex() { return _dependencyMutex; }

    private:
        /** @brief 노드 · 태스크 그룹 하나가 자유 목록으로 돌아온 뒤 나가 있는 수를 내립니다. 떼어진 풀의 마지막이면 풀을 소멸시킵니다. */
        void releaseLiveReference();

    private:
        static constexpr uint32 kSlabSize          = 64;
        static constexpr uint32 kFreeQueueCapacity = 4096;        ///< 돌아온 노드를 락 없이 받는 큐의 칸 수. 넘치면 `_listOverflowFree`
        static constexpr uint32 kDetachedBit       = 0x80000000u; ///< `_liveCount` 의 맨 위 비트. `detachOwner` 가 세운다

        ConcurrentQueue<TaskNode*, kFreeQueueCapacity> _freeQueue;
        atomic<TaskSubsystem*>                         _pOwner; ///< 노드를 낸 매니저. `detachOwner` 뒤 nullptr. 핸들을 놓는 임의 스레드가 읽는다
        vector<TaskNode*> _listOverflowFree            SW_GUARDED_BY( _slabMutex );
        vector<MemoryBlock> _listSlab                  SW_GUARDED_BY( _slabMutex ); ///< 64개 슬랩의 바이트 블록. 소유한다(노드의 소멸은 `~TaskNodePool`)
        mutex                                          _slabMutex;
        vector<TaskGroup*> _listTaskGroupFree          SW_GUARDED_BY( _taskGroupMutex ); ///< 돌아온 태스크 그룹. 다음 createTaskGroup 가 먼저 꺼내 쓴다. 빌려 쓰는 것이라 소유하지 않는다
        /**
         * @brief 지금까지 만든 태스크 그룹 전부입니다. 소유합니다.
         * @details 소유를 타입으로 적어 풀 소멸자에서 지우기를 빠뜨릴 수 없게 합니다(raw 포인터 목록이면 그 누락은 LeakSanitizer 만
         *          잡습니다). 꺼내 쓰는 쪽(`_listTaskGroupFree`)은 raw 포인터라 할당 경로에 간접 참조가 늘지 않습니다.
         */
        vector<unique_ptr<TaskGroup>> _listTaskGroupAll SW_GUARDED_BY( _taskGroupMutex );
        mutex                                           _taskGroupMutex;
        atomic<uint32>                                  _liveCount;       ///< 나가 있는 노드 · 태스크 그룹 수 + 떼기 표시(`kDetachedBit`)
        mutex                                           _dependencyMutex; ///< 의존 간선 검사 + 붙이기를 직렬화한다(`getDependencyMutex`)
        ParallelGroupPool                               _groupPool;
    };
} // namespace sw
