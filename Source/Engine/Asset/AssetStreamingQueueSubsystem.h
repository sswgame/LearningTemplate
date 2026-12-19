#pragma once
#include "Core/Container/IDAllocator.h"
#include "Core/Container/deque.h"
#include "Core/Container/unordered_set.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"
#include "Core/Task/TaskHandle.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Base/FrameTimeBudget.h"

#include "Foundation/File/AsyncFileIOSubsystem.h"

namespace sw
{
    using OnStreamingDataCompleteDelegate = Delegate<void( string_view, bool, const vector<uint8>& )>;

    /**
     * @struct StreamingRequest
     * @brief 요청자 하나의 스트리밍 요청입니다(`AssetStreamingQueueSubsystem::requestAssetData` 가 돌려준다). 취소는 이것으로 한다(`cancelRequest`).
     * @details 같은 경로를 여럿이 기다리면 읽기는 하나지만 요청자는 따로다 — 한 요청자의 취소는 그 요청자의 콜백만 거두고, 마지막 요청자가 거둘 때만 읽기를 멈춘다.
     *          언리얼 `FStreamableHandle` 과 같은 자리다. 받지 못한 요청(빈 경로)은 `isValid() == false` 다.
     */
    struct StreamingRequest
    {
        string _path{};
        uint64 _requestID{ 0 };

        bool isValid() const { return _requestID != 0; }
    };

    /**
     * @class AssetStreamingQueueSubsystem
     * @brief 에셋을 백그라운드에서 미리 읽는 스트리밍 큐입니다.
     * @details 씬 로드나 런타임 이동 중에 메인 스레드를 멈추지 않고 텍스처, 오디오, 머티리얼 파일을 비동기로 미리 읽는다.
     *          바이트를 읽는 요청(`requestAssetData`)은 워커가 찾고(낱개 파일 존재 확인은 느리다) 비동기 IO(`AssetIO::readBinaryAssetAsync` → `AsyncFileIOSubsystem`)로 읽어 워커를 막지 않고,
     *          팩 항목의 압축 해제와 CRC 는 완료를 받은 태스크 워커가 한다. 여러 요청의 해제가 나란히 돈다. 완료 콜백은 `update` 를 부른 스레드에서 실행된다.
     */
    class SW_API AssetStreamingQueueSubsystem : public Subsystem
    {
    public:
        AssetStreamingQueueSubsystem();
        ~AssetStreamingQueueSubsystem() override;

        void initialize();
        void shutdown();
        /** @brief 이 큐가 낸 태스크(스테이지)가 끝나기를 기다립니다(종료 앞 · 결정적 실행의 프레임 경계 — `AssetManager::finishPendingAssetJobs`). @p owner 는 진단 이름입니다. */
        void waitForOwnTasks( string_view owner );
        /** @brief 이 큐가 낸 태스크 중 끝나지 않은 수입니다. */
        [[nodiscard]] uint32 getOwnTaskPendingCount() const;

        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( "AssetStreaming" );
        /** @brief 기동 순서의 자리 — 종료가 걸린 읽기와 완료(태스크 워커)를 기다리므로 비동기 IO · 태스크가 이것보다 늦게 내려간다. */
        SubsystemInitResult        initializeSubsystem() override;
        void                       shutdownSubsystem() override { shutdown(); }
        span<const utf8* const>    getSubsystemDependencies() const override;
        static constexpr MemoryTag kSubsystemMemoryTag = MemoryTag::Asset;
        /** @brief 엔진 프레임이 한 번에 부르는 완료 콜백 수의 상한입니다(`Engine` 이 `FrameCountLimit::fromCount` 로 넘긴다). */
        static constexpr uint32 kMaxCompletionsPerFrame = 32;
        /** @brief 끝난 요청의 완료 콜백을 @p maxCompletions 개까지 부릅니다. 기본값은 무제한입니다(테스트 · 도구의 펌프). */
        void update( FrameCountLimit maxCompletions = {} );

        /**
         * @brief 에셋 바이트를 백그라운드에서 읽어 완료 콜백으로 넘깁니다. 받지 못했으면(빈 경로) 무효 요청입니다. 있는지만 볼 때도 이것을 쓴다(성공이 곧 있음이다).
         * @details 찾기 태스크는 `AsyncFileIOSubsystem::toTaskPriority` 의 큐에 싣고, 바이트 읽기는 @p priority 그대로 IO 큐에 건다. 진행 중인 같은 경로에 붙은 요청은 그 읽기의 우선순위를 따른다.
         *          @p onComplete 는 값으로 받아 요청자 칸에 옮겨 담는다(힙 람다를 복사해 다시 할당하지 않는다).
         */
        StreamingRequest requestAssetData( string_view assetPath, Priority priority = Priority::Normal, OnStreamingDataCompleteDelegate onComplete = {} );

