/**
 * @file StructuralChangeBuffer.h
 * @brief 틱 중 규칙 — 구조 동결 플래그, 틱이 미룬 구조 변경 · 틱 뒤 작업의 큐, 그것을 비우는 순서, 지금 틱하는 오브젝트(스레드별)입니다.
 * @details 유니티 DOTS `EntityCommandBuffer` 의 자리입니다 — 병렬 틱(잡)이 구조 변경을 기록하고, 정해진 동기화 지점(`flush`)에서 게임 스레드가
 *          (디스패치, 쓴 오브젝트, 부른 순서) 순으로 재생합니다(`DeferredDelegateQueue`). `GameObjectManager` 가 소유하고, 게임이 부르는 API(`executeOrDeferPostTick` · `isStructuralMutationFrozen` …)는
 *          매니저가 같은 이름으로 전달합니다.
 *
 *          동결 구간은 `ScopedStructuralFreeze` 하나로만 엽니다. 종류가 둘입니다. 병렬 틱(`ParallelTick`, 틱 디스패치)은 구조 변경을 모두 미루고
 *          트랜스폼을 읽기 전용으로 둡니다(`isFrozen`). 콜백(`Callback`, 고정 스텝 그룹 · 물리 사건 · 애니메이션 알림처럼 날 포인터 목록을 든 채
 *          사용자 코드를 부르는 자리)은 컴포넌트 해체만 미룹니다(`isComponentDestroyDeferred`). 둘 다 지운 컴포넌트를 삭제 대기로 두었다가 파괴
 *          단계에서 해체합니다(언리얼 PendingKill · 유니티 프레임 끝 `Destroy` 와 같은 지연 파괴).
 *
 *          비우는 순서는 `flush` 한 함수가 갖습니다 — 구조 변경(같은 오브젝트는 부른 순서) → 틱 중 트랜스폼 쓰기 → 틱 뒤 큐 → 병합 → 시작. 주의: 큐를 종류마다
 *          나누거나 각 단위가 자기 큐를 자기 시점에 비우게 하면, 틱 안에서 씬 컴포넌트를 붙이고(미뤄짐) 이어 부모에 붙일 때 부착이 먼저 돌아
 *          붙일 씬 컴포넌트가 없고, 쓰기가 미룬 `KeepWorld` 부착보다 먼저 적용되어 부착이 로컬 값을 다시 구해 덮는다.
 *
 *          스레드별 상태(지금 틱하는 오브젝트 · 쓰기의 주인)는 Engine 의 TU 하나에 있습니다. 헤더의 `inline thread_local` 로 옮기면 모듈마다
 *          칸이 생겨, 게임 모듈이 인스턴스화한 세터가 엔진이 채운 칸을 보지 못합니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/Queue/LockedSwapQueue.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"

#include "Engine/World/Object/GameObject/ComponentHandle.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

#include <variant>

namespace sw
{
    class Component;
    class GameObject;
    class GameObjectManager;
    class SceneTransformHierarchy;
    class TaskSubsystem;

    struct ParallelSchedule;

    /**
     * @struct TickOrderKey
     * @brief 병렬 틱이 남긴 일(미룬 일 · 다른 오브젝트의 트랜스폼 쓰기)의 순서 키입니다. 어느 스레드가 돌았는지와 무관하게 직렬로 돈 것과 같은 순서를 준다.
     * @details 차례는 디스패치(파도 · 모드 · 스테이지 — 장벽으로 나뉜 시간 순) → 쓴 오브젝트 → 그 오브젝트가 부른 병렬 for 의 몇 번째인지 → 병렬 for 의 블록 → 넣은 순번이다.
     *          블록 하나는 한 스레드가 번호 순으로 돌므로, 블록 시작 번호 뒤에 넣은 순번을 견주면 청크를 어떻게 잘랐든 항목 번호 순이다(유니티 `EntityCommandBuffer.ParallelWriter` 의
     *          sortKey 를 부르는 쪽이 손으로 넘기는 자리). 틱 밖(디스패치 0)의 일은 맨 앞이고, 같은 스레드가 넣은 것끼리 넣은 시간 순이다.
     */
    struct TickOrderKey
    {
        uint64 _writerID{ 0 };           ///< 쓴 틱의 주인 오브젝트 id(틱 밖이면 0)
        uint64 _parallelForOrdinal{ 0 }; ///< `TickThreadState::_parallelForOrdinal`
        uint64 _sequence{ 0 };           ///< 큐가 매긴 순번. 같은 스레드가 넣은 것끼리 늘 커진다
        uint32 _dispatchOrdinal{ 0 };    ///< `TickThreadState::_dispatchOrdinal`(틱 밖이면 0)
        uint32 _parallelBlockStart{ 0 }; ///< `TickThreadState::_parallelBlockStart`

        /** @brief 이 키의 일이 @p other 의 일보다 먼저면 true 입니다. */
        bool isBefore( const TickOrderKey& other ) const
        {
            if ( _dispatchOrdinal != other._dispatchOrdinal )
                return _dispatchOrdinal < other._dispatchOrdinal;
            if ( _writerID != other._writerID )
                return _writerID < other._writerID;
            if ( _parallelForOrdinal != other._parallelForOrdinal )
                return _parallelForOrdinal < other._parallelForOrdinal;
            if ( _parallelBlockStart != other._parallelBlockStart )
                return _parallelBlockStart < other._parallelBlockStart;
            return _sequence < other._sequence;
        }
        /** @brief 순번만 다르면 true 입니다. 이 스레드가 잇따라 넣은 두 일 사이에 다른 스레드의 일이 끼지 않는다. */
        bool isSameSpan( const TickOrderKey& other ) const
        {
            return _dispatchOrdinal == other._dispatchOrdinal && _writerID == other._writerID && _parallelForOrdinal == other._parallelForOrdinal && _parallelBlockStart == other._parallelBlockStart;
        }
    };

    /**
     * @class DeferredDelegateQueue
     * @brief 병렬 틱이 미룬 일을 담았다가 틱 뒤 게임 스레드에서 `TickOrderKey` 순으로 실행합니다.
     * @details 넣기는 아무 스레드나 합니다 — 스레드 슬롯마다 자기 큐에 넣어(`EngineThreadAccess::getParallelScratchSlot`, 슬롯 잠금은 비우는 쪽과만 겨룬다) 투사체
     *          수천이 한 뮤텍스에 줄 서지 않습니다(유니티 `EntityCommandBuffer.ParallelWriter` 의 스레드별 체인 + sortKey 병합). 비우기는 한 스레드만
     *          하고, 슬롯마다 맞바꿔 모은 뒤 키로 정렬해 잠금 밖에서 실행합니다. 실행 중에 새로 넣은 일은 다음 비우기로 갑니다.
     */
    class SW_API DeferredDelegateQueue
    {
    public:
        using Callback          = Delegate<void()>;
        using ComponentCallback = Delegate<void( Component& )>;
        using ObjectCallback    = Delegate<void( GameObject& )>;
        using SceneCallback     = Delegate<void( GameObjectManager& )>;

        /** @brief 스레드 슬롯 수(`EngineThreadAccess::getParallelScratchSlotCount`)만큼 큐를 잡고, 슬롯을 받지 못한 스레드가 쓸 넘침 큐 하나를 더합니다. */
        DeferredDelegateQueue();
        ~DeferredDelegateQueue();

        DeferredDelegateQueue( const DeferredDelegateQueue& )            = delete;
        DeferredDelegateQueue& operator=( const DeferredDelegateQueue& ) = delete;

        /** @brief 일을 넣습니다. 묶이지 않은 델리게이트는 버립니다. 아무 스레드에서나 부를 수 있습니다. */
        void push( Callback callback );
        /**
         * @brief 돌 때 @p target 을 @p manager 에서 다시 찾아 살아 있으면 @p callback 에 넘기는 일을 넣습니다.
         * @details 대상과 콜백을 항목 칸에 둔다. 둘을 람다 하나에 캡처하면 콜백 델리게이트(64 B)가 인라인 버퍼를 넘는다.
         */
        void push( GameObjectManager& manager, ComponentHandle target, ComponentCallback callback );
        /** @brief 돌 때 오브젝트 @p objectID 를 @p manager 에서 다시 찾아 살아 있으면 @p callback 에 넘기는 일을 넣습니다. */
        void push( GameObjectManager& manager, uint64 objectID, ObjectCallback callback );
        /** @brief 돌 때 쓰기 가능한 @p manager 를 @p callback 에 넘기는 일을 넣습니다(매니저를 캡처하지 않아 호출자 캡처가 인라인 버퍼를 다 쓴다). */
        void push( GameObjectManager& manager, SceneCallback callback );

        /** @brief 지금까지 넣은 일을 넣은 순서대로 실행하고 비웁니다. 실행 중에 넣은 일은 다음 비우기로 갑니다. 한 스레드만 부릅니다. */
        void flush();

        /** @brief 넣은 일이 없는지 봅니다(잠금 아래). 비우는 중인 목록은 보지 않습니다. */
        bool isEmpty() const;

        /** @brief 실행하지 않고 전부 버립니다. */
        void clear();

        /**
         * @brief 이제부터 비우는 동안 콜백마다 프로파일 구간을 엽니다. 컴포넌트 콜백은 `GT.Scene.tick.postTick.type.<대상 형식>`, 나머지는 `GT.Scene.tick.postTick.<콜백 종류>` 입니다.
         * @details 틱 뒤 큐만 켭니다(구조 변경 큐는 같은 `flush` 를 쓰지만 이름이 섞인다). 배포는 아무것도 하지 않습니다.
         */
        void enableCallbackProfile();

    private:
        /**
         * @brief 넣은 일 하나와 그 순서 키입니다. 콜백은 네 종류 가운데 하나다.
         * @details 종류마다 칸을 두면 묶이지 않은 델리게이트 둘(128 B)을 늘 들고 "하나만 묶인다" 를 실행 때 isBound 사슬로 맞췄다 — variant 하나가 종류를 형식으로 든다.
         */
        struct KeyedCallback
        {
            TickOrderKey                                                             _key{};                     ///< 순서 키(`pushKeyed` 가 채운다)
            GameObjectManager*                                                       _pTargetManager{ nullptr }; ///< 대상을 다시 찾거나 넘길 매니저(대상 · 씬 콜백만)
            ComponentHandle                                                          _target{};                  ///< 대상 컴포넌트, 오브젝트 콜백이면 오브젝트 id 만 든다
            std::variant<Callback, ComponentCallback, ObjectCallback, SceneCallback> _callback;
        };

        /** @brief 순서 키를 채운 항목을 이 스레드의 슬롯에 넣습니다. */
        void pushKeyed( KeyedCallback keyed );

        /** @brief 스레드 슬롯 수만큼의 큐를 만듭니다(만들 때 한 번 — 넣는 스레드가 도는 동안 목록이 바뀌지 않는다). */
        static vector<unique_ptr<LockedSwapQueue<KeyedCallback>>> makeSlotList();

    private:
        /// 스레드 슬롯마다의 큐(잠금이 옮겨지지 않게 하나씩 잡는다). 끝 칸이 넘침 큐다.
        /// const 목록이라 여러 스레드가 동시에 칸을 찾아도 읽기다 — 쓰기 접근(`operator[]`)은 경합 검출기가 한 칸씩이 아니라 목록 전체의 쓰기로 본다.
        const vector<unique_ptr<LockedSwapQueue<KeyedCallback>>> _listSlot;
        atomic<uint64>                                           _sequence; ///< 넣은 순번(전역 — 틱 밖 일의 시간 순)
        SW_DEV_MEMBER( ThreadRole )
        _flushThread;                                                        ///< 비우는 스레드 역할 — 꺼내 온 목록은 `flush` 를 도는 스레드만 만진다(잠금이 아니라 분석용 능력)
        vector<KeyedCallback> _listTaken      SW_GUARDED_BY( _flushThread ); ///< 슬롯 하나에서 맞바꿔 온 일(비우는 스레드만)
        vector<KeyedCallback> _listProcessing SW_GUARDED_BY( _flushThread ); ///< 비우는 중인 일(비우는 스레드만)
        struct CallbackScopeTable;
        unique_ptr<CallbackScopeTable> _pCallbackScope; ///< 콜백 구간 지점의 기억. 없으면 구간을 열지 않는다(`enableCallbackProfile`)
    };

    /**
     * @struct TickThreadState
     * @brief 한 스레드가 지금 도는 틱의 상태입니다. 틱 디스패치가 항목을 도는 동안 채우고, 틱 밖에서는 포인터가 모두 nullptr 입니다.
     * @details 틱이 부른 병렬 for 의 본문은 부른 틱의 상태를 물려받는다(`StructuralChangeBuffer::runParallelWithTickState`). 도우미 스레드가 돈 블록도 같은 틱이 한 일이다.
     */
    struct TickThreadState
    {
        const GameObject* _pTickingObject{ nullptr }; ///< 이 스레드가 지금 틱하는 오브젝트 — 그 오브젝트의 대기 칸에 잠금 없이 쓴다
        const GameObject* _pTickWriter{ nullptr };    ///< 지금 도는 틱의 주인 오브젝트 — 다른 오브젝트에 쓴 건의 순서 키
        /**
         * @brief 지금 도는 디스패치(파도 · 모드 · 스테이지 하나)의 단계 안 순번입니다 — 다른 오브젝트에 쓴 건 · 미룬 일의 첫 순서 키(쓴 오브젝트 앞).
         * @details 한 오브젝트의 항목이 파도 · 스테이지마다 다른 스레드에서 돌 수 있어, 스레드 순번만으로는 같은 오브젝트가 앞뒤로 쓴 건의 선후를 가리지 못한다.
         *          디스패치는 장벽으로 나뉘므로 이 순번이 그 선후다(유니티 `EntityCommandBuffer` 의 sortKey 가 청크 순번인 자리).
         */
        uint32 _dispatchOrdinal{ 0 };
        /**
         * @brief 이 스레드의 대기 칸 목록입니다(`SceneTransformHierarchy::findPendingSlotList`). 틱 디스패치가 청크마다 한 번 채운다.
         * @details 세터가 칸 번호를 올릴 때마다 스레드 슬롯을 다시 묻지 않게 한다. nullptr 이면(슬롯을 못 받았거나 틱 청크 밖) 세터는 쓰기 큐로 간다.
         */
        vector<uint32>* _pListPendingSlot{ nullptr };
        /** @brief 위 목록의 주인입니다. 병렬 for 의 블록이 제 스레드의 목록을 다시 받는다(틱 밖이면 nullptr). */
        SceneTransformHierarchy* _pHierarchy{ nullptr };
        /** @brief 이 스레드가(물려받은 상태면 부른 스레드가) 지금까지 시작한 병렬 for 의 수입니다. 병렬 for 앞뒤로 넣은 일의 선후를 가린다. 되감지 않는다. */
        uint64 _parallelForOrdinal{ 0 };
        /** @brief `_parallelBlockStart` 의 "병렬 for 본문 밖" 값입니다. 가장 큰 값이라, 병렬 for 가 끝난 뒤 넣은 일이 그 블록들 뒤에 선다. */
        static constexpr uint32 kNoParallelBlock = constant::InvalidIndex::kUint32;
        /** @brief 지금 도는 병렬 for 블록의 시작 번호입니다. */
        uint32 _parallelBlockStart{ kNoParallelBlock };
        /** @brief `_parallelTickGroup` 의 "병렬 틱 밖" 값입니다. */
        static constexpr uint8 kNoParallelTick = 0xFFu;
        /** @brief `_parallelTickGroup` 의 "병렬 프레임 시스템" 값입니다. 틱 그룹은 없지만 파괴는 틱처럼 기록만 한다(`StructuralChangeBuffer::isInParallelTick`). */
        static constexpr uint8 kParallelFrameSystem = 0xFEu;
        /** @brief `_parallelTickGroup` 의 "프레임 일 본문"(`FrameJob`) 값입니다. 파괴의 규칙은 병렬 프레임 시스템과 같다. */
        static constexpr uint8 kFrameJob = 0xFDu;
        /**
         * @brief 지금 도는 병렬 디스패치(Task · Batch 파도 · 스테이지)의 틱 그룹(`TickGroup`)입니다. 병렬 프레임 시스템이면 `kParallelFrameSystem`, 프레임 일이면 `kFrameJob`, Main 모드(게임 스레드에서 차례로) · 틱 밖이면 `kNoParallelTick` 입니다.
         * @details 남의 오브젝트 컴포넌트 찾기 검사(`GameObject::assertParallelTickRead`)가 본다 — 그 오브젝트가 이 그룹에서 틱하면 같은 순간 쓰는 워커가 있을 수 있다.
         *          그룹 사이는 장벽이라(언리얼 틱 그룹과 같다) 다른 그룹에서만 틱하는 오브젝트는 읽어도 된다. Main 모드는 같은 순간 쓰는 워커가 없다.
         */
        uint8 _parallelTickGroup{ kNoParallelTick };
        /** @brief 이 틱 안에서 병렬 for 가 겹친 깊이입니다. 키의 블록 칸이 하나라, 둘째 겹부터는 일을 미룰 수 없다(`computeOrderKey` 가 멈춘다). */
        uint8 _parallelForDepth{ 0 };

        /** @brief 지금 넣는 일의 순서 키입니다. @p sequence 는 큐가 매긴 순번이고, 같은 스레드가 넣은 것끼리 커져야 한다. */
        TickOrderKey computeOrderKey( uint64 sequence ) const;
    };

    class StructuralChangeBuffer;

    /**
     * @class ScopedStructuralFreeze
     * @brief 구조 변경 동결 구간입니다(RAII). 동결을 여는 길은 이것 하나이고, 콜백을 부르는 함수는 이 형식을 인자로 받아 구간 밖에서는 부를 수 없습니다.
     * @details 겹쳐 열 수 있습니다(깊이를 센다). 게임 스레드에서 엽니다.
     */
    class SW_API ScopedStructuralFreeze
    {
    public:
        /** @brief 동결 구간의 종류입니다(파일 머리말). */
        ENUM()
        enum class Type : uint8
        {
            Callback,     ///< 날 포인터 목록을 든 채 사용자 콜백을 부르는 자리 — 컴포넌트 해체만 미룬다
            ParallelTick, ///< 컴포넌트 틱 — 구조 변경을 모두 미루고 트랜스폼을 읽기 전용으로 둔다
        };

        ScopedStructuralFreeze( StructuralChangeBuffer& buffer, Type type );
        ~ScopedStructuralFreeze();

        ScopedStructuralFreeze( const ScopedStructuralFreeze& )            = delete;
        ScopedStructuralFreeze& operator=( const ScopedStructuralFreeze& ) = delete;
        ScopedStructuralFreeze( ScopedStructuralFreeze&& )                 = delete;
        ScopedStructuralFreeze& operator=( ScopedStructuralFreeze&& )      = delete;

    private:
        StructuralChangeBuffer& _buffer;
        Type                    _type;
    };

    /** @class StructuralChangeBuffer @brief 틱 중 규칙(동결 · 지연 큐 · 비우는 순서)입니다. 파일 머리말 참고. */
    class SW_API StructuralChangeBuffer
    {
    public:
        using Callback = DeferredDelegateQueue::Callback;

        StructuralChangeBuffer();
        ~StructuralChangeBuffer() = default;

        StructuralChangeBuffer( const StructuralChangeBuffer& )            = delete;
        StructuralChangeBuffer& operator=( const StructuralChangeBuffer& ) = delete;

        /** @brief 컴포넌트 틱 중이면 true 입니다. 이때 구조 변경은 미뤄지고 트랜스폼은 읽기 전용입니다. 워커가 acquire 로 읽습니다. */
        bool isFrozen() const { return _bFrozen.load( std::memory_order_acquire ); }
        /** @brief 동결 구간(종류 무관) 안이면 true 입니다. 이때 컴포넌트 제거 · 비우기는 지연 파괴로 가고, 즉시 해체는 할 수 없습니다. */
        bool isComponentDestroyDeferred() const { return _freezeDepth.load( std::memory_order_acquire ) != 0; }

        /** @brief 돌 때 @p target 을 다시 찾아 @p func 에 넘기는 구조 변경을 넣습니다(`DeferredDelegateQueue::push` 의 대상 판). */
        void deferStructuralChange( GameObjectManager& manager, ComponentHandle target, DeferredDelegateQueue::ComponentCallback func ) { _structuralQueue.push( manager, target, std::move( func ) ); }
        /** @brief 돌 때 오브젝트 @p objectID 를 다시 찾아 @p func 에 넘기는 구조 변경을 넣습니다. */
        void deferStructuralChange( GameObjectManager& manager, uint64 objectID, DeferredDelegateQueue::ObjectCallback func ) { _structuralQueue.push( manager, objectID, std::move( func ) ); }
        /**
         * @brief 틱 중의 계층 변경(attach · detach)을 구조 변경 큐에 넣고, 이번 단계에 계층 변경이 미뤄졌다고 적습니다.
         * @details 그 뒤로는 스테이지 경계의 트랜스폼 적용을 하지 않습니다(`hasDeferredHierarchyChange`) — 미룬 계층 변경보다 뒤에 부른 쓰기가
         *          그 변경보다 먼저 적용되면 `KeepWorld` 부착이 쓴 로컬 값을 다시 구해 덮는다.
         */
        void deferHierarchyChange( Callback func );
        /** @brief 돌 때 @p target 을 다시 찾아 @p func 에 넘기는 계층 변경을 넣습니다(`deferStructuralChange` 의 대상 판과 같은 까닭). */
        void deferHierarchyChange( GameObjectManager& manager, ComponentHandle target, DeferredDelegateQueue::ComponentCallback func );
        /** @brief 이번 틱 단계(마지막 `freeze` 뒤)에 계층 변경이 미뤄졌으면 true 입니다. */
        bool hasDeferredHierarchyChange() const { return _bDeferredHierarchyChange.load( std::memory_order_relaxed ) != SW_FALSE; }
        /** @brief 병렬 틱이 끝난 뒤 게임 스레드에서 실행할 작업을 넣습니다. 구조 변경 · 트랜스폼 쓰기 적용 뒤에 돕니다. */
        void deferPostTick( Callback func );
        /** @brief 동결 구간(종류 무관) 안이면 `deferPostTick` 으로 미루고, 아니면 바로 실행합니다. 묶이지 않은 델리게이트는 버립니다. */
        void executeOrDeferPostTick( Callback func );
        /** @brief `deferPostTick` 과 같되 @p func 가 쓰기 가능한 @p manager 를 받습니다. */
        void deferPostTick( GameObjectManager& manager, DeferredDelegateQueue::SceneCallback func ) { _postTickQueue.push( manager, std::move( func ) ); }
        /** @brief `executeOrDeferPostTick` 과 같되 @p func 가 쓰기 가능한 @p manager 를 받습니다. */
        void executeOrDeferPostTick( GameObjectManager& manager, DeferredDelegateQueue::SceneCallback func );

        /**
         * @brief 틱이 남긴 것을 정해진 순서로 적용합니다(게임 스레드, 틱 밖) — 구조 변경 → 틱 중 트랜스폼 쓰기 → 틱 뒤 큐 → 병합 → 시작.
         * @details 순서는 이 함수 하나가 갖습니다(파일 머리말의 주의). 물리 앞 · 프레임 끝에 한 번씩 불립니다.
         */
        void flush( GameObjectManager& manager );

        /**
         * @brief 두 큐가 빌 때까지 `flush` 을 되풀이합니다(모듈 언로드 직전, 틱 밖).
         * @details `flush` 은 큐를 한 번 맞바꿔 돌므로 그 안의 콜백 · BeginPlay 가 다시 미룬 일은 남습니다. 모듈이 내려간 뒤 남은 람다가
         *          돌면 없는 코드로 뛰므로 여기서 끝까지 비웁니다. 상한에 닿으면(서로 다시 미루는 고리) 오류를 남기고 호출 없이 버립니다.
         */
        void flushUntilEmpty( GameObjectManager& manager );

        /** @brief 쌓인 일을 실행하지 않고 버립니다(매니저 clear). */
        void clear();

        /** @brief 이 스레드의 틱 상태입니다. 틱 디스패치가 항목 묶음마다 한 번 받아 채웁니다. */
        static TickThreadState& getThreadState();
        /** @brief 이 스레드가 지금 틱하는 오브젝트입니다. 틱 밖에서는 nullptr 입니다. */
        static const GameObject* getTickingObject();
        /**
         * @brief 이 스레드가 부른 병렬 for 의 본문에 틱 상태와 순서 키의 블록 칸을 물려줍니다(`ScopedParallelForWrapper` 에 거는 훅).
         * @details 씬 갱신(`GameObjectManager::update`)과 틱 청크가 건다. 걸지 않으면 도우미 스레드가 미룬 일의 키가 비어 순서가 도착 순이 되고, 병렬 틱의 남 읽기 단언과 파괴의 미룸도
         *          도우미가 돈 블록에서는 꺼진다. 블록이 제 오브젝트의 트랜스폼을 쓰면 틱 본문과 같이 대기 칸으로 간다 — 컴포넌트 하나는 블록 하나만 쓴다(병렬 본문의 공유 쓰기 금지).
         */
        static void runParallelWithTickState( TaskSubsystem* pTasks, uint32 count, const ParallelSchedule& schedule, const Delegate<void( uint32, uint32 )>& body );
        /**
         * @brief 이 스레드가 병렬 틱(파도 · 태스크 · 스테이지) · 병렬 프레임 시스템 · 프레임 일(`FrameJob`) 안이면 true 입니다. 매니저의 파괴 함수가 보고, 참이면 표시를 세우지 않고 큐에 기록합니다.
         * @details 삭제 표시는 서는 즉시 조회(`resolveGameObject` · `findGameObjectBy…` · 순회 · `isDestroyed`)에서 빠진다. 병렬 틱이 세우면 같은 디스패치의 다른 틱이
         *          받는 답이 스레드 순서에 달려 리플레이가 갈린다. 그래서 요청만 `TickOrderKey` 순으로 모았다가 게임 스레드가 틱 뒤에 표시한다. 모든 구성이 같다.
         *          언리얼은 게임 스레드 틱이라 표시가 순서대로 서고, 유니티 DOTS 는 잡의 파괴를 `EntityCommandBuffer` 로 미룬다. 여기는 게임 스레드의 표시는 언리얼처럼 즉시, 병렬 틱의 파괴는 DOTS 처럼 미룬다.
         */
        static bool isInParallelTick();

    private:
        friend class ScopedStructuralFreeze;

        /** @brief 계층 변경 미룸 표시를 지우고 병렬 틱 동결을 겁니다(`ScopedStructuralFreeze` 만 부른다). */
        void freeze();
        /** @brief 병렬 틱 동결을 풉니다. 쌓인 일은 `flush` 가 비웁니다. */
        void thaw();
        /** @brief 이번 단계에 계층 변경이 미뤄졌다고 적습니다(`deferHierarchyChange` 둘이 함께 쓴다). */
        void markHierarchyChangeDeferred();

    private:
        atomic<uint32>        _freezeDepth;              ///< 열린 동결 구간 수(`isComponentDestroyDeferred`)
        atomic<bool>          _bFrozen;                  ///< 컴포넌트 틱 중(`isFrozen`)
        atomic<uint8>         _bDeferredHierarchyChange; ///< 이번 단계에 계층 변경이 미뤄졌는지 — 그 뒤로는 스테이지 경계 적용을 하지 않는다
        DeferredDelegateQueue _structuralQueue;          ///< 틱이 미룬 구조 변경(컴포넌트 추가 · 떼기 · attach · detach · 태그 · 활성), 같은 오브젝트는 부른 순서
        DeferredDelegateQueue _postTickQueue;            ///< 틱이 미룬 스폰 · 오브젝트 파괴 · 데미지 · 태그(`deferPostTick`)
    };
} // namespace sw
