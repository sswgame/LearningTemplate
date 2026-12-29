#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/StopToken.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/SubscriptionList.h"
#include "Core/Diagnostics/MemoryProfiler.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"
#include "Core/Task/TaskFuture.h"
#include "Core/Task/TaskHandle.h"
#include "Core/Time/TimePoint.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/SceneKey.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"
#include "Engine/World/Object/GameObject/Subsystem/ScenePreviewPolicy.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class TaskArgs;

    /**
     * @brief 씬 매니저가 올린 씬 하나를 가리킵니다(`SceneSubsystem::resolveScene`). 씬이 내려가면 풀리지 않는다 — 번호는 다시 쓰지 않는다.
     * @details 로드의 답(`loadSceneAsync`)이 이 형식이다. 포인터를 주면 답을 받는 프레임과 여는 프레임 사이에 다른 씬이 열려 사라진 씬을 만질 수 있었다.
     */
    struct SceneHandle
    {
        uint64 _serial{ 0 }; ///< 씬 매니저가 씬을 받을 때 매긴 번호(0 은 없음 — 로드 실패 · 밀려남)

        bool isValid() const { return _serial != 0; }
    };

    class GameObject;
    class GameObjectManager;
    class ISceneRenderBinding;
    class PreloadJob;
    class Scene;
    struct ScenePlaySnapshot;

    /**
     * @brief 이전 씬의 오브젝트를 가리키는 기록이 무효가 됐다는 알림입니다(활성 씬을 바꿨을 때 · 매니저 종료).
     * @details 오브젝트 포인터 · id 를 붙잡는 기록(되돌리기 스택 등)을 가진 쪽이 구독해 비웁니다. 씬 매니저는 구독자가 누구인지 모릅니다.
     */
    using GameObjectsInvalidatedDelegate = MulticastDelegate<void()>;

    /** @brief 씬을 여는 까닭입니다. 요청마다 적는다(기본값이 없다) — 게임 흐름이 반응할 로드인지가 여기서 갈린다. */
    ENUM()
    enum class SceneLoadType : uint8
    {
        Travel, ///< 게임이 씬을 옮겨 간다(게임 흐름 · 시나리오 · 게임 코드) — 로딩 화면 · 로드 이벤트가 따른다
        Tool,   ///< 도구가 씬을 연다(편집기 열기 · 버그 리포트 재현 · 누수 프로브) — 게임 흐름은 반응하지 않는다
    };

    /**
     * @brief 씬 로드를 받아들였다는 알림입니다 — 경로, 까닭, 그 요청의 답(끝나면 활성이 된 씬의 핸들, 실패 · 밀려남이면 빈 핸들).
     * @details 누가 요청했든(게임 흐름 · 시나리오 · 편집기) `loadSceneAsync` 가 파일을 읽기 앞에 낸다. 띄우지 못한 로드도 답이 빈 핸들로 끝난다. 로딩 화면 · 로드 이벤트는 요청한 쪽이 아니라 이 알림에 붙는다 —
     *          그래야 어느 길로 열어도 같은 로딩 화면 · 같은 시작 시점이다(언리얼 `FCoreUObjectDelegates::PreLoadMap` 을 로딩 화면 모듈이 구독하는 것과 같다).
     */
    using SceneLoadRequestedHandler  = Delegate<void( const string& scenePath, SceneLoadType type, const TaskFuture<SceneHandle>& future )>;
    using SceneLoadRequestedDelegate = MulticastDelegate<void( const string& scenePath, SceneLoadType type, const TaskFuture<SceneHandle>& future )>;

    /** @brief 월드의 플레이가 바뀐다는 알림입니다 — 시작은 활성 씬의 `beginPlay` 앞, 끝은 `endPlay` 뒤에 옵니다(`SceneSubsystem::setScenePlaying`). */
    using WorldPlayChangedDelegate = MulticastDelegate<void( bool bPlaying )>;

    /**
     * @brief 씬이 활성이 됐다는 알림입니다 — 플레이 중이면 그 씬의 내용이 시작(`beginPlay`)하기 앞에 옵니다(`SceneSubsystem::activateScene`).
     * @details 연 씬의 내용을 갈아 끼우는 쪽(스냅숏 복원)은 여기서 한다. 로드의 답(`loadSceneAsync` 의 future)을 받은 뒤에 갈아 끼우면 문서 내용이 시작하고 한 프레임 돈 뒤 지워지고
     *          되살린 내용이 또 시작한다(허브 복귀마다 게임 모드 시작 · 내비메시 굽기가 두 번 돌았다). 갈아 끼운 쪽이 비운 매니저를 시작시켰으면(`GameStateSnapshot::readEnvelope`)
     *          매니저는 다시 시작시키지 않고, 손대지 않았으면 문서 내용을 그대로 시작시킨다. 언리얼 `AGameModeBase::InitGame`(액터 BeginPlay 앞)에서 세이브를 얹는 자리다.
     */
    using SceneActivatedDelegate = MulticastDelegate<void( Scene& scene )>;

    /** @brief 씬 로드 요청 하나의 지금 상태입니다(`SceneSubsystem::readLoadProgress`). */
    ENUM()
    enum class SceneLoadProgress : uint8
    {
        Loading, ///< 아직 답이 없다
        Failed,  ///< 답이 왔는데 씬이 없다(읽기 실패 · 다른 요청에 밀려남 — 까닭은 로그)
        Loaded,  ///< 씬이 섰지만 아직 활성이 아니다(전환 중)
        Active,  ///< 그 씬이 활성이다
    };

    /** @brief 미리 읽기 청(`SceneSubsystem::preloadScene`)의 답입니다. */
    ENUM()
    enum class ScenePreloadResult : uint8
    {
        Reading ENUMERATOR( Text = "reading its map files ahead" ),                                    ///< 미리 읽는 중
        NoList  ENUMERATOR( Text = "its map has no preload list (not cooked) - it is read on entry" ), ///< 목록이 없거나(쿠킹 전 Dev 실행) 비었거나 프리로드를 껐다 — 열 때 읽는다
        NoSlot  ENUMERATOR( Text = "other scenes hold every preload slot - it is read on entry" ),     ///< 상한만큼의 씬을 다른 쪽이 계속 청하고 있다 — 다시 청하면 자리가 날 때 읽는다
    };

    /** @brief 매니저가 받아들인 씬의 자리입니다(`SceneSubsystem::applyScene`). */
    ENUM()
    enum class SceneRole : uint8
    {
        Loaded,  ///< 로드된 씬 목록에 더한다. 활성 씬이 없을 때만 활성이 된다
        Active,  ///< 로드된 씬 목록에 더하고 활성으로 바꾼 뒤 이전 활성 씬을 내린다
        Preview, ///< 미리보기 씬 목록에 더한다(활성 · 저장 · 전환에 끼지 않음)
    };

    /**
     * @class SceneSubsystem
     * @brief 로드된 씬들을 관리하고 활성 씬을 추적합니다.
     */
    class SW_API SceneSubsystem : public Subsystem
    {
    public:
        /** @brief 미리보기 씬 하나와 그 키 · 정책입니다. */
        struct PreviewEntry
        {
            uint32             _key{ 0 }; ///< `SceneKey::makePreview` 의 미리보기 키(1 부터)
            unique_ptr<Scene>  _scene{};
            ScenePreviewPolicy _policy{};
            uint64             _tickCount{ 0 }; ///< 씬 매니저가 이 씬을 틱한 횟수(`updatePreviewScenes`, 감시 값 `Editor.PreviewTickCount`)
        };

        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::derived(); ///< 키에 싣지 않는다: 활성 씬은 스냅숏 복원이 다시 세운다
        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( "Scene", MemoryTag::Scene );
        /**
         * @brief 빈 매니저로 만듭니다. 엔진 서비스 묶음은 바인딩된 표에서 한 번 읽어 둡니다(`SceneEngineSubsystems::makeFromBoundEngine`).
         * @details 서비스 저장소는 표를 묶기 전에 이것을 만든다 — 그래서 `initializeSubsystem` 이 묶인 뒤의 표를 다시 읽습니다.
         */
        SceneSubsystem();
        /** @brief 매니저를 해제합니다(`shutdownSubsystem` 을 부르지 않았으면 여기서 내린다). */
        ~SceneSubsystem() override;

        /** @brief 복사를 금지합니다. */
        SceneSubsystem( const SceneSubsystem& ) = delete;
        /** @brief 대입을 금지합니다. */
        SceneSubsystem& operator=( const SceneSubsystem& ) = delete;
        /**
         * @brief 매니저의 유일한 초기화 길입니다 — 묶인 표의 씬 쪽 묶음을 읽어 초기화하고, 씬이 바뀌면(오브젝트 무효) 되돌리기 기록(있으면)을 비우게 구독합니다.
         * @details 기동 순서와 손으로 만든 매니저(테스트)가 모두 이것을 부릅니다. 이 매니저와 이 매니저가 만드는 씬(동기 · 비동기 로드)은 이 묶음만 씁니다.
         *          빈 칸의 일(로드 띄우기 · 에셋 정리 · 되돌리기 비우기)은 건너뛰고, 타입 표가 없으면 씬 로드를 거절합니다.
         *          컴포넌트가 입력 · 오디오 · 모듈 코드 · 에셋 · 물리 씬을 들고, 스트리밍은 비동기 IO 다. 종료도 기록을 비운 뒤 구독을 뗀다.
         */
        SubsystemInitResult initializeSubsystem() override;
        /** @brief 로드된 씬을 모두 내리고 종료합니다(유일한 종료 길, 소멸자도 이 길을 탄다). */
        void                    shutdownSubsystem() override;
        void                    resetGameInstanceState( GameInstanceBoundary boundary ) override;
        const utf8*             findGameInstanceStateName() const override;
        span<const utf8* const> getSubsystemDependencies() const override;

        /** @brief 빈 씬을 만들어 활성으로 바꾸고 이전 활성 씬을 언로드합니다. */
        Scene* createEmptyActiveScene( string_view name );
        /** @brief 도는 로드 · 미리 읽기를 거두고 연 씬(덧붙인 것까지, 미리보기 씬은 뺀다)을 모두 내려 활성 씬이 없는 상태(프로세스 기동과 같은 자리)로 둡니다. 게임 재시작(`IHostLoop::restartGame`)이 부릅니다. */
        void closeLoadedScenes();
        /**
         * @brief 씬 파일의 비동기 로드를 요청하고, 끝나면 활성이 된 씬의 핸들을 주는 TaskFuture 를 반환합니다(`resolveScene` 으로 푼다).
         * @details 대기열에 들어가도 자기 답을 받습니다. 이미 로드가 도는 중이면 이 요청은
         *          대기열로 가고, 반환하는 future 는 이 요청의 것입니다. 돌던 로드의 것이
         *          아닙니다. 대기열은 한 자리이므로 새 요청은 앞의 것을 밀어내고, 밀려난 쪽의
         *          future 는 빈 핸들로 끝납니다(영원히 끝나지 않는 future 는 없습니다).
         */
        TaskFuture<SceneHandle> loadSceneAsync( string_view path, SceneLoadType type );
        /** @brief @p handle 의 씬입니다. 내려갔거나 빈 핸들이면 nullptr 입니다. */
        [[nodiscard]] Scene* resolveScene( const SceneHandle& handle ) const;
        /**
         * @brief @p future(`loadSceneAsync` 의 답)의 지금 상태입니다. 답이 왔는데 씬이 풀리지 않으면 `Failed` 다.
         * @details 기다리는 쪽(시나리오 `LoadScene` · 시작 씬)이 실패한 로드를 시한까지 붙잡지 않고 바로 실패로 끝내게 판정을 한 곳에 둔다.
         */
        [[nodiscard]] SceneLoadProgress readLoadProgress( const TaskFuture<SceneHandle>& future ) const;
        /**
         * @brief 지금 로드하는 씬의 프리로드 진행(0~1)을 @p outProgress 에 채웁니다. 프리로드 세트가 없으면(쿠킹 전 Dev 실행 · 목록이 빈 씬 · 끈 경우) false 입니다.
         * @details 요청이 들어가면 쿠킹이 옆에 구운 프리로드 목록(`ScenePreloadList`, `<씬>.preload.json`)을 `PreloadJob` 으로 연다 — 씬을 읽고 짓는 동안 그 씬이 쓸 파일을
         *          스트리밍 큐가 미리 읽는다. 로드가 끝난 뒤에도 잠시(`gv_scenePreloadHoldFrames`) 붙들어 씬이 에셋을 잡을 때까지 캐시가 비지 않게 한다. 로딩 화면 진행률이 이것을 읽는다.
         */
        [[nodiscard]] bool tryGetLoadProgress( float32& outProgress ) const;
        /**
         * @brief 열기 전에 씬 @p path 의 프리로드 목록(`ScenePreloadList`)을 열어 그 씬이 쓸 파일을 미리 읽고 붙듭니다(문 앞 · 로비 — 언리얼 레벨 프리스트리밍, 유니티 `DownloadDependenciesAsync` 자리).
         * @details 여러 씬을 함께 든다(링크 여럿) — `gv_scenePreloadAheadCount` 를 넘으면 가장 오래 다시 청하지 않은 것부터 놓는다. 그 가운데 한 씬을 열면 로드가 그 세트를 이어받고 나머지는 놓는다.
         *          직전 프레임 안에 청한 것은 놓지 않고 새 청을 거절한다 — 프레임마다 청하는 씬이 상한보다 많으면 서로 내쫓아 하나도 다 읽지 못한다.
         *          다시 청하지 않은 채 `gv_scenePreloadAheadFrames` 가 지나면 놓는다 — 계속 원하면 프레임마다 다시 부른다.
         */
        [[nodiscard]] ScenePreloadResult preloadScene( string_view path );
        /** @brief 씬 @p path 를 미리 읽는 세트가 없거나 다 읽었으면 true 입니다 — 기다릴 것이 없다(목록 없는 Dev 실행은 늘 true). */
        bool isScenePreloadDone( string_view path ) const;
        /** @brief 활성 씬을 그 씬이 온 에셋(소스 id)에 저장합니다. 소스가 없으면(새 씬) 쓰지 않고 false 입니다 — `saveActiveSceneAs` 로 자리를 정한다. */
        [[nodiscard]] bool saveActiveScene();
        /**
         * @brief 활성 씬을 디스크 경로 @p absPath 에 저장하고 그 자리를 씬의 소스로 삼습니다(다른 이름 저장).
         * @details 소스는 늘 에셋 id 다 — 콘텐츠 트리 · 붙인 디스크 도메인 밖의 자리는 다시 열 수 없으므로 거절한다(예전에는 다른 이름 저장 뒤 소스가 디스크 경로가 됐다).
         */
        [[nodiscard]] bool saveActiveSceneAs( const AbsolutePath& absPath );
        /**
         * @brief 활성 씬의 사본을 @p path 에 저장합니다. 씬 소스 경로는 바꾸지 않습니다(다음 저장은 원래 자리로 간다 — BugReport 의 씬 사본).
         * @details 저장이 막혀 있으면(`setSaveBlockReason`) 쓰지 않고 false 입니다.
         */
        [[nodiscard]] bool saveActiveSceneCopy( const AbsolutePath& absPath );
        /**
         * @brief 씬 저장을 막거나(사유) 풉니다(빈 문자열).
         * @details 호스트가 모듈 컴포넌트를 씬에서 걷어 낸 채 아직 되돌리지 못한 동안 세웁니다(게임 모듈 리로드 · 그 실패). 그 사이에 저장하면
         *          그 컴포넌트가 빠진 씬이 저장됩니다. 막혀 있으면 `saveActiveScene` 이 사유를 알리고 false 를 반환합니다.
         */
        void setSaveBlockReason( string_view reason ) { _saveBlockReason = string{ reason }; }
        /** @brief 씬 저장이 막혀 있으면 true 입니다. */
        bool isSaveBlocked() const { return _saveBlockReason.empty() == false; }
        /** @brief 끝난 비동기 로드를 활성 씬으로 바꿔 넣습니다. 메인 스레드에서 프레임당 한 번 부르십시오. */
        void updateTransitions();

        /**
         * @brief 미리보기 씬(툴 창의 숨은 월드)을 만듭니다. 활성 씬 · 로드된 씬 목록과 따로 삽니다 — 저장 · 전환 · 영속 오브젝트에 끼지 않습니다.
         * @details 언리얼 `FPreviewScene` · 유니티 `PreviewRenderUtility` 자리입니다. 씬마다 오브젝트 매니저와 씬 범위
         *          (`GameObjectManager::getSceneScope`)가 따로라 서비스(물리 · 오디오 · 내비)도 월드마다 하나씩입니다.
         *          틱은 `updatePreviewScenes` 가 정책대로 하고, 월드 플레이 상태(`setScenePlaying`)는 따르지 않습니다(`ScenePreviewPolicy::_bPlay` 가 따로 정한다).
         *          렌더 쪽이 걸려 있으면(`setRenderBinding`) 다른 씬과 같이 `applyScene` 이 기본 머티리얼 · 카메라를 겁니다 — 미리보기 창은 곧바로 그리기 때문입니다.
         *          그림은 호스트가 이 씬의 키로 뷰를 요청할 때만 나옵니다(`PreviewSceneView` · `RenderPacketBuilder::populateScenePreviews`).
         * @return 만든 씬. 매니저가 소유하며 `destroyPreviewScene` 이나 `shutdownSubsystem` 이 내립니다.
         */
        Scene* createPreviewScene( string_view name, const ScenePreviewPolicy& policy = {} );
        /** @brief 미리보기 씬 @p pScene 을 내립니다(플레이 중이면 끝낸 뒤). 초점이던 씬이면 초점을 활성 씬으로 되돌립니다. 미리보기 씬이 아니면 false 입니다. */
        bool destroyPreviewScene( Scene* pScene );
        /** @brief 미리보기 씬의 키(만든 순서대로 1 부터, 다시 쓰지 않음)입니다. 미리보기 씬이 아니면 비어 있다(활성 씬 키가 아니다). 렌더 뷰가 "어느 씬" 을 고르는 열쇠가 됩니다. */
        [[nodiscard]] optional<SceneKey> getPreviewSceneKey( const Scene* pScene ) const;
        /**
         * @brief 오브젝트 매니저 @p pManager 를 가진 씬의 열쇠입니다 — 미리보기 씬이면 그 키, 활성 씬이면 활성 씬. 둘 다 아니면(로드만 된 씬 · 씬 밖 매니저) 없음입니다.
         * @details 되돌리기 단계 · 편집 요청이 대상 씬을 기억할 때 쓴다. 없음을 활성 씬으로 접으면 씬 밖 오브젝트의 기록이 활성 씬에서 같은 id 의 다른 오브젝트를 찾는다.
         */
        [[nodiscard]] optional<SceneKey> findSceneKeyOf( const GameObjectManager* pManager ) const;
        /** @brief 열쇠 @p key 의 씬입니다. 활성 씬이 없거나 미리보기 씬이 내려졌으면 nullptr 입니다. */
        [[nodiscard]] Scene* findScene( SceneKey key ) const;
        /** @brief 키로 미리보기 씬을 찾습니다. 없거나 활성 씬 키면 nullptr 입니다(호스트가 넘긴 뷰 요청이 활성 씬을 미리보기 타깃에 그리지 않게). */
        Scene* findPreviewScene( SceneKey key ) const;
        /** @brief 미리보기 씬의 정책입니다. 미리보기 씬이 아니면 nullptr 입니다. */
        const ScenePreviewPolicy* findPreviewPolicy( const Scene* pScene ) const;
        /** @brief 미리보기 씬 목록입니다(만든 순서). */
        const vector<PreviewEntry>& getPreviewScenes() const { return _listPreviewScene; }

        /**
         * @brief 툴(인스펙터 · 선택 · 기즈모)이 겨누는 씬을 고릅니다. 로드된 씬이나 미리보기 씬이어야 하고, 아니면 false 입니다(바뀌지 않음).
         * @details 활성 씬(게임이 돌리는 월드)과 다릅니다 — 프리팹 창에 초점을 두어도 게임 월드는 그대로입니다. 미리보기 창(`editor::EditorPreviewPanel`)이 포커스를 얻을 때 겨누고 잃을 때 놓습니다.
         */
        bool focusScene( Scene* pScene );
        /** @brief 초점 씬을 활성 씬으로 되돌립니다. */
        void clearSceneFocus() { _pFocusedScene = nullptr; }
        /** @brief 툴이 겨누는 씬입니다. 고른 적이 없거나 그 씬이 내려졌으면 활성 씬입니다. */
        Scene* getFocusedScene() const { return _pFocusedScene != nullptr ? _pFocusedScene : _pActiveScene; }

        /** @brief 비동기 로드로 만든 씬 초기화에 쓸 디바이스를 설정합니다. */
        void setRenderBinding( ISceneRenderBinding* pRenderBinding ) { _pRenderBinding = pRenderBinding; }
        /** @brief 현재 활성 씬을 반환합니다. */
        Scene* getActiveScene() const { return _pActiveScene; }
#if defined( SW_DO_CHECKS )
        /** @brief 활성 씬을 비동기로 읽어 바꾸기까지 걸린 시간입니다. 그 길로 열지 않았으면 없습니다(디버그 통계). */
        optional<Duration> findActiveSceneLoadDuration() const { return _activeLoadDuration; }
#endif
        /**
         * @brief 활성 씬의 오브젝트 매니저입니다. 활성 씬이 없으면 nullptr 입니다.
         * @details 활성 씬을 다루는 개발 명령 · 자동화 · 디버그 HUD · 게임 인스턴스 · 에디터가 모두 이 한 곳으로 찾는다 —
         *          "활성 씬 → 오브젝트 매니저" 를 파일마다 다시 쓰지 않는다.
         */
        GameObjectManager* findActiveObjectManager() const;
        /**
         * @brief 월드가 플레이 중인지 정합니다. 바뀌면 활성 씬의 오브젝트 매니저에 `beginPlay` · `endPlay` 를 부릅니다.
         * @details 플레이 중에 활성 씬이 바뀌면 나가는 씬은 끝나고 들어오는 씬이 시작합니다. 에디터가 없으면 App 이 켜고(`GameHostLoop`),
         *          에디터가 있으면 Play · Stop 이 켜고 끕니다. App · Shipping 에서도 켜야 onBeginPlay 가 불립니다(시퀀스 자동 재생 ·
         *          대화 그래프 로드 · 물리 동기화가 거기에 기댄다).
         */
        void setScenePlaying( bool bPlaying );
        /** @brief 월드가 플레이 중이면 true 입니다. */
        bool isWorldPlaying() const { return _bWorldPlaying; }
        /** @brief 월드의 플레이가 바뀔 때 부를 함수 목록입니다(언리얼 `FWorldDelegates::OnWorldBeginPlay` · `FEditorDelegates::EndPIE` 자리) — 씬의 컴포넌트가 시작하기 앞 · 끝난 뒤에 범위를 켜고 끈다. */
        WorldPlayChangedDelegate& onWorldPlayChanged() { return _onWorldPlayChanged; }
        /** @brief 씬이 활성이 될 때 부를 함수 목록입니다(`SceneActivatedDelegate`) — 그 씬의 내용이 시작하기 앞이다. 구독은 돌려받은 `Subscription` 이 풉니다. */
        SceneActivatedDelegate& onSceneActivated() { return _onSceneActivated; }
        /**
         * @brief 에디터 모듈을 리로드하는 동안 플레이 전 편집 씬의 롤백 스냅샷을 맡습니다. 앞에 맡긴 것은 버립니다.
         * @details 월드는 리로드 너머로 계속 돈다 — 새 에디터 이미지가 `takePlaySnapshot` 으로 되찾아 Stop 이 편집 씬을 되돌린다. 형이 엔진 것이라
         *          옛 이미지와 함께 모양이 바뀌지 않아 바이트로 옮기지 않는다(`ScenePlaySnapshot.h`).
         */
        void stashPlaySnapshot( unique_ptr<ScenePlaySnapshot> snapshot );
        /** @brief 맡긴 롤백 스냅샷을 꺼내고 칸을 비웁니다. 없으면 nullptr 입니다. */
        [[nodiscard]] unique_ptr<ScenePlaySnapshot> takePlaySnapshot();
        /**
         * @brief 이 매니저가 앞으로 받아들이는 로드 · 활성 씬에 넣을 넷 링크입니다(`SceneNetContextSubsystem`) — 게임 인스턴스가 전역 세션을 열고 건다. 미리보기 씬에는 넣지 않는다(미리보기 월드는 만드는 쪽이 자기 링크를 올린다).
         * @details 이미 활성인 씬에도 바로 올린다. 값이 비어 있으면(세션 없음) 씬의 링크는 비어 있어 혼자 도는 월드다.
         */
        void setNetContext( const SceneNetContext& value );
        /** @brief 다음에 받아들이는 씬부터 넣을 넷 링크입니다 — 지금 활성 씬은 그대로 둔다. 다른 서버로 옮기며 씬도 바꿀 때 쓴다(떠나는 씬의 컴포넌트가 새 서버에 붙지 않게). */
        void setNextSceneNetLink( const SceneNetContext& value ) { _netLink = value; }
        /** @brief 활성 씬이 바뀐 횟수입니다. 에디터가 씬 로드 · 새 씬 동기화에 씁니다. */
        uint64 getSceneGeneration() const { return _sceneGeneration; }
        /** @brief 비동기 로드가 진행 중이거나 교체 대기면 true 입니다. */
        bool isTransitioning() const;
        /**
         * @brief 모듈을 내리기 앞에 도는 씬 로드를 멈추고 지은 씬을 없앱니다. 요청은 남아 다음 `updateTransitions` 가 새 타입 표로 다시 띄웁니다.
         * @details 요청자의 약속은 그대로다 — 리로드가 이동 하나를 실패로 만들지 않는다. 새로 선 모듈은 `replayPendingLoadRequests` 로 그 요청을 다시 받는다.
         */
        void suspendPendingLoad();
        /** @brief 아직 끝나지 않은 로드 요청(도는 것 · 대기열)을 @p handler 에 요청 순서로 다시 알립니다. 리로드 뒤 새로 구독한 쪽이 이어받습니다. */
        void replayPendingLoadRequests( const SceneLoadRequestedHandler& handler ) const;
        /** @brief 진행 중인 비동기 씬 로드를 취소하거나 끝날 때까지 기다리고 대기열을 비웁니다(플레이 종료 · 종료 펜스용). */
        void cancelPendingAsyncLoads();
        /**
         * @brief 앱이 끝나는 중이니 도는 비동기 로드는 일찍 끝내라는 협조 신호를 올립니다(기다리지 않는다). 로드 잡은 시작 앞과 파싱 뒤(인스턴스화 앞)에서 읽고 돌아간다.
         * @details `cancelPendingAsyncLoads` 와 달리 약속을 채우거나 기다리지 않는다 — 종료의 태스크 비우기(`GameHostLoop::flushRenderWorkers`)가 그 앞에서 부른다.
         *          이미 인스턴스화 중인 로드는 끊지 못하고 끝까지 돈다(`Scene::instantiate` 에 중단 점이 없다). 올린 뒤에는 이 매니저가 새 로드를 받지 않는다 — 종료 경로 전용이다.
         */
        void requestAsyncLoadStop();
        /**
         * @brief 워커에서 짓는 중인 씬 로드가 끝날 때까지 기다립니다. 결과는 버리지 않고 다음 `update` 가 받습니다(언리얼 `FlushAsyncLoading` 자리).
         * @details 로드 잡은 타입 표(`TypeInfo` 의 상속 프로퍼티 · 검증 캐시)를 읽고 고친다. 타입을 등록 · 해제하는 쪽은 모든 타입의 그 캐시를 비우므로
         *          먼저 이것을 불러 둘이 겹치지 않게 한다. 짓는 동안 표가 바뀌지 않으니 세대 비교(`_typeTableGeneration`)의 다시 짓기는 기다린 뒤의 등록에서만 일어난다.
         */
        void waitForPendingLoad() const;
        /**
         * @brief 씬 로드를 되풀이해 누수 곡선을 잽니다(`LoadLeakCheck`, 누수 탐지 L3). 프레임마다 `update` 가 진행하고 끝나면 판정을 로그로 남깁니다.
         * @return 시작하지 못하면 false 입니다(이미 도는 중 · 프로파일러 없음 · 경로 없음).
         */
        [[nodiscard]] bool startLoadLeakCheck( string_view path, uint32 measuredRounds ) { return _leakCheck.start( path, measuredRounds ); }
        /** @brief 로드된 씬을 모두 반환합니다. */
        const vector<unique_ptr<Scene>>& getLoadedScenes() const { return _listLoadedScene; }
        /**
         * @brief 올라와 있는 모든 씬(로드된 씬, 미리보기 씬 차례)을 @p outListScene 에 모읍니다(비우고 채운다).
         * @details "어느 씬을 훑을 것인가" 를 한 곳에서 정한다 — 모듈 경계(언로드 전에 그 모듈의 컴포넌트를 지우기 · 틱 단계 다시 짓기)와 씬 사이 참조 검사
         *          (`GameObjectReference::tryGetReferenceTo`)는 모든 씬이 대상이다. 미리보기 씬을 빠뜨리면 열린 편집기가 사라진 코드의 컴포넌트를 틱한다.
         */
        void collectAllScenes( vector<Scene*>& outListScene ) const;
        /** @brief 이 매니저와 그 씬이 쓰는 엔진 서비스 묶음입니다. */
        const SceneEngineSubsystems& getSceneEngineSubsystems() const { return _services; }

        /**
         * @brief 루트 오브젝트를 플레이 중 씬 전환 너머로 가져갑니다 — 유니티 `Object.PersistAcrossScenes` · 언리얼 심리스 트래블의 액터 목록 자리입니다.
         * @details 활성 씬이 바뀔 때 표시된 루트와 그 자손을 새 씬에 같은 오브젝트 · 컴포넌트 id 로 다시 만듭니다(반사 상태 · 이름 · 소켓 부착이
         *          따라가고 핸들이 이어집니다). PROPERTY 밖 상태는 코덱이 있는 컴포넌트(`ComponentStateCodec` — 가방 · 지갑 · 퀘스트 일지 …)만 옮깁니다. 다시 만드는 것이라 포인터는 새것이고 `onBeginPlay` 가 다시 불립니다
         *          (되돌리기 · 핫 리로드와 같은 계약). 루트가 아니거나 플레이 중이 아니면 경고하고 무시합니다(유니티도 루트만 · 플레이 모드에서만 받는다). 플레이를 멈추면 표시를 잊습니다.
         */
        void markPersistent( GameObject* pRoot );

        /**
         * @brief 이전 씬의 오브젝트가 무효가 될 때(활성 씬 교체 · `shutdown`) 알리는 델리게이트입니다. 알림은 이전 씬을 언로드하기 전에 갑니다.
         * @details 구독자는 이 매니저보다 오래 살아야 합니다. 호스트는 매니저를 먼저 해제하므로 구독을 따로 해제하지 않습니다.
         */
        GameObjectsInvalidatedDelegate& onGameObjectsInvalidated() { return _onGameObjectsInvalidated; }
        /**
         * @brief 돌려받은 구독이 살아 있는 동안 이 서브시스템의 프레임 틱(`update`)이 활성 씬을 돌리지 않게 합니다.
         * @details 다른 길이 그 씬을 직접 돌릴 때 쓴다 — 리플레이 재생은 기록한 틱을 `Scene::update` 로 돌리므로 호스트 프레임이 같은 씬을 dt 0 으로 한 번 더 틱하면
         *          컴포넌트 틱(1인칭 시점 되돌리기 같은)이 그 틱의 결과를 덮었다. 시간을 0 으로 멈추는 것(`GameTimeScaleSubsystem::addPauseRequest`)은 틱을 막지 않는다.
         *          언리얼 데모 재생이 재생 월드만 틱하고 원래 월드를 틱하지 않는 자리다.
         */
        [[nodiscard]] Subscription suspendActiveSceneUpdate();
        /** @brief 씬 로드를 받아들일 때 알리는 델리게이트입니다(`SceneLoadRequestedDelegate`). 구독은 돌려받은 `Subscription` 이 풉니다. */
        SceneLoadRequestedDelegate& onSceneLoadRequested() { return _onSceneLoadRequested; }

    private:
        /**
         * @class LoadLeakCheck
         * @brief 씬 로드 곡선 감시 값입니다. `SceneSubsystem` 가 하나 들고 프레임마다 `update` 를 부릅니다(메인 스레드).
         * @details 언리얼의 `memreport` 를 로드 전후로 되풀이해 보는 일, 유니티 메모리 프로파일러의 스냅샷 비교에 해당하는 일을 한 명령으로 묶는다.
         *          한 회차는 "창 열기 → 씬 로드 → 빈 씬으로 교체(로드한 씬 언로드) → 몇 프레임 기다림 → 창 닫기" 이고, 창이 닫힐 때 아직 살아 있는 블록이 그 회차의 남은 양이다.
         *          빈 씬 자체도 창 안에서 태어나므로 로드 없이 빈 씬만 만든 대조 회차를 먼저 재어 그 양을 뺀다. 점은 대조를 뺀 남은 양의 누적 합이라 회차마다 같은 양이 새면
         *          기울기가 그 양으로 나온다(회차 하나씩만 보면 일정한 누수가 평평하게 보인다). 로드가 프레임을 돌아야 끝나므로(스트리밍 · 업로드) 프레임마다 `update` 가 상태를 한 칸씩 옮긴다.
         *          기준선 창(`captureMemoryLeakBaseline`)이 열려 있으면 닫고 시작하며, 끝나면 `TagTotals` 창을 다시 열어 종료 보고가 비지 않게 한다.
         */
        class SW_API LoadLeakCheck
        {
        public:
            LoadLeakCheck();

            /**
             * @brief 측정을 시작합니다. 워밍업(`LeakCurveCriteria::kDefaultWarmupRounds`)과 @p measuredRounds 회의 로드를 되풀이합니다.
             * @return 이미 도는 중이거나 프로파일러 · 경로가 없으면 false 입니다(이유는 로그).
             */
            [[nodiscard]] bool start( string_view scenePath, uint32 measuredRounds );
            /** @brief 측정이 도는 중이면 true 입니다. */
            bool isRunning() const { return _phase != Phase::Idle; }
            /** @brief 프레임마다 한 칸 진행합니다. 끝나면 판정을 로그로 남기고 `TagTotals` 창을 다시 엽니다. */
            void update( SceneSubsystem& manager );

        private:
            ENUM()
            enum class Phase : uint8
            {
                Idle,
                Loading,     ///< 씬 로드 요청이 끝나기를 기다린다(대조 회차는 건너뛴다)
                Stabilizing, ///< 빈 씬으로 바꾼 뒤 지연 해제가 다 돌 프레임(`SceneLoadLeakCheckInternal::kStabilityFrames`)을 기다린다
            };

            /** @brief 회차 하나를 시작합니다 — 창을 열고(대조 회차가 아니면) 로드를 요청합니다. */
            void beginRound( SceneSubsystem& manager );
            /** @brief 회차 하나를 마칩니다 — 창을 닫아 남은 양을 점으로 모으고 다음 회차나 끝으로 갑니다. */
            void endRound();
            /** @brief 모든 회차가 끝났다 — 판정하고 로그를 남기고 `TagTotals` 창을 다시 엽니다. */
            void finish();

        private:
            Phase                   _phase;
            string                  _scenePath;
            uint32                  _totalRounds;     ///< 워밍업 + 측정 회차 수(대조 회차는 따로)
            uint32                  _round;           ///< 지금 회차(0 이 대조 회차, 1 부터 로드 회차)
            uint32                  _stabilityFrames; ///< `Stabilizing` 에서 지난 프레임 수
            uint64                  _controlBytes;    ///< 대조 회차에서 남은 바이트(빈 씬 몫)
            uint64                  _controlBlocks;   ///< 대조 회차에서 남은 블록 수
            uint64                  _sumBytes;        ///< 대조를 뺀 남은 바이트의 누적 합
            uint64                  _sumBlocks;       ///< 대조를 뺀 남은 블록 수의 누적 합
            TaskFuture<SceneHandle> _loadFuture;
            vector<LeakCurvePoint>  _listPoint;
            LeakCurveResult         _result;
        };

        friend struct SceneSubsystemTestAccess; ///< 테스트만 비공개 멤버를 본다

        // 프레임 틱은 엔진 루프만 부른다(`Engine::Frame::updateScenes`) — 게임 모듈이 한 프레임에 두 번 틱하는 길이 없다.
        friend class Engine;
        /** @brief 열기 전에 미리 읽는 씬 하나입니다. */
        struct AheadPreload
        {
            string                 _path;
            unique_ptr<PreloadJob> _pJob;
            uint32                 _heldFrames{ 0 }; ///< 마지막으로 청한 뒤 지난 프레임 수
        };
        struct AsyncSceneLoadState
        {
            mutex                    _mutex;
            unique_ptr<Scene> _scene SW_GUARDED_BY( _mutex ); ///< 워커가 지은 씬 — 워커가 넣고 게임 스레드가 꺼낸다
            /// 쿠킹 목록(`ScenePreloadList`)이 없는 씬에서 워커가 지은 씬으로 모은 미리 읽을 에셋 — 게임 스레드가 나눈 등록 앞에서 꺼내 미리 읽기를 세운다
            vector<string> _listPreloadAsset SW_GUARDED_BY( _mutex );
            atomic<bool>                     _bReady{ SW_FALSE };
            atomic<bool>                     _bAccepting{ true };
            /// 지금 로드의 중단 원천(`dispatchLoad` 가 로드마다 새로 만들고 토큰을 잡 인자로 넘긴다 — 게임 스레드만 만진다). `requestAsyncLoadStop`(종료)과
            /// 다른 경로의 요청이 대기열에 들 때(밀려난 로드) 올린다. `Scene::instantiate` 가 씬 오브젝트마다 읽는다
            StopSource               _stop;
            TaskPromise<SceneHandle> _promise{};
            uint32                   _typeTableGeneration{ 0 }; ///< 로드를 띄울 때의 `TypeRegistry::getGeneration` — 다르면 짓는 동안 타입(생성 함수)이 바뀌었다
            SceneEngineSubsystems    _services{};               ///< 워커가 짓는 씬에 넘길 묶음(`initializeSubsystem` 이 적는다 — 워커는 전역 표를 읽지 않는다)
        };
        /** @brief 활성 씬을 @p absPath 에 쓰고, @p sourceID 가 있으면 씬의 소스로 삼습니다. 저장이 막혔거나 활성 씬이 없으면 false 입니다. */
        [[nodiscard]] bool writeActiveScene( const AbsolutePath& absPath, const string& sourceID );
        /** @brief 활성 씬만 틱합니다. 붙잡힌 동안(`suspendActiveSceneUpdate`)에는 틱하지 않습니다. */
        void update( GameSeconds deltaTime );
        /**
         * @brief 이번 프레임에 그려질 미리보기 씬(@p listDrawnSceneKey)을 실제 경과로 틱합니다. 배속은 그 씬의 세계 시계가 곱하고, 전역 `GameTimeScaleSubsystem` 은 곱하지 않습니다(게임 월드 전용).
         * @details 활성 씬 틱과 별개로 프레임마다 한 번 부릅니다(`Engine::Frame::updateScenes` 가 호스트의 미리보기 뷰 요청에서 키를 모아 넘긴다).
         *          정책이 `ScenePreviewTick::External` 이거나 키가 목록에 없는 씬은 건너뜁니다. 틱 중에 미리보기 씬을 만들거나 내리지 마십시오.
         */
        void updatePreviewScenes( RealSeconds unscaledDeltaTime, vector_reference<const SceneKey> listDrawnSceneKey );
        /** @brief 로드된 씬을 내리고 종료합니다(`shutdownSubsystem` 과 소멸자가 부른다). */
        void shutdown();
        /**
         * @brief 씬을 받아들이는 유일한 길입니다 — 디바이스가 걸려 있으면 `Scene::initialize` 를 부르고 @p role 의 목록에 넣습니다.
         * @details 만들기(`createScene` · `createEmptyActiveScene` · `createPreviewScene`)와 비동기 로드 결과가 모두 여기로 옵니다. 길마다 초기화 여부가 갈리지 않게 하려고 한 곳에 둡니다.
         */
        Scene* applyScene( unique_ptr<Scene> scene, SceneRole role );
        /** @brief 워커가 지은 씬의 쥔 등록을 이번 프레임 몫만큼 부릅니다(`gv_sceneRegisterComponentsPerFrame` · `gv_sceneRegisterBudgetMicroseconds`). 이제 받아도 되면 true, 남았으면 false 입니다. */
        [[nodiscard]] bool processPendingSceneRegistration();
        /** @brief 씬을 언로드하고 목록에서 제거합니다. */
        void unloadScene( Scene* pScene );
        /** @brief 활성 씬을 바꿉니다. `_pActiveScene` 대입은 모두 여기로 옵니다. */
        void activateScene( Scene* pScene );
        /** @brief 표시된 영속 루트와 그 자손을 @p pFrom 에서 @p pTo 로 같은 id 로 옮겨 심습니다. 사라진 루트는 표시에서 뺍니다. */
        void carryPersistentObjects( Scene* pFrom, Scene* pTo );
        /** @brief `onGameObjectsInvalidated` 구독자에게 알립니다(활성 씬이 바뀔 때 · 종료). */
        void broadcastGameObjectsInvalidated();
        /**
         * @brief 워커에 로드를 실제로 띄웁니다. 이 로드의 결과를 받을 약속을 함께 넘깁니다.
         * @details 요청 경로와 대기열 경로가 같은 자리로 모입니다 — 대기열에 넣은 요청자가 쥔 future 와 실제 로드의 약속이
         *          갈리지 않게.
         */
        bool dispatchLoad( string_view path, TaskPromise<SceneHandle> promise, SceneLoadType type );
        /** @brief 워커에서 씬을 로드하는 잡 본문입니다. TaskArgs 는 AsyncSceneLoadState shared_ptr 와 경로 문자열입니다. */
        static void loadSceneAsyncJob( const TaskArgs& args );
        /** @brief 대기열 요청이 있으면 비우고 그 약속을 빈 핸들로 채웁니다(요청자의 future 가 끝나지 않은 채 남지 않게). */
        void discardQueuedRequest();

        /**
         * @brief 청크를 기다리는 씬(`_chunkWaitPath`)을 한 프레임 진행합니다 — 준비되면 로드를 띄우고, 실패하면 약속을 비우고, 다른 씬이 대기열에 들면 그것으로 바꾼다.
         * @details 언리얼 청크 설치를 기다린 뒤 맵을 여는 흐름 · 유니티 Addressables 의 `LoadSceneAsync` 가 의존 번들을 먼저 받는 것과 같은 자리다.
         */
        void updateChunkWait();
        /** @brief 씬 @p path 의 프리로드 목록으로 세트를 만듭니다(붙들기 포함). 목록이 없거나 비었거나 껐으면 nullptr 입니다. */
        unique_ptr<PreloadJob> createScenePreload( string_view path ) const;
        /** @brief 경로 @p listAsset 로 세트를 만듭니다(붙들기 포함). 비었으면 nullptr 입니다. 쿠킹 목록과 워커가 모은 목록이 같은 설정으로 선다. */
        unique_ptr<PreloadJob> createScenePreload( vector<string> listAsset ) const;
        /** @brief 워커가 모은 목록(`AsyncSceneLoadState::_listPreloadAsset`)을 꺼내, 세운 미리 읽기가 없고 대기열이 비었으면 세트를 세우고 첫 요청을 냅니다. */
        void beginCollectedScenePreload();
        /** @brief 요청한 씬의 프리로드를 시작합니다 — 미리 읽던 씬(`preloadScene`)이면 그 세트를 이어받는다. 목록이 없으면 아무것도 하지 않습니다(`tryGetLoadProgress` 참고). */
        void beginScenePreload( string_view path );
        /** @brief 프리로드 세트를 한 프레임 진행하고, 로드가 끝난 뒤 붙든 프레임이 차면 놓습니다(`updateTransitions` 가 부른다). */
        void updateScenePreload();
        /** @brief 미리보기 씬의 정책을 바꿉니다. 미리보기 씬이 아니면 false 입니다. 오디오 · 물리 · 플레이 설정은 바로 적용됩니다. */
        bool setPreviewPolicy( Scene* pScene, const ScenePreviewPolicy& policy );
        /** @brief 씬 전환 너머로 가져갈 오브젝트로 표시되어 있으면 true 입니다. */
        bool isPersistent( const GameObject* pObject ) const;

    private:
        vector<unique_ptr<Scene>> _listLoadedScene;
        vector<uint64>            _listPersistentObjectID; ///< `markPersistent` 로 표시한 루트의 오브젝트 id(옮겨 심어도 같다)
        Scene*                    _pActiveScene;
        vector<PreviewEntry>      _listPreviewScene;     ///< `createPreviewScene` 로 만든 미리보기 씬(로드된 씬 목록과 따로)
        Scene*                    _pFocusedScene;        ///< `focusScene` 으로 고른 씬(nullptr 이면 활성 씬)
        IDAllocator<uint64>       _sceneSerialAllocator; ///< 씬 핸들 번호
        IDAllocator<uint32>       _previewKeyAllocator;  ///< 미리보기 씬 키
        uint8                     _bWorldPlaying : 1;    ///< `setScenePlaying`
        uint8                     _bShutDown     : 1;    ///< `shutdown` 을 지났다(두 번 거두지 않는다). `initializeSubsystem` 이 다시 연다
        uint8                     _bRestartLoad  : 1;    ///< `suspendPendingLoad` 가 멈춰 둔 로드가 있다 — 다음 `updateTransitions` 가 같은 약속으로 다시 띄운다
        uint64                    _sceneGeneration;
        ISceneRenderBinding*      _pRenderBinding;
        SceneEngineSubsystems     _services; ///< 생성자가 읽고 `initializeSubsystem` 이 다시 읽은 엔진 서비스 묶음(빌림)

        shared_ptr<AsyncSceneLoadState> _asyncLoad;
        string                          _queuedPath;
        string                          _inFlightPath;  ///< 지금 도는 로드의 경로(`dispatchLoad`). 대기열 요청이 다른 경로면 그 로드를 멈춘다
        SceneLoadType                   _inFlightType;  ///< `_inFlightPath` 를 요청한 까닭
        SceneLoadType                   _queuedType;    ///< `_queuedPath` 를 요청한 까닭
        string                          _chunkWaitPath; ///< 미룬 청크(`AssetManager::prepareSceneChunks`)가 준비되기를 기다리는 씬 — 비어 있지 않으면 로드를 아직 띄우지 않았다(약속은 `_asyncLoad`)
        /** @brief 대기열에 든 요청의 약속. 대기열은 한 자리이므로 이것도 하나다. */
        TaskPromise<SceneHandle> _queuedPromise;
        atomic<bool>             _bLoadInFlight;
        TaskHandle               _loadHandle;
        /**
         * @brief 이 매니저가 띄운 씬 로드 태스크 전부를 묶는 그룹입니다(핸들 하나는 다시 띄우면 덮인다). 종료 · 취소는 엔진 전체(`waitAll`)가 아니라 이것만 기다립니다.
         * @details 처음 띄울 때 만들고 게임 스레드에서만 씁니다.
         */
        TaskGroupHandle                _loadTaskGroup;
        string                         _saveBlockReason;          ///< 비어 있지 않으면 씬 저장을 막는다(`setSaveBlockReason`)
        GameObjectsInvalidatedDelegate _onGameObjectsInvalidated; ///< `onGameObjectsInvalidated`
        SceneLoadRequestedDelegate     _onSceneLoadRequested;     ///< `onSceneLoadRequested`
        WorldPlayChangedDelegate       _onWorldPlayChanged;       ///< `onWorldPlayChanged`
        SceneActivatedDelegate         _onSceneActivated;         ///< `onSceneActivated`
        SceneNetContext                _netLink;                  ///< 새로 받아들이는 씬에 올릴 넷 링크(`setNetContext`). 비어 있으면 올리지 않는다

        unique_ptr<PreloadJob>        _pScenePreload;     ///< 로드 중이거나 끝난 지 얼마 안 된 씬의 프리로드. 없으면 nullptr
        uint32                        _preloadHeldFrames; ///< 로드가 끝난 뒤 프리로드를 붙들고 지난 프레임 수
        vector<AheadPreload>          _listAheadPreload;  ///< 열기 전에 미리 읽는 씬들(`preloadScene`)
        LoadLeakCheck                 _leakCheck;         ///< 씬 로드 누수 곡선 감시 값(`startLoadLeakCheck`)
        unique_ptr<ScenePlaySnapshot> _heldPlaySnapshot;  ///< 에디터 모듈 리로드 동안 맡은 롤백 스냅샷(`stashPlaySnapshot`). 없으면 nullptr
#if defined( SW_DO_CHECKS )
        MonotonicNanoseconds _loadStartTime{};    ///< `dispatchLoad` 가 로드 잡을 띄운 시각
        optional<Duration>   _activeLoadDuration; ///< `findActiveSceneLoadDuration`
#endif
        uint32             _activeUpdateHoldCount{ 0 }; ///< 살아 있는 `suspendActiveSceneUpdate` 구독 수(게임 스레드)
        SubscriptionList<> _activeUpdateHolds;          ///< `suspendActiveSceneUpdate` 가 낸 구독 — 맨 끝이라 먼저 닫힌다

        SW_SUBSYSTEM_SLOT( SceneSubsystem, Required, GameVisible );
    };

    namespace engine
    {
        /** @brief 지금 활성 씬과 그 오브젝트를 찾습니다(씬 서브시스템이 없으면 nullptr). */
        struct SW_API ActiveSceneUtil
        {
            /**
             * @brief 엔진 범위 씬 매니저의 활성 씬 오브젝트 매니저입니다. 엔진 서비스 바인딩 전이거나 활성 씬이 없으면 nullptr 입니다.
             * @details 엔진 서비스 창구로 씬을 찾는 쪽(개발 명령 · 자동화 · 디버그 HUD)의 한 창구입니다. 게임 · 에디터 범위는 자기 창구로
             *          `SceneSubsystem` 을 찾은 뒤 멤버 `findActiveObjectManager()` 를 부릅니다.
             */
            static GameObjectManager* findActiveObjectManager();

            /** @brief 엔진 범위 씬 매니저의 활성 씬입니다. 엔진 서비스 바인딩 전이거나 활성 씬이 없으면 nullptr 입니다. */
            static Scene* findActiveScene();
        };
    } // namespace engine
} // namespace sw
