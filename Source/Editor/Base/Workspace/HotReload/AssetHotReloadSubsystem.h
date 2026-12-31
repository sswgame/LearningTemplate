/**
 * @file AssetHotReloadSubsystem.h
 * @brief 실행 중 `Content/` 변경을 감지해 엔진 캐시가 다시 읽게 합니다. 에디터 전용 개발 기능이며 배포본에는 감시가 없습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/TimePoint.h"

#include "Dev/Tools/FileWatch/FileChangeWatcher.h"

#include "Editor/Base/EditorSubsystem.h"
#include "Editor/Base/Workspace/Asset/EditorAssetImportJob.h"
#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/Serializer/ReloadResult.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AssetManager;
    class GameObjectManager;

    struct AssetIdentityRules; // Engine/Data/Serialization/Reference/AssetIdentityRules.h — 엔진 이름 공간이다
    struct AssetIndexEntry;    // Engine/Data/Content/AssetIndex.h

    class IModuleStateTable;
    struct MaterialGraphSourceList; // Dev/Tools/Material/MaterialGraphCooker.h
} // namespace sw

namespace sw::editor
{
    template <typename TInput, typename TResult>
    class EditorBackgroundJob;
    struct AssetIdentityReadInput;
    class AssetReferenceTracker;
    class EditorAssetIndex;

    /**
     * @class AssetHotReloadSubsystem
     * @brief `Content/` 하위 변경을 폴링해, 그 파일을 가진 엔진 캐시(`AssetCacheBase`)가 다시 읽게 합니다.
     * @details 종류별 분기가 없다. 어느 캐시가 읽을지, 먼저 쿠킹할지는 `EditorAssetTypeRegistry::findReloadRoute` 의 테이블이 정한다.
     *          엔진 캐시는 자기 런타임 파일을 그 즉시 다시 읽을 뿐이고(로드), 소스 임포트, 감시, 씬 알림은 여기(에디터)에 있다.
     *          새 에셋 종류를 추가해도 이 파일은 고치지 않는다. 예외는 여러 프레임에 걸치는 머티리얼 그래프 생성물 갱신(`GraphRefresh`) 하나다 — 표의 임포터 칸은 그 자리에서 끝나는 함수라
     *          워커 훑기와 게임 스레드 컴파일을 여기 `update` 가 잇는다.
     *          연쇄 리로드: 바뀐 에셋을 로드할 때 펼쳐 넣은 에셋(표의 칸 `AssetReloadRoute::_referenceUse`)이 로드돼 있으면 같은 프레임에 의존 순서로 다시 읽는다
     *          (`EditorAssetIndex::planDependents`). 누가 무엇을 쓰는지는 에디터 전역의 참조 역색인(`AssetReferenceTracker`, 이 서브시스템이 소유)이 답한다.
     */
    REFLECT( DevReflect )
    class AssetHotReloadSubsystem : public EditorSubsystem
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( "AssetHotReloadSubsystem", MemoryTag::Editor );

        /**
         * @brief 동시에 기억하는 바뀐 파일 수의 한도입니다. 넘으면 개별 파일을 알 수 없는 것으로 치고 전체를 다시 읽게 합니다.
         * @details 바뀐 파일은 워커가 읽는다(`EditorAssetIndexChangeInput::read`). 이만큼 넘으면 훑기 캐시로 도장이 같은 파일을 건너뛰는 전체 스캔이 파일마다 읽기보다 싸다.
         */
        static constexpr size_t kMaxTrackedChangedPaths = 8192;
        /** @brief 감시를 시작하지 않은 채 만듭니다. */
        AssetHotReloadSubsystem();
        /** @brief 감시를 정리합니다. */
        ~AssetHotReloadSubsystem() override;

        // EditorSubsystem — 에디터 범위가 의존 순서로 초기화하고 역순으로 종료 · 소멸한다.
        SubsystemInitResult initializeSubsystem() override
        {
            (void)initialize(); // 콘텐츠 루트가 없으면(팩만 실린 실행) 꺼진 채로 둔다
            return SubsystemInitResult::Succeeded;
        }
        void               shutdownSubsystem() override { shutdown(); }
        void               resetToFreshEditor() override {}                                                            // 디스크의 변경과 맞춘 상태라 단계와 무관하다
        [[nodiscard]] bool hasPendingFrameJob() const override { return isImportBusy() || _graphRefresh.isPending(); } // 끝난 임포트 · 그래프 훑기의 반영은 `update` 가 프레임에서 한다

        AssetHotReloadSubsystem( const AssetHotReloadSubsystem& )            = delete;
        AssetHotReloadSubsystem& operator=( const AssetHotReloadSubsystem& ) = delete;

        /**
         * @brief 에디터 프레임마다 호출해 변경 이벤트를 꺼내고, 끝난 임포트 잡의 결과를 가져와 다음 잡을 시작합니다. 에디터 스레드에서만 부릅니다.
         * @details 캐시 리로드와 씬 알림은 모두 이 함수 안(감시 대리자와 잡 결과 처리)에서 에디터 스레드가 한다. 워커는 원본을 임포트해 파일을 쓸 뿐이다.
         */
        void update();

        /**
         * @brief `Content/` · 작업 도메인 아래의 파일이나 폴더가 바뀔 때마다 하나씩 올라가는 번호입니다. 종류와 무관하게 만들기, 지우기, 이름 바꾸기, 고치기가 모두 해당합니다.
         * @details 디스크 목록을 가진 화면(콘텐츠 브라우저)은 지난번 번호와 다르면 목록을 다시 읽는다. 에디터 바깥(탐색기, git)의 변경도 센다.
         */
        uint64 getContentChangeSerial() const { return _changedPaths.getSerial(); }
        /** @brief @p diskPath 의 내용 해시가 @p inoutHash 와 다르면 true 이고 @p inoutHash 를 새 해시로 바꿉니다. 파일이 없으면 false 입니다(지운 파일은 다시 읽을 것이 없다). */
        [[nodiscard]] static bool updateContentHash( const DiskPath& diskPath, uint64& inoutHash );
        /**
         * @brief 변경 번호 @p serial(`getContentChangeSerial`)이 @p inoutSeenSerial 과 다르면 @p diskPath 의 내용 해시를 @p inoutHash 와 견줘 바뀌었으면 true 입니다. 파일 하나를 보이는 창(효과 · 텍스처 미리보기)이 다시 읽을 때를 정한다.
         * @details 파일을 읽지 못하면(쓰는 중이거나 아직 없다) 번호를 소비하지 않는다. 소비하면 같은 저장을 다시 보지 않아 다음 변경까지 갱신이 멈춘다.
         */
        [[nodiscard]] static bool pollContentChange( const DiskPath& diskPath, uint64 serial, uint64& inoutSeenSerial, uint64& inoutHash );

        /**
         * @brief 마지막으로 꺼낸(또는 버린) 뒤 바뀐 파일의 에셋 id(소문자)를 꺼내 비웁니다. 디스크 목록을 가진 화면이 바뀐 파일만 다시 읽게 합니다(언리얼 에셋 레지스트리의 증분 갱신).
         * @return 개별 파일을 모두 알면 true 입니다. 수가 `kMaxTrackedChangedPaths` 를 넘었으면 false 이며 호출한 쪽이 전체를 다시 읽어야 합니다(@p outListPath 는 비어 있다).
         *         어느 쪽이든 기억은 비워진다. 폴더가 생기거나 사라지거나 옮겨지면 감시 창구가 안의 파일을 하나씩 알린다(`FileChangeWatcher` 스냅숏) — 폴더 사건은 세지 않는다.
         * @details 파일 추가 · 삭제도 id 로 올라온다 — 그것이 색인의 구조를 바꾸는지는 받는 쪽이 판단한다(저장은 새 이름으로 오므로 이름만으로는 알 수 없다).
         */
        [[nodiscard]] bool takeChangedPaths( vector<string>& outListPath );
        /** @brief 바뀐 파일의 기억을 비웁니다(전체를 다시 읽기 시작할 때 — 그 읽기가 이전 변경을 모두 담는다). */
        void discardChangedPaths();

        /** @brief 에디터 전역의 참조 역색인입니다. 아직 스캔하지 않았으면 `isReady` 가 false 다. */
        [[nodiscard]] const EditorAssetIndex& getReferenceIndex() const;
        /** @brief 참조 역색인이 에디터가 본 마지막 `Content/` 변경까지 반영했으면 true 입니다(`AssetReferenceTracker::isCurrent`). */
        [[nodiscard]] bool isReferenceIndexCurrent() const;
        /** @brief 이름 바꾸기와 옮기기가 참조를 고치며 갱신할 역색인입니다. 마지막 변경을 아직 반영하지 않았으면 nullptr 입니다(`AssetReferenceTracker::findCurrentIndex`). */
        [[nodiscard]] EditorAssetIndex* findCurrentReferenceIndex();
        /** @brief 진행 중인 역색인 스캔을 버리고 새로 스캔합니다. 에디터가 파일을 옮긴 직후 부른다(`AssetReferenceTracker::restartPendingScan`). */
        void restartPendingReferenceScan();
        /** @brief 역색인 스캔이 워커에서 진행 중이면 true 입니다. */
        [[nodiscard]] bool isReferenceScanPending() const;

        /**
         * @brief 에디터가 방금 저장한 에셋 하나(에셋 id)를 파일 감시를 기다리지 않고 그 자리에서 반영합니다 — 캐시 리로드 · 씬 알림 · 연쇄 리로드. 에디터 스레드에서만 부릅니다.
         * @details 문서 패널의 저장(`EditorDocumentPanel`)이 부른다. 저장한 파일의 도장(크기 · 쓰기 시각)을 기억해, 같은 저장이 뒤늦게 감시 사건으로 와도 두 번 읽지 않는다. `Content/` 밖의 문서는 감시 · 색인이 없어 그 캐시만 다시 읽는다.
         */
        void applySavedAsset( string_view assetID );
        /**
         * @brief 머티리얼 그래프 생성물의 입력(그래프 · 붙여 넣는 `.hlsli` · 팩 노드 선언)이 바뀌었으니 다시 맞춰 달라고 겁니다(`AssetSourceImporterFunction` 서명). 에디터 스레드에서만 부릅니다.
         * @details 어느 그래프가 그 파일을 쓰는지 따로 적지 않으므로 전부 봅니다(바뀌지 않은 생성물은 쓰지 않는다). 콘텐츠 트리는 워커가 훑고 컴파일 · 쓰기는 뒤의 `update` 가 합니다.
         * @return 늘 true 입니다 — 다시 맞추는 것이 그 파일의 리로드다.
         */
        static bool requestMaterialGraphRefresh( const AssetPaths& assetPaths, string_view relativePath );
        /** @brief 연쇄로 다시 읽은 에셋의 누적 수입니다. 시나리오가 `Editor.AssetCascadeReloadCount` 로 기다린다. */
        [[nodiscard]] uint64 getCascadeReloadCount() const { return _cascadeReloadCount; }

        /**
         * @brief 감시 울타리를 돌립니다 — 자동화 시나리오의 사본 폴더(`AutomationScratchWorkspace::prepare`)를 새로 만들었으면, 작업 도메인 폴더에 표지 파일을 쓰고 감시가 그 사건을 알릴 때까지 참을 돌려줍니다.
         * @details 에디터 밖의 쓰기는 OS 파일 감시가 알려야 변경 번호가 오른다. 알림 전에는 낡은 색인이 "맞다" 고 보인다(`AssetReferenceTracker::isCurrent`). 표지 사건이 왔으면 그 앞의 사본 쓰기도
         *          알려졌다(같은 감시 흐름의 순서). 시나리오 시작 차단 조건(`AutomationBlocker`)이 매 프레임 부른다. 5 초 안에 안 오면 오류를 남기고 풀어 시나리오가 멈추지 않게 한다.
         *          표지 사건이 온 뒤에도 사본이 일으킨 원본 임포트(`isImportBusy`)가 끝날 때까지 기다린다(시한 120 초, 넘으면 오류를 남기고 푼다) — 임포트가 워커에서 돌아 사건이 와도 결과가 아직 없을 수 있다.
         * @return 아직 기다리는 중이면 true 입니다. 사본을 새로 만든 적이 없거나 감시가 꺼져 있으면 false 입니다.
         */
        [[nodiscard]] bool pollContentWatchFence();

        /**
         * @brief 임포트 잡이 도는 중이거나 기다리는 원본이 있으면 true 입니다. 이 동안 임포트 결과를 읽는 쪽(캐시 리로드 · 검증)은 미뤄진다.
         * @details 자동화 시나리오가 "임포트 끝" 을 알 수 있도록 감시 값 `Editor.AssetImportBusy` 로도 나간다. 감시 울타리(`pollContentWatchFence`)도 이 값이 거짓이 될 때까지 기다린다.
         */
        [[nodiscard]] bool isImportBusy() const { return _importQueue.isBusy(); }
        /** @brief 지금 도는 임포트 잡의 원본 수입니다(없으면 0). 상태줄이 보인다. */
        [[nodiscard]] size_t getRunningImportCount() const { return _importQueue.getRunningCount(); }
        /** @brief 아직 잡에 싣지 않고 기다리는 임포트 요청 수입니다. 겹친 원본은 잡을 시작할 때 접으므로, 도는 잡을 기다리는 동안 다시 바뀐 원본은 그만큼 더 센다. */
        [[nodiscard]] size_t getQueuedImportCount() const { return _importQueue.getQueuedCount(); }
        /** @brief 끝난(성공 · 실패 · 건너뜀 포함) 원본 임포트의 누적 수입니다. 시나리오가 `WaitUntil` 로 기다리는 값이다. */
        [[nodiscard]] uint64 getFinishedImportCount() const { return _importQueue.getFinishedCount(); }

        /** @brief 임포트가 제 산출물이 아닌 파일을 덮게 되어 멈춘 원본 하나입니다(`AssetImportSummary::_listOverwriteRefused` 의 에디터 쪽 — 다시 올릴 임포터를 함께 든다). */
        struct OverwriteQuestion
        {
            EditorAssetImportItem _item;       ///< 멈춘 원본과 다시 올릴 임포터
            vector<AbsolutePath>  _listTarget; ///< 덮게 될 파일(곁 `.meta` 를 든 손 에셋)
        };
        /** @brief 답을 기다리는 덮어쓰기 질문입니다(상태줄의 확인 창이 보인다). 자동 실행(`-unattended`)은 묻지 않아 늘 비어 있다 — 그 실행에서는 임포트 실패로 남는다. */
        [[nodiscard]] const vector<OverwriteQuestion>& getOverwriteQuestionList() const { return _overwriteQuestions.getList(); }
        /** @brief 질문 목록이 바뀔 때마다(질문을 더하거나 답할 때) 늘어납니다. 같으면 목록에서 만든 값을 다시 짓지 않아도 된다. */
        [[nodiscard]] uint64 getOverwriteQuestionGeneration() const { return _overwriteQuestions.getGeneration(); }
        /**
         * @brief 덮어쓰기 질문 전부에 답합니다(언리얼 임포트의 덮어쓰기 확인). 에디터 스레드에서만 부릅니다.
         * @details @p bOverwrite 면 그 파일과 곁 `.meta` 를 지우고(`AssetImportPipeline::removeOverwriteTargets`) 원본을 다시 임포트에 올린다. 아니면 파일을 그대로 두고 질문을 닫는다.
         */
        void answerOverwrite( bool bOverwrite );

    private:
        /**
         * @class ImportQueue
         * @brief 바뀐 원본을 모아 한 번에 잡 하나로 워커에서 임포트하는 대기열입니다. 에디터 스레드에서만 부릅니다.
         * @details 원본은 기다리거나(`_listQueued`) 지금 잡이 읽는다(`_listRunning`). 결과를 아직 안 가져온 동안(`_bInFlight`)만 `_listRunning` 이 뜻이 있다.
         *          끝난 원본의 뒤처리(캐시 리로드 · 덮어쓰기 질문 · 역참조)는 바깥이 한다.
         */
        class ImportQueue
        {
        public:
            ImportQueue();

            bool   isBusy() const { return _bInFlight || _listQueued.empty() == false; }
            bool   isInFlight() const { return _bInFlight; }
            size_t getRunningCount() const { return _bInFlight ? _listRunning.size() : 0u; }
            size_t getQueuedCount() const { return _listQueued.size(); }
            uint64 getFinishedCount() const { return _finishedCount; }
            /** @brief 끝난 원본 임포트 하나를 셉니다. */
            void recordFinished() { ++_finishedCount; }

            /**
             * @brief 원본 하나를 기다리게 합니다. 같은 원본이 이미 기다리면 `start` 가 합친다.
             * @details 같은 원본을 지금 임포트하는 중이면 잡을 취소한다(다음 원본 전에 멈춘다) — 그 잡이 읽은 내용은 낡았다.
             */
            void request( string_view relativePath, AssetSourceBatchImporterFunction pfnImport );
            /** @brief 기다리는 원본 전부를 잡 하나로 시작합니다. 앞 잡이 아직 돌면 오류를 남기고 그대로 기다린다. */
            void start();
            /** @brief 잡의 결과를 꺼냅니다. 결과를 잃었으면 오류를 남기고 돌던 원본을 버립니다. */
            AsyncLoadState poll( EditorAssetImportResult& outResult );
            /** @brief 끝난 잡의 원본 목록(결과와 같은 차례)을 넘기고 도는 잡이 없는 상태로 돌립니다. */
            vector<EditorAssetImportItem> takeRunning();
            /** @brief 돌거나 기다리는 원본의 경로를 @p outListPath 뒤에 붙입니다(돌던 것 먼저). */
            void appendPaths( vector<string>& outListPath ) const;
            /** @brief 도는 잡을 취소하고 끝날 때까지 기다린 뒤 결과를 버리고 비웁니다(종료 — 내려간 모듈의 코드를 도는 워커를 남기지 않는다). */
            void shutdown();

        private:
            unique_ptr<EditorAssetImportJob> _pJob;
            vector<EditorAssetImportItem>    _listQueued;    ///< 아직 잡에 싣지 않은 원본(올라온 차례, 겹칠 수 있다). `start` 가 정렬하고 접는다
            vector<EditorAssetImportItem>    _listRunning;   ///< 지금 도는 잡의 원본(경로 차례, 겹침 없음). 잡 결과와 같은 차례다
            uint64                           _finishedCount; ///< 끝난 원본 임포트의 누적 수
            uint8                            _bInFlight : 1; ///< 잡을 시작했고 결과를 아직 안 가져왔다
        };

        /**
         * @class ChangedPaths
         * @brief 감시가 알린 변경의 번호와, 마지막으로 꺼낸 뒤 바뀐 파일의 기억입니다. 에디터 스레드에서만 부릅니다.
         * @details 번호는 모든 변경에 오르고(`recordEvent`), 파일은 한도(`kMaxTrackedChangedPaths`)까지만 하나씩 안다(`add`).
         */
        class ChangedPaths
        {
        public:
            ChangedPaths();

            uint64 getSerial() const { return _serial; }
            /** @brief 변경 하나를 셉니다(폴더 · 울타리 표지도 센다). */
            void recordEvent() { ++_serial; }
            /** @brief 바뀐 파일 하나를 기억합니다. 겹치지 않는 파일이 한도를 넘으면 그 뒤로는 개별 파일을 모르는 것으로 친다. */
            void add( const string& assetID );
            /** @brief 기억을 겹침 없이 경로 차례로 꺼내 비웁니다. 개별 파일을 모르면 false 이고 @p outListPath 는 비어 있다. */
            [[nodiscard]] bool take( vector<string>& outListPath );
            /** @brief 기억을 비웁니다. 번호는 그대로다. */
            void discard();

        private:
            vector<string> _listPath; ///< 바뀐 파일의 에셋 id(소문자, 겹칠 수 있다 — 꺼낼 때 접는다). 묶음 하나가 수천 개다
            uint64         _serial;
            uint8          _bUnknown : 1; ///< 개별 파일을 모르는 변경이 있었다(한도 초과)
        };

        /**
         * @class IdentityReader
         * @brief 바뀐 파일의 정체성(`.meta`)을 워커에서 읽어 런타임 GUID 색인(`AssetIndex`)에 넣습니다. 에디터 스레드에서만 부릅니다.
         * @details 규칙을 못 읽은 실행은 줄 세우지 않는다 — 색인은 기동 때 것 그대로다.
         */
        class IdentityReader
        {
        public:
            IdentityReader();

            /** @brief 정체성 규칙을 읽습니다. 못 읽으면 이유는 읽기가 남기고, 앞서 읽은 규칙을 그대로 둔다. */
            void loadRules();
            /** @brief 정체성 파일 @p assetID(원본 곁 `.meta` 면 원본)를 워커 읽기에 줄 세웁니다. */
            void queue( const string& assetID );
            /**
             * @brief 끝난 읽기의 결과를 런타임 GUID 색인에 넣고, 줄 선 읽기가 있으면 잡 하나로 시작합니다.
             * @param bFlush 종료 길이면 true — 도는 잡을 기다리고 줄 선 읽기는 이 스레드에서 읽는다(다음 인스턴스가 이어받지 않는다).
             */
            void poll( bool bFlush );

        private:
            shared_ptr<const AssetIdentityRules>                                             _pRules;       ///< 정체성 규칙(`Config/Dev/AssetIdentity.json`) — 워커 읽기와 함께 든다. 못 읽으면 비었다
            unique_ptr<EditorBackgroundJob<AssetIdentityReadInput, vector<AssetIndexEntry>>> _pJob;         ///< 바뀐 파일의 정체성 읽기(워커)
            vector<string>                                                                   _listQueuedID; ///< 잡에 아직 싣지 않은 정체성 파일(에셋 id, 겹칠 수 있다 — `poll` 이 접는다)
        };

        /**
         * @class OverwriteQuestions
         * @brief 답을 기다리는 덮어쓰기 질문의 목록입니다. 목록이 바뀌면 세대도 함께 오른다. 에디터 스레드에서만 부릅니다.
         */
        class OverwriteQuestions
        {
        public:
            OverwriteQuestions();

            const vector<OverwriteQuestion>& getList() const { return _listQuestion; }
            uint64                           getGeneration() const { return _generation; }
            /** @brief 원본 @p relativePath 의 질문이 이미 있으면 true 입니다. */
            [[nodiscard]] bool contains( const string& relativePath ) const;
            /** @brief 멈춘 원본 @p item 의 질문을 더합니다. @p listTarget 은 덮게 될 파일이다. */
            void add( const EditorAssetImportItem& item, const vector<AbsolutePath>& listTarget );
            /** @brief 질문 전부를 꺼내고 목록을 비웁니다. */
            [[nodiscard]] vector<OverwriteQuestion> takeAll();

        private:
            vector<OverwriteQuestion> _listQuestion;
            uint64                    _generation; ///< `_listQuestion` 이 바뀔 때마다 늘어난다
        };

        /**
         * @class ContentWatchFence
         * @brief 감시 울타리의 상태입니다 — 사본을 새로 만들었으면 표지 파일을 쓰고, 그 사건과 사본이 일으킨 임포트를 시한까지 기다립니다(`pollContentWatchFence`).
         */
        class ContentWatchFence
        {
        public:
            ContentWatchFence();

            /** @brief 표지 파일의 사건이 왔습니다. */
            void markSeen() { _bSeen = SW_TRUE; }
            /** @brief 울타리를 한 번 돌립니다. @p bImportBusy 는 원본 임포트가 돌거나 기다리는지다. 아직 기다리는 중이면 true 입니다. */
            [[nodiscard]] bool poll( bool bImportBusy );

        private:
            optional<MonotonicNanoseconds> _importDeadline; ///< 임포트를 기다리다 포기하는 단조 시계 시각(기다리지 않으면 비었다)
            MonotonicNanoseconds           _lastPollTime;   ///< 표지를 기다리며 마지막으로 돌린 단조 시계 시각
            Duration                       _markerWait;     ///< 표지 사건을 기다린 시간(한 번에 `kFenceMaxPollStep` 까지만 센다)
            uint64                         _prepareCount;   ///< 울타리를 마친(또는 포기한) 때의 `AutomationScratchWorkspace::getPrepareCount`
            uint64                         _armedCount;     ///< 지금 세운 울타리가 본 `AutomationScratchWorkspace::getPrepareCount`
            uint8                          _bWaiting : 1;   ///< 표지 사건을 기다리는 중이다
            uint8                          _bSeen    : 1;   ///< 표지 파일의 사건이 왔다
        };

        /**
         * @class GraphRefresh
         * @brief 머티리얼 그래프 생성물을 다시 맞춥니다. 콘텐츠 트리 훑기는 워커, 컴파일 · 쓰기는 에디터 스레드(`poll`)입니다 — 노드 등록표를 게임 스레드가 씁니다.
         * @details 한 프레임에 여러 요청이 와도 훑기는 하나다. 훑는 중에 온 요청은 결과를 반영한 뒤 한 번 더 훑는다.
         */
        class GraphRefresh
        {
        public:
            GraphRefresh();

            void request( string_view relativePath );
            bool isPending() const { return _bRequested || _bScanning; }
            /** @brief 마지막 요청의 바뀐 파일입니다(종료 때 다음 인스턴스에 맡긴다). */
            const string& getChangedPath() const { return _changedPath; }
            /** @brief 끝난 훑기의 그래프를 맞추고, 남은 요청이 있으면 훑기를 겁니다. */
            void poll();

        private:
            unique_ptr<EditorBackgroundJob<AbsolutePath, MaterialGraphSourceList>> _pJob;
            string                                                                 _changedPath;
            uint8                                                                  _bRequested : 1; ///< 아직 훑기에 싣지 않은 요청이 있다
            uint8                                                                  _bScanning  : 1; ///< 건 훑기의 결과를 아직 안 가져왔다
        };

        /** @brief 바뀐 파일을 반영합니다(`applyChangedFile`). 에디터가 저장하며 이미 반영한 그 내용이면(`applySavedAsset` 의 내용 해시) 건너뛴다. */
        void handleChangedFile( const string& relativePath );
        /** @brief 바뀐 파일의 캐시를 다시 읽고(`reloadChangedAsset`) 그것을 펼쳐 넣은 로드된 에셋을 연쇄로 다시 읽습니다(`reloadDependents`). */
        void applyChangedFile( const string& relativePath );
        /**
         * @brief @p relativePath 를 (펼쳐 넣는 종류면) 역색인에서 먼저 다시 읽고, 그것을 (사슬로) 펼쳐 넣는 에셋 가운데 캐시에 로드된 것을 의존 순서로 다시 읽고 씬에 알립니다.
         * @details 바뀐 에셋 자신이 아무 캐시에도 없어도 돈다 — 부모 머티리얼을 아무도 직접 쓰지 않아도 그것을 펼친 자식은 로드돼 있다. 순환은 계획이 오류로 멈춘다.
         *          역색인의 첫 스캔이 끝나기 전이면 `_listPendingCascade` 에 미루고 `update` 가 스캔 뒤에 돌린다 — 버리면 자식이 부모가 다시 바뀔 때까지 옛 내용으로 남는다.
         */
        void reloadDependents( const string& relativePath );
        /**
         * @brief 파일 내용이 `applySavedAsset` 이 기억한 내용 해시 그대로이면 true 입니다. 달라졌을 때 기억을 지우는 것은 부르는 쪽(`handleChangedFile`)입니다.
         * @details 도장(크기 · 쓰기 시각)으로 비교하면 저장 바로 뒤 같은 틱에 같은 크기로 바깥에서 다시 쓴 파일을 "이미 반영" 으로 건너뛰었다. 내용으로 본다(`ContentHash::computeFile`).
         */
        [[nodiscard]] bool isAlreadyApplied( const string& relativePath ) const;
        /** @brief 표의 칸이 "로드할 때 참조를 펼쳐 넣는다" 인 종류면 true 입니다(`AssetInlinesReferencesFunction`). */
        [[nodiscard]] static bool shouldInlineReferences( string_view assetID );
        /** @brief @p route 의 캐시(빈 이름이면 리로드 함수를 가진 아무 캐시)가 그 에셋을 지금 들고 있으면 true 입니다. */
        [[nodiscard]] static bool isHeldInCaches( const AssetReloadRoute& route, const AssetID& assetID );
        /** @brief @p route 가 가리키는 엔진 캐시를 다시 읽고 활성 씬의 사용자에게 알립니다. 임포터는 부르지 않는다. 에디터 스레드에서만 부릅니다. */
        [[nodiscard]] static ReloadResult reloadCaches( const AssetReloadRoute& route, const AssetID& assetID );

        /** @brief 끝난 잡의 결과를 가져오고 다음 잡을 시작하며, 더 할 일이 없으면 미룬 파일을 처리합니다. */
        void pollImportJob();
        /** @brief 끝난 잡의 결과를 정리합니다. 취소로 건너뛴 원본은 다시 기다리게 한다. */
        void finishImport( EditorAssetImportResult& result );
        /** @brief 미룬 파일을 처리합니다(임포트가 모두 끝났을 때). */
        void flushDeferredFiles();
        /**
         * @brief 파일 감시를 시작하고 `Content/`(임포트 원본도 그 아래다) · 작업 도메인 워치를 등록합니다.
         * @return 감시자를 만들었으면 true 입니다. 콘텐츠 루트가 없으면(팩만 있는 실행) false 입니다.
         */
        [[nodiscard]] bool initialize();
        /**
         * @brief 바뀐 에셋 하나를 다시 읽습니다. 에디터 스레드 임포터(있으면), 엔진 캐시의 `reload`, 활성 씬의 `notifyAssetUsers` 순서로 처리합니다. 게임 스레드에서 틱 밖에서 호출합니다.
         * @details 워커 임포터를 가진 원본(`AssetReloadRoute::_pfnImportBatch`: 모델 · 텍스처 · 높이장 원본)은 여기서 임포트하지 않습니다 — 긴 일은 에디터 스레드에서 동기로 돌지 않는다.
         *          그런 원본은 감시 이벤트가 임포트 잡(`EditorAssetImportJob`)으로 보내고, 임포트가 쓴 결과 파일의 사건이 이 함수로 와서 캐시 리로드 · 씬 알림을 한다.
         * @return 처리했으면 `Reloaded`, 핫 리로드 대상이 아니거나 아무 캐시도 들지 않은 파일이면(워커 임포터의 원본 포함) `NotTracked`,
         *         경로표가 가리키는 캐시가 등록되지 않았으면(오류를 남겼다) `Failed` 입니다.
         */
        [[nodiscard]] static ReloadResult reloadChangedAsset( const AssetID& assetID );
        /**
         * @brief `Content/` 아래의 변경 묶음마다 변경 번호를 올리고 바뀐 파일을 기억하며, 정체성 읽기를 워커에 줄 세웁니다(`getContentChangeSerial` · `takeChangedPaths`). 감시 대리자가 부른다.
         * @details 울타리 표지 파일(`pollContentWatchFence`)은 번호만 올리고 바뀐 파일로 세지 않는다. 이 함수는 파일을 열지 않는다 — 정체성 · 참조는 워커가 읽고 `update` 가 결과를 넣는다.
         *          정체성: 소스 실행의 런타임 GUID 색인(`AssetIndex`)은 기동 때 한 번 훑은 것이다. 바깥 편집기 · git 이 만들거나 옮긴 에셋을 다음 기동 전에도 GUID 참조가 풀게 한다.
         *          지운 파일의 줄은 남는다 — 그 GUID 의 참조는 없는 파일을 읽어 로드 오류다.
         */
        FUNCTION( TestCallable )
        void onAssetTreeChanged( const vector<FileChangeEvent>& listEvent );
        /**
         * @brief 바뀐 파일 묶음을 처리합니다. 수정 이벤트만 다룹니다. 감시 대리자가 부른다. 에디터 스레드에서만 부릅니다.
         * @details 워커 임포터의 원본이면 임포트 잡에 올리고, 그 밖의 파일은 `handleChangedFile` 로 보냅니다(로드된 에셋만 다시 읽는다).
         *          임포트가 도는 동안은 그 밖의 파일의 처리를 미룬다(`_listDeferredFile`,임포트가 모두 끝난 `update` 에서 처리) — 임포트 결과는 여러 파일이고(`.mesh` · 옆 폴더 · DDS)
         *          쓰는 도중의 파일을 읽으면 안 된다. DDS 는 원자적이지 않게 쓰이고, 모델은 옆 폴더를 지우고 다시 쓴다. 동기 임포트에서는 임포트가 끝난 뒤에야 사건이 와서 생기지 않던 일이다.
         */
        void onAssetFileChanged( const vector<FileChangeEvent>& listEvent );
        /** @brief 트리 표기 @p relativePath 의 바뀐 파일을 처리합니다(`onAssetFileChanged` · 앞선 인스턴스가 맡긴 파일의 공통 입구). */
        void routeChangedFile( string relativePath );
        /** @brief 워치를 해제하고 감시 스레드를 멈춥니다. 끝나지 않은 임포트 · 미룬 파일 · 미룬 연쇄 · 답을 기다리는 덮어쓰기 질문의 원본은 다음 인스턴스에 맡긴다(`storePendingPaths`). */
        FUNCTION( TestCallable )
        void shutdown();
        /**
         * @brief 아직 반영하지 못한 바뀐 파일(@p listPath)을 호스트의 맡김 칸에 맡깁니다. 빈 목록이면 맡기지 않습니다.
         * @details 감시 사건은 한 번만 온다 — 에디터 모듈 리로드 · 백엔드 교체가 줄에 선 원본 임포트를 버리면, 그 원본이 다시 바뀔 때까지 낡은 결과로 돈다.
         */
        FUNCTION( TestCallable )
        static void storePendingPaths( IModuleStateTable& store, const vector<string>& listPath );
        /** @brief 앞선 인스턴스가 맡긴 바뀐 파일을 꺼냅니다(한 번). 맡긴 것이 없거나 읽을 수 없으면 빈 목록입니다. */
        FUNCTION( TestCallable )
        static void takePendingPaths( IModuleStateTable& store, vector<string>& outListPath );
        /**
         * @brief 원본 하나의 임포트를 잡에 올립니다. 에디터 스레드에서만 부릅니다(감시 이벤트가 부르며, 테스트가 직접 넣는다).
         * @details 같은 원본이 이미 기다리면 합친다. 같은 원본을 지금 임포트하는 중이면 잡을 취소해(다음 원본 전에 멈춘다) 앞 잡의 남은 일을 버리고, 이 원본을 다시 올린다.
         *          한 번에 잡 하나만 돌고 다음 잡은 `update` 가 시작한다.
         * @param pfnImport 워커에서 부를 임포터입니다(`AssetReloadRoute::_pfnImportBatch`). nullptr 이면 원본이 아닌 바뀐 입력이고, 잡은 그 파일을 입력으로 적은 원본만 찾아 돌려준다.
         */
        FUNCTION( TestCallable )
        void requestSourceImport( string_view relativePath, AssetSourceBatchImporterFunction pfnImport );
        /**
         * @brief 다음 인스턴스에 맡길 원본 목록 @p inoutListPath 에 답을 기다리는 덮어쓰기 질문의 원본을 더합니다(겹치면 하나).
         * @details 질문은 이 인스턴스의 값이라 모듈 리로드와 함께 사라진다. 원본을 맡기면 다음 인스턴스가 다시 임포트하고, 임포트가 다시 거절해 다시 묻는다.
         */
        FUNCTION( TestCallable )
        static void appendQuestionPaths( const vector<OverwriteQuestion>& listQuestion, vector<string>& inoutListPath );

    private:
        unique_ptr<AssetReferenceTracker> _pReferenceTracker;     ///< 에디터 전역의 참조 역색인(연쇄 리로드 · 콘텐츠 브라우저)
        unordered_map<string, uint64>     _mapAppliedContentHash; ///< `applySavedAsset` 이 반영한 파일(루트 기준 경로, 소문자)의 내용 해시
        mutable string                    _keyScratch;            ///< 바뀐 파일 사건마다 위 표의 조회 키를 접는 자리(용량을 다시 쓴다)
        uint64                            _cascadeReloadCount;    ///< 연쇄로 다시 읽은 에셋의 누적 수
        ImportQueue                       _importQueue;           ///< 바뀐 원본의 임포트
        vector<string>                    _listDeferredFile;      ///< 임포트가 도는 동안 미룬 바뀐 파일(겹칠 수 있다 — `flushDeferredFiles` 가 접는다)
        vector<string>                    _listPendingCascade;    ///< 역색인의 첫 스캔을 기다리는 바뀐 파일(`reloadDependents`. 겹칠 수 있다 — `update` 가 접는다)
        OverwriteQuestions                _overwriteQuestions;    ///< 답을 기다리는 덮어쓰기 질문(`answerOverwrite`)
        ChangedPaths                      _changedPaths;          ///< 변경 번호와 바뀐 파일(`takeChangedPaths`)
        IdentityReader                    _identityReader;        ///< 바뀐 파일의 정체성 읽기
        GraphRefresh                      _graphRefresh;          ///< 머티리얼 그래프 생성물 갱신(`requestMaterialGraphRefresh`)
        ContentWatchFence                 _contentWatchFence;     ///< 시나리오 사본의 감시 울타리
        Subscription                      _assetWatch;            ///< 에셋 종류 감시 구독
        Subscription                      _contentWatch;          ///< 확장자와 무관한 감시 구독이다. 변경 번호와 바뀐 파일을 모은다
        Subscription                      _scratchAssetWatch;     ///< 작업 도메인의 에셋 종류 감시 구독(`_assetWatch` 와 같은 처리)
        Subscription                      _scratchContentWatch;   ///< 작업 도메인의 확장자와 무관한 감시 구독(`_contentWatch` 와 같은 처리)
    };
} // namespace sw::editor