        /**
         * @brief 요청자 하나의 요청을 거둡니다 — 그 요청자의 콜백은 실패로 한 번 불리고, 같은 경로를 기다리는 다른 요청자는 그대로 결과를 받습니다.
         * @details 마지막 요청자가 거두면 걸린 읽기도 멈춘다. 예전에는 경로 단위라 한 쪽의 취소가 같은 경로의 모든 대기자를 실패로 끝냈다.
         *          이미 끝나 `update` 를 기다리는 그 요청자의 완료도 실패로 바꾼다. 끝난 요청 · 무효 요청이면 아무것도 하지 않는다.
         */
        void cancelRequest( const StreamingRequest& request );

        /**
         * @brief 끝난 요청의 결과 기록을 통째로 버립니다. 다음 요청은 디스크를 다시 봅니다.
         * @details 이 큐는 에셋 바이트를 가지고 있지 않다(데이터 요청의 바이트는 콜백으로 나가고 버려진다).
         *          그래서 버릴 "쓰지 않는 캐시" 같은 것은 없고, 여기서 사라지는 것은 **무엇이 끝났고
         *          성공했는지에 대한 기억**뿐이다(전부 지운다).
         */
        void clearCompletionRecord();

        /** @brief 아직 워커에서 돌고 있는 요청인지 반환합니다. */
        bool isStreaming( string_view assetPath ) const;

        /**
         * @brief 성공적으로 끝난 요청인지 반환합니다. 실패한 적이 있는 경로는 false 입니다.
         * @details 결과 기록에 경로가 있다는 것과 그 에셋을 읽었다는 것은 다른 말이다. 실패도
         *          기록되기 때문이다. 키만 보면 없는 파일을 한 번 요청한 뒤로 영원히 "로드됨"이라고 답한다.
         */
        bool isLoaded( string_view assetPath ) const;

        size_t getPendingCount() const;

        /** @brief 끝난 요청의 수입니다. 실패한 것도 셉니다(끝나기는 했습니다). */
        size_t getCompletedCount() const;

    private:
        /** @brief 진행 중인 경로에 붙은 요청자 하나입니다. 콜백이 없어도 든다 — 남은 요청자가 있는지가 읽기를 멈출지를 정한다. */
        struct RequestCallback
        {
            uint64                          _requestID{ 0 };
            OnStreamingDataCompleteDelegate _callback{};
        };

        /** @brief 경로 하나의 상태입니다(`_mapPath`). 진행 여부 · 끝난 결과 · 세대 · 요청자 · 걸린 읽기를 한 칸에 둔다. */
        struct PathState
        {
            uint64                  _generation{ 0 };              ///< 지금 요청의 세대. 늦게 온 완료(취소 뒤 도는 태스크 · 읽기)는 세대가 다르면 버린다
            vector<RequestCallback> _listCallback{};               ///< 결과를 기다리는 요청자
            AsyncReadHandle         _io{};                         ///< 걸린 바이트 읽기(취소 · 종료가 멈추고 기다린다)
            Priority                _priority{ Priority::Normal }; ///< 지금 요청이 읽기를 낼 우선순위. 찾기 태스크가 칸에서 읽는다(람다에 담으면 델리게이트 인라인 버퍼를 넘는다)
            bool                    _bActive{ false };
            bool                    _bHasResult{ false }; ///< 끝난 결과가 있다(실패도 끝난 것이다 — 성공은 `_bSucceeded`)
            bool                    _bSucceeded{ false };
        };

        struct CompletedItem
        {
            uint64                          _requestID{ 0 };
            string                          _path;
            bool                            _bSuccess;
            vector<uint8>                   _bytes;
            OnStreamingDataCompleteDelegate _callback;
        };

        /** @brief 엔진 서비스가 없으면(테스트 · 툴 · 쿠킹) 부른 스레드에서 읽어 끝냅니다. `_mutex` 를 쥔 채 부릅니다. */
        void completeOnCallingThreadLocked( const string& pathString ) SW_REQUIRES_LOCK( _mutex );
        /** @brief @p pathString 이 세대 @p generation 으로 아직 진행 중이면 그 칸입니다. 아니면(취소 · 다시 요청 · 끝남) nullptr 입니다. `_mutex` 를 쥔 채 부릅니다. */
        PathState* findActivePathStateLocked( const string& pathString, uint64 generation ) SW_REQUIRES_LOCK( _mutex );
        /**
         * @brief 결과를 기록하고 진행 상태를 지운 뒤 요청자 콜백을 완료 큐로 옮깁니다. IO 완료와 동기 폴백이 같은 경로를 씁니다. `_mutex` 를 쥔 채 부릅니다.
         * @param bytes 데이터 콜백에 넘길 바이트. 마지막 콜백이 가져가고 나머지는 사본을 받습니다.
         */
        void completeRequestLocked( const string& pathString, bool bSuccess, vector<uint8>&& bytes ) SW_REQUIRES_LOCK( _mutex );
        /**
         * @brief 세대 @p generation 의 에셋을 찾아 바이트 읽기를 비동기 IO 에 요청합니다(찾기 태스크, 워커). 그 세대가 이미 끝났으면(취소 · 다시 요청) 걸지 않는다.
         * @details `_mutex` 를 쥐지 않고 부릅니다(IO 에 제출한 뒤에는 완료가 이 스레드에서 바로 올 수 있습니다).
         */
        void issueDataRead( uint64 generation );
        /** @brief 비동기 IO 가 끝났을 때 부릅니다(태스크 워커). 세대가 아직 진행 중이면 요청을 끝냅니다. */
        void onDataRead( uint64 generation, bool bSuccess, vector<uint8>& bytes );
        /** @brief 완료 항목을 `update` 가 꺼내 갈 큐에 넣습니다. `_mutex` 를 쥔 채 불러도 됩니다(다른 잠금입니다). */
        void pushCompleted( CompletedItem&& item );
        /** @brief 진행 상태에서 뺀 읽기 핸들을 `shutdown` 이 기다리도록 보관합니다. 끝난 핸들은 이때 버립니다. `_mutex` 를 쥔 채 부릅니다. */
        void retainDetachedIOLocked( const AsyncReadHandle& handle ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 경로 하나의 요청을 통째로 거둡니다 — 남은 요청자 모두 실패, 걸린 읽기 멈춤, 세대 올림. 멈출 읽기 핸들을 @p outIOHandle 에 줍니다. */
        void cancelPathLocked( PathState& state, AsyncReadHandle& outIOHandle ) SW_REQUIRES_LOCK( _mutex );

    private:
        mutable mutex                             _mutex;
        unordered_map<string, PathState> _mapPath SW_GUARDED_BY( _mutex ); ///< 경로마다 상태 하나(진행 · 결과 · 세대 · 요청자 · 읽기)
        /** @brief 진행 중인 세대 → 경로입니다. 찾기 태스크 · 읽기 완료는 세대만 든다 — 경로 글을 캡처하면 델리게이트 인라인 버퍼를 넘는다. 끝남 · 취소 · 종료가 지운다. */
        unordered_map<uint64, string> _mapActivePath SW_GUARDED_BY( _mutex );
        IDAllocator<uint64> _requestIDAllocator      SW_GUARDED_BY( _mutex ); ///< 요청자 번호(0 은 무효 요청)
        /**
         * @brief 마지막으로 준 요청 세대입니다. 요청 · 취소가 올린다.
         * @details 경로마다가 아니라 큐 전체에서 늘어, 결과 기록을 비우며 칸을 지웠다 다시 만들어도 앞 칸의 늦은 완료가 새 요청과 맞지 않는다.
         */
        uint64 _lastGeneration SW_GUARDED_BY( _mutex );
        /**
         * @brief 진행 상태에서 빠졌지만 아직 끝나지 않았을 수 있는 읽기입니다(취소한 것, 늦게 제출해 칸에 기록하지 못한 것).
         * @details 그 완료 콜백도 이 큐를 부르므로 `shutdown` 이 이것까지 기다린다. 빠뜨리면 큐가 사라진 뒤 완료가 도착한다.
         */
        vector<AsyncReadHandle> _listDetachedIO SW_GUARDED_BY( _mutex );
        /** @brief 이 큐가 낸 태스크(찾기)만 든다. `shutdown` 은 엔진 전체(`TaskSubsystem::waitAll`)가 아니라 이것만 기다린다 — 영구 태스크가 종료를 막지 않게. */
        TaskStageHandle _taskStage SW_GUARDED_BY( _mutex ); ///< 이 큐가 낸 태스크의 스테이지(처음 낼 때 만든다 — 종료가 이것만 기다린다)
        /**
         * @brief `update` 가 부를 완료 목록입니다. 크기 상한이 없다. 고정 용량 큐는 같은 경로에 콜백이 몰리면(편승 1024 개 초과) 넘친 완료를
         *        말없이 버린다.
         */
        mutable mutex        _completedMutex;
        deque<CompletedItem> _listCompleted;
        bool _bInitialized   SW_GUARDED_BY( _mutex );

        SW_SUBSYSTEM_SLOT( AssetStreamingQueueSubsystem, Required, HostOnly );
    };
} // namespace sw
