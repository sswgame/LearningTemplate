/**
 * @file AssetManager.h
 * @brief 팩 에셋(Material, Texture, Prefab, Mesh)을 한곳에서 관리하는 파사드입니다. 기동 단계의 엔진 서브시스템입니다(`SW_ENGINE_SUBSYSTEM`).
 * @note
 *   포함(내부 클래스 셋, 접근자로 내준다):
 *   - CacheRegistry: 에셋 캐시 등록 표와 캐시를 훑는 일(거두기 · 다시 읽기 · 비우기)
 *   - ContentMount: PackManager 마운트와 런타임 GUID 색인을 거는 일(`AssetIndex` — 마운트한 팩의 `assetindex.xml` · 소스 트리의 저작 색인)
 *   - LoadJobGroup: 워커 로드 태스크 묶음과 그 대기
 *   기능 캐시(Material, Texture, Prefab, Mesh, Skeleton, Fracture 등)는 각 기능 폴더가 등록합니다(`SW_BUILT_IN_ASSET_CACHE`, `Cache/BuiltInAssetCacheRegistration.h`).
 *   레지스트리는 생성자에서 등록 테이블을 훑어 캐시를 모두 만들어 소유합니다(정책 템플릿 캐시 `AssetCache<정책>` 도 같다). 타입으로 찾을 때는 `getAssetCache<T>()` 를 씁니다.
 *   제외(수명이 다름):
 *   - AssetPaths: Content/ 경로 해석만 합니다(소유권 없음)
 *   - ShaderCacheSubsystem: 셰이더 컴파일 결과 캐시(RHI)
 *   - ConfigSubsystem: Config/ 호스트 JSON(Content/ 아님)
 *   - StringTable, SceneSubsystem
 *   - 파일 감시와 에셋 핫 리로드: 개발 기능이라 에디터가 소유합니다(Editor/Base/Workspace).
 *     배포본에는 에디터가 없으므로 감시 스레드도 없습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"
#include "Core/Task/TaskHandle.h"

#include "Engine/Data/Asset/Cache/AssetCacheBase.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/ContentSource.h"
#include "Engine/Data/Content/Pack/PackChunkLoader.h"

namespace sw
{
    class IContentFileSource;
    class PackManager;

    /**
     * @class AssetManager
     * @brief 에셋 식별자 색인, 인스턴스 캐시와 VFS 팩 매니저를 한 객체로 소유합니다.
     * @details 상태는 내부 클래스 셋이 나눠 들고 접근자로 내준다. 매니저에는 셋을 잇는 일(기동 · 종료 순서, 씬 청크 준비)과 타입으로 캐시를 고르는 틀만 있다 — 하나에 넘기기만 하는 함수는 두지 않는다.
     */
    class SW_API AssetManager final : public Subsystem
    {
    public:
        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( "Asset", MemoryTag::Asset );
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 머티리얼 파라미터처럼 캐시에 든 에셋의 그리기 값이다

        /**
         * @class CacheRegistry
         * @brief 에셋 캐시 등록 표입니다. 캐시 하나는 줄 하나(`Entry`)이고, 내장 캐시는 그 줄이 소유합니다. 종류를 추가하는 곳입니다.
         * @details 순회는 늘 내장 캐시를 종류 이름 순으로, 이어 모듈 캐시를 등록한 순서로 돈다. 비우는 순서가 링크 순서에 매이지 않는다.
         */
        class SW_API CacheRegistry final
        {
        public:
            /** @brief 기능 폴더가 `SW_BUILT_IN_ASSET_CACHE` 로 올린 캐시를 모두 만들어 올립니다. */
            CacheRegistry();

            /**
             * @brief 경로 키 에셋 캐시를 레지스트리에 등록하고 그 구독을 돌려줍니다. 소유하지 않습니다. 구독이 사라지면 빠집니다.
             * @details 내장 캐시(기능 폴더가 `SW_BUILT_IN_ASSET_CACHE` 로 등록한 것)는 생성자가 등록한다. 모듈이 자기 에셋
             *          종류를 추가할 때 이 함수를 부른다. 그러면 종료, 진단, 재초기화가 자동으로 그 캐시까지 훑는다.
             *          모듈은 언로드되기 전에 구독을 놓는다 — 레지스트리는 포인터만 가지고 있어 모듈 DLL 이 내려가면 포인터도,
             *          가상 함수 테이블도 같이 사라진다(남기면 다음 종료나 비우기가 사라진 코드로 점프한다. 언로드 훑기가 마지막 그물이다).
             *          nullptr · 같은 종류 이름의 둘째 캐시(같은 포인터 포함)면 빈 구독입니다.
             * @param pCache  구독보다 오래 사는 캐시.
             * @param pReload 핫 리로드 함수(`AssetCacheRegistrationUtil::getReloadFunction<캐시 형식>()`). 다시 읽을 파일이 없으면 nullptr.
             */
            [[nodiscard]] Subscription registerAssetCache( AssetCacheBase* pCache, AssetCacheReloadFunction pReload );
            /** @brief 등록된 캐시 목록을 반환합니다. 소유하지 않습니다. */
            vector<AssetCacheBase*> getAllAssetCache() const;
            /** @brief @p pCache 를 등록할 때 넘긴 리로드 함수입니다. 없으면(배포 · 다시 읽을 파일이 없는 캐시 · 등록하지 않은 캐시) nullptr 입니다. */
            AssetCacheReloadFunction findReloadFunction( const AssetCacheBase* pCache ) const;
            /**
             * @brief 종류 이름으로 캐시를 찾습니다("Material", "Texture", "Prefab"). 없으면 nullptr 입니다.
             * @details 이름으로 도는 코드(진단, 도구)가 캐시 종류를 다시 나열하지 않게 하는 함수다.
             */
            AssetCacheBase* findAssetCache( string_view assetTypeName ) const;
            /** @brief `AssetManager::getAssetCache<T>()` 의 본체입니다. 종류 이름으로 내장 캐시를 찾습니다. 없으면 단언합니다(등록하지 않은 타입을 물은 경우). */
            AssetCacheBase& getBuiltInAssetCache( string_view assetTypeName ) const;
            /**
             * @brief 경로의 종류를 다루는 캐시에 로드를 걸고 그 에셋을 붙드는 토큰 · 로드를 받습니다(`AssetCacheBase::pinAsset`). 고정하는 캐시가 없는 종류면 빈 토큰입니다.
             * @details 프리로드 세트의 고정(`AssetPinSet`)이 쓴다. 토큰은 이 매니저보다 먼저 놓는다.
             */
            AssetPin pinAsset( string_view relativePath ) const;

            /**
             * @brief 로드 축 태그 · 덮어쓰기 층이 바뀌어 결과가 달라진 에셋(`AssetComposition::takePendingReload`)을 쥔 캐시마다 다시 읽습니다. 다시 읽은 수를 돌려줍니다.
             * @details 엔진 루프가 프레임마다 틱 밖(게임 스레드)에서 부른다 — 태그는 틱 중에도 바뀌고(데이터 레이어) 공유 캐시의 다시 읽기(표에서 떼어 냄)는 틱 밖에서만 한다. 배포 구성에도 있다.
             */
            uint32 reloadComposedDependents() const;
            /**
             * @brief 내용이 바뀐 에셋 @p listAssetID(팩을 붙이거나 뗐다 — 모드)를 쥔 캐시마다 다시 읽습니다. 다시 읽은 수를 돌려줍니다.
             * @details 쥔 캐시가 제자리 다시 읽기를 못 하면(`AssetCacheBase::reloadComposed` 가 false 인 GPU 수명 캐시) 그 id 를 @p outListStale 뒤에 덧붙인다.
             *          그 캐시는 옛 내용을 계속 내준다. 부르는 쪽이 오류로 멈출지 정한다(모드는 적용을 거절한다). 게임 스레드, 틱 밖에서 부른다(`reloadComposedDependents` 와 같다).
             */
            uint32 reloadChangedPaths( const vector<string>& listAssetID, vector<string>& outListStale ) const;
            /**
             * @brief 공유 캐시의 다시 읽기 정리가 남긴 옛 판을 놓습니다(사슬 정리의 프레임 경계 — `AssetLoadTable::collectRetired`). 놓은 수를 돌려줍니다.
             * @details 엔진 루프가 프레임마다 틱 밖(게임 스레드)에서 부른다. 다시 읽은 뒤 두 번째 경계에서 놓여, 날 포인터를 빌린 쪽이 그 사이의 틱에서 다시 짓는다.
             */
            size_t collectRetiredAssetVersions() const;
            /**
             * @brief 마지막 사용자가 놓은 지 @p graceFrames 부름이 지난 항목을 캐시마다 지웁니다(`AssetCacheBase::collectUnused`). 0 이면 놓인 것을 지금 모두 비웁니다. 지운 수를 돌려줍니다.
             * @details 게임 스레드, 틱 밖. 엔진 루프가 프레임마다 `AssetCacheBase::kUnusedGraceFrames` 로 부르고(언리얼 GC · 유니티 `UnloadUnusedAssets` 자리), 씬 전환 ·
             *          게임 인스턴스 끝 · 다시 읽기(`reloadChangedPaths` · 핫 리로드) · 도메인 마운트 해제는 0 으로 부른다. 0 은 지운 항목이 놓은 것(머티리얼의 텍스처)까지 지웁니다.
             */
            size_t collectUnusedAssets( uint32 graceFrames ) const;
            /** @brief 놓인 에셋을 비우고, 캐시마다 런타임에 바꾼 값을 파일 값으로 되돌립니다(`AssetCacheBase::resetGameInstanceValues`). 게임 인스턴스가 끝날 때 부른다. */
            void resetGameInstanceValues() const;
            /** @brief 디스크 도메인 떼기 알림(`AssetPaths::onDiskDomainUnmounted`)의 처리기입니다. 캐시마다 그 도메인 칸을 뗀다(`AssetCacheBase::evictDomain`). */
            void onDiskDomainUnmounted( string_view domain );
            /**
             * @brief 등록된 캐시를 모두 비웁니다.
             * @details 매니저의 종료가 이 함수를 쓴다. 종료 경로가 캐시 이름을 직접 나열하면 하나가 빠져 재초기화 뒤에도 이전 내용이 남는다.
             */
            void clearAssetCaches() const;
            /**
             * @brief 모듈이 등록해 두고 제거하지 않은 캐시를 이름으로 경고합니다. 종료 때 부릅니다.
             * @details 포인터는 이미 죽었을 수 있어 역참조하지 않는다. 등록할 때 복사해 둔
             *          이름만 쓴다. 조용히 지나가면 다음 실행에서 같은 일이 또 일어난다.
             */
            void warnAboutRemainingModuleCaches() const;

            /** @brief 공유 캐시 다시 읽기 판입니다(`AssetReloadWatch` 가 캐시를 찾기 전에 본다). */
            uint32 getReloadEpoch() const { return _reloadEpoch.load( std::memory_order_acquire ); }
            /** @brief 다시 읽기 판을 올립니다(`SharedAssetCacheLookup::advanceReloadEpoch` · 캐시 등록). */
            void advanceReloadEpoch() { _reloadEpoch.fetch_add( 1, std::memory_order_release ); }

        private:
            /** @struct Entry @brief 등록한 캐시 하나입니다. 종류 이름은 목록이 올릴 때 복사한다(`RegistrationList`). */
            struct Entry
            {
                AssetCacheBase*            _pCache;
                AssetCacheReloadFunction   _pReload; ///< 핫 리로드 함수. 배포 · 다시 읽을 파일이 없는 캐시는 nullptr
                unique_ptr<AssetCacheBase> _pOwned;  ///< 내장 캐시면 `_pCache` 의 소유다. 모듈이 등록한 캐시는 그 모듈이 소유하고 이 칸은 비었다
            };
            /** @brief 캐시마다 `AssetCacheBase::dropRetention` 을 부릅니다(쥔 항목이 낡았을 수 있는 다시 읽기 · 도메인 떼기). */
            void dropAssetRetention() const;

        private:
            /**
             * @brief 등록 줄 전부입니다. 줄은 목록이 소유하고, 구독이 풀리면 목록이 줄을 뺀다.
             * @details 종류 이름(`getAssetTypeName`)은 등록할 때 복사한다. 모듈이 자기 캐시를 제거하지 않고 사라지면 그 포인터의 가상 함수 테이블도
             *          같이 사라지므로, 진단에서 이름을 다시 물으면 그 진단이 죽는다. 사본이 있으면 무엇을 두고 갔는지 안전하게 말할 수 있다.
             *          같은 종류 이름의 둘째 캐시는 거절한다(이름으로 찾는 쪽이 어느 것을 받을지 정해지지 않는다).
             */
            RegistrationList<Entry> _listEntry;
            atomic<uint32>          _reloadEpoch; ///< 공유 캐시 다시 읽기 · 등록마다 오른다(`getReloadEpoch`)
        };

        /**
         * @class ContentMount
         * @brief 콘텐츠를 어디서 읽는지입니다. 팩 매니저와 청크 로더를 소유하고, 마운트한 것으로 GUID 색인을 짓습니다.
         */
        class SW_API ContentMount final
        {
        public:
            /** @brief 팩은 @p fileSource 로 연다(이것보다 오래 산다). */
            explicit ContentMount( const IContentFileSource& fileSource );
            ~ContentMount();

            ContentMount( const ContentMount& )            = delete;
            ContentMount& operator=( const ContentMount& ) = delete;

            /**
             * @brief 콘텐츠를 로드합니다. 검색 우선순위 적용, 시작 팩 마운트 순서로 진행합니다. 기동이 한 번 부릅니다.
             * @param listSearchPriority 검색 우선순위 토큰 목록. 비우면 지금 설정된 것을 그대로 씁니다.
             * @param source 콘텐츠 정책. 팩 매니저에 걸어 모든 읽기가 본다(`AssetIO::getContentSource`). 소스(`ContentSource::Source`: 개발 실행 · 쿠킹)면 팩을
             *               마운트하지 않고 느슨한 소스 파일만 읽습니다. 쿠킹의 입력은 소스이고 팩은 그 산출물이라, 팩을 올리면 지난 빌드의 결과(엔진 데이터,
             *               프리팹)를 다시 읽거나 소스와 어긋난 것을 읽습니다.
             * @return 팩을 하나라도 마운트했으면 true 입니다(느슨한 `Content/` 트리만 있으면 false).
             *
             * @details 호스트 게임 프리셋(`ConfigSubsystem` 가 `GameConfig` 를 읽은 뒤)에 불러야 한다. "game" 토큰은 `GameConfig._packRoot`
             *          로 풀리므로, 그 전에 부르면 게임 도메인이 통째로 빠진 채
             *          engine 과 common 팩만 로드된다. 우선순위 적용과 마운트를 한 호출로 묶어 사이가 벌어지지 않는다.
             */
            [[nodiscard]] bool mountContent( const vector<string>& listSearchPriority, ContentSource source );
            /** @brief 청크 로더를 놓고 마운트된 팩을 모두 언마운트합니다. 로드 태스크가 끝난 뒤에 부른다(태스크가 둘을 날 포인터로 쥔다). */
            void unmountAll();
            /**
             * @brief 지금 마운트한 콘텐츠의 GUID ↔ 에셋 id 색인을 지어 프로세스 표에 겁니다(`AssetIndex::install`). 참조(`AssetRef<T>` 의 `guid:`)가 이것으로 풀린다. 기동과, 런타임에 팩을 붙이거나 뗀 뒤(모드 · 패치) 부른다.
             * @details 쿠킹한 팩(`ContentSource::Cooked`)은 마운트한 도메인마다 `<도메인>/assetindex.xml` 을 낮은 우선순위부터 합친다(뒤 마운트 패치 · DLC 가 이긴다). 도메인 팩에 색인이 없거나
             *          틀렸거나 한 팩 안에서 겹치면 오류다. 쿠킹은 늘 색인을 담는다(`PackCooker`). 소스 트리는 저작 색인(`AssetIdentityScan::run`)이 층 하나다. 결함(겹친 GUID ·
             *          짝 잃은 `.meta`)은 경고로 남기고 결함 파일은 색인에 들지 않는다(그 GUID 참조는 읽을 때 오류다).
             *          소스 바닥 층(콘텐츠 전체 스캔)은 기동 때 지은 것을 다시 쓰고 패치 · 모드 팩 층만 새로 읽어 합친다 — 모드 적용 · 해제마다 콘텐츠 전체를 다시 훑지 않는다
             *          (언리얼 패치 팩 마운트가 기존 색인에 항목만 더하는 자리). 쿠킹 바닥 층은 패치 팩이 도메인 색인을 덮을 수 있어 매번 다시 읽는다.
             *          못 지으면(규칙 파일을 못 읽은 때 포함) 오류를 남기고 false 이며 있던 색인을 그대로 둔다 — 부르는 쪽이 붙인 팩을 되돌린다.
             */
            [[nodiscard]] bool rebuildAssetIndex();

            /** @brief VFS 에 팩을 마운트하는 팩 매니저를 반환합니다. */
            PackManager& getPackManager() { return *_pPackManager; }
            /** @brief 씬 청크를 받고 마운트하는 로더입니다. 팩을 올리지 않은 실행(소스 · 쿠킹)은 미룬 청크가 없어 nullptr 입니다. */
            PackChunkLoader* findPackChunkLoader() const { return _pPackChunks.get(); }

        private:
            /**
             * @brief 팩 폴더(`ProcessRoots::_packs`, 실행 파일 기준)의 팩을 모두 마운트합니다.
             * @return 하나라도 마운트했으면 true 입니다.
             */
            [[nodiscard]] bool mountStartupPacks();
            /** @brief 바닥 층(쿠킹 도메인마다 `assetindex.xml`, 소스면 저작 스캔 한 층)을 지어 @p outListLayer 에 담습니다. 못 지으면 오류를 남기고 false 입니다. */
            [[nodiscard]] bool tryMakeBaseIndexLayers( ContentSource source, const vector<string>& listDomain, vector<AssetIndexLayer>& outListLayer ) const;

        private:
            unique_ptr<PackManager>     _pPackManager;
            unique_ptr<PackChunkLoader> _pPackChunks;               ///< 기동 팩을 올린 뒤 만든다(`mountStartupPacks`) — 씬 청크를 받고 마운트한다
            vector<AssetIndexLayer>     _listBaseIndexLayer;        ///< 마지막으로 지은 바닥 층(`tryMakeBaseIndexLayers`) — 다시 짓기가 패치 층을 뒤에 쌓는다
            uint8                       _bSourceIndexBaseReady : 1; ///< 소스 바닥 층(콘텐츠 스캔)을 지었으면 1 — 다시 짓기가 스캔을 건너뛴다
        };

        /**
         * @class LoadJobGroup
         * @brief 워커에서 도는 에셋 로드 태스크를 한 그룹으로 묶어 내고 기다립니다.
         */
        class SW_API LoadJobGroup final
        {
        public:
            /** @brief 워커에서 도는 에셋 로드 태스크를 로드 단계에 넣습니다. 제출 전에 부른다(`AssetLoadOperation::startLoad`) — 프레임 경계의 대기가 놓치지 않는다. */
            void addLoadTask( const TaskHandle& task );
            /**
             * @brief @p job 을 워커에서 낮은 우선순위로 돌리는 에셋 일로 냅니다(로드 단계에 넣고 제출한다). 에셋 로드와 실행 중에 짓는 파생 에셋(외형이 합친 메시)이 쓴다.
             * @details 게임 모듈은 태스크 매니저를 보지 않는다(`HostOnly`) — 모듈의 백그라운드 일은 이 창구로 내서 결정적 실행의 프레임 경계 대기가 함께 센다(언리얼 DDC 빌드 태스크 자리).
             *          모듈을 내리기 전에는 엔진이 모든 태스크를 기다린다(`ModuleHotReloadManager::pollBeforeUnload`).
             *          결정적 실행(`DeterministicRunPolicy::shouldFinishAssetJobsEachFrame`)이면 워커로 내지 않고 부른 자리에서 끝낸다. 도착 프레임이 워커 속도에 달리지 않게 하려는 것이다.
             */
            void launchLoadJob( string_view name, const TaskDelegate& job );
            /** @brief 로드 단계의 태스크만 끝날 때까지 기다립니다(@p pOwner 는 오래 걸릴 때의 로그 이름). 로드 태스크를 낸 캐시가 지워지기 전에 부른다. */
            void waitLoadTasks( const utf8* pOwner ) const;
            /**
             * @brief 걸린 에셋 일(로드 태스크 · 스트리밍 큐 태스크 · 비동기 IO)이 한꺼번에 빌 때까지 기다립니다(게임 스레드, 프레임 경계, 결정적 실행만).
             * @details 셋은 서로를 낳는다(로드가 다른 로드를, IO 완료가 해제 태스크를) — 그래서 셋이 함께 빌 때까지 되풀이한다. 기한은 없다(오래 걸리면
             *          `TaskSubsystem::waitTaskGroup` 가 남은 태스크를 주기적으로 오류로 남긴다). 엔진 전체 대기(`waitAll`)는 무관한 백그라운드 일까지 기다려 쓰지 않는다.
             */
            void finishPendingAssetJobs() const;

        private:
            /** @brief 지금 그룹의 사본입니다. 기다리는 동안 잠금을 쥐지 않게 한다. */
            TaskGroupHandle copyTaskGroup() const;

        private:
            mutable mutex              _mutex;
            TaskGroupHandle _taskGroup SW_GUARDED_BY( _mutex ); ///< 처음 낼 때 만들고 다시 쓴다(`addLoadTask`)
        };

        /** @brief 빈 매니저로 만듭니다. initializeSubsystem() 전에 바인딩해도 됩니다. 팩은 @p fileSource 로 연다(이 매니저보다 오래 산다). */
        explicit AssetManager( const IContentFileSource& fileSource );
        explicit AssetManager( const IContentFileSource&& fileSource ) = delete; // 빌려 든다 — 임시 객체는 만든 줄에서 사라진다
        /** @brief 캐시를 해제합니다. */
        ~AssetManager() override;

        AssetManager( const AssetManager& )            = delete;
        AssetManager& operator=( const AssetManager& ) = delete;

        /**
         * @brief 기동 순서의 자리: 콘텐츠 루트를 잡고 활성 엔진 설정의 우선순위로 콘텐츠를 마운트합니다(개발 실행 · 쿠킹은 소스 트리, 배포 구성 · `-cooked-content` 는 팩, `ContentSource`).
         * @details 팩 루트는 GameConfig, 팩 스트림은 코덱이다. 경로 상태(`AssetPaths`)가 프로젝트 루트를 찾지 못했으면 실패다(찾는 일은 코어 범위의 `ContentRootSubsystem` 이 한다).
         */
        SubsystemInitResult initializeSubsystem() override;
        /** @brief 로드 태스크를 기다린 뒤 팩을 언마운트하고, 등록된 에셋 캐시를 비웁니다. 에셋을 드는 서브시스템이 모두 이 뒤에 서므로, 역순 해제에서 그들의 소멸자가 에셋을 놓은 뒤다. */
        void                    shutdownSubsystem() override;
        span<const utf8* const> getSubsystemDependencies() const override;
        /**
         * @brief 게임 인스턴스가 끝나면 놓인 에셋을 비우고, 캐시마다 런타임에 바꾼 값(머티리얼 파라미터 컬렉션)을 파일 값으로 되돌립니다(`CacheRegistry::resetGameInstanceValues`).
         * @details 캐시 객체는 다음 인스턴스도 그대로 받으므로 앞 인스턴스가 쓴 값이 새면 결과가 앞 실행에 매인다. 언리얼은 런타임 값을 월드마다 따로 든다(`UMaterialParameterCollectionInstance`).
         */
        void resetGameInstanceState( GameInstanceBoundary boundary ) override;
        /** @brief 되돌리기가 든 값을 모두 파일 값으로 맞춰 경계 뒤에 남는 것이 없습니다. */
        const utf8* findGameInstanceStateName() const override { return nullptr; }
        /** @brief 캐시마다 예산을 낮출 기회를 준 뒤(`AssetCacheBase::trimMemory`) 쓰는 쪽이 없는 에셋을 유예 없이 거둡니다. */
        void trimMemory( MemoryPressureLevel level ) override;

        /** @brief 에셋 캐시 등록 표입니다. */
        CacheRegistry& getCacheRegistry() { return _cacheRegistry; }
        /** @brief 에셋 캐시 등록 표입니다. */
        const CacheRegistry& getCacheRegistry() const { return _cacheRegistry; }
        /** @brief 마운트한 콘텐츠(팩 매니저 · GUID 색인)입니다. */
        ContentMount& getContentMount() { return _contentMount; }
        /** @brief 워커 로드 태스크 묶음입니다. */
        LoadJobGroup& getLoadJobGroup() { return _loadJobGroup; }

        /**
         * @brief 내장 캐시를 타입으로 받습니다(`getAssetCache<MaterialCache>()`). 타입은 `kAssetTypeName` 을 제공하고, 부르는 쪽이 그 헤더를 include 합니다.
         * @details 언리얼의 `GetSubsystem<T>()` 에 해당한다. 매니저가 기능 캐시 타입을 모르므로 타입을 아는 쪽이 고른다. 내장 캐시는
         *          매니저와 수명이 같아 항상 있다(없으면 단언한다).
         */
        template <typename TCache>
        TCache& getAssetCache()
        {
            return static_cast<TCache&>( _cacheRegistry.getBuiltInAssetCache( TCache::kAssetTypeName ) );
        }
        /**
         * @brief 없을 수 있는 매니저의 내장 캐시입니다. @p pManager 가 nullptr 이면(바인딩 전 · 종료 뒤) nullptr 입니다.
         * @details 매니저는 부르는 층의 찾기(`EngineScopeUtil` · `GameInstanceSubsystem` · `EditorSubsystem` 의 `findSubsystem`)로 받는다. 층마다 범위가 달라(테스트 범위 · 게임 범위) 찾기를 여기 두지 않는다.
         */
        template <typename TCache>
        static TCache* findAssetCache( AssetManager* pManager )
        {
            return pManager != nullptr ? &pManager->getAssetCache<TCache>() : nullptr;
        }

        /**
         * @brief 씬 @p sceneID 를 열기 전에 그 씬이 쓰는 미룬 청크(`PackChunkManifest`)를 준비합니다(게임 스레드 — 씬 열기가 `Ready` 가 될 때까지 프레임마다 묻는다).
         * @details 받은 팩의 마운트는 로드 태스크(`LoadJobGroup::launchLoadJob`)로 낸다. 팩을 올리지 않은 실행(소스 · 쿠킹)과 미룬 청크가 없는 씬은 늘 `Ready` 다.
         */
        [[nodiscard]] AsyncLoadState prepareSceneChunks( string_view sceneID );

    private:
        /** @brief 설정 다시 읽기 알림입니다. 엔진 설정이면 사본을 다시 뜹니다. */
        void onConfigReloaded( const hashed_string& configTypeName );

    private:
        // 놓는 순서(선언의 역순)가 뜻을 갖는다: 구독 → 팩 → 캐시 → 로드 태스크 묶음. 캐시 소멸자(`AudioClipCache`)가 로드 태스크를 기다리므로 묶음이 가장 오래 산다.
        LoadJobGroup  _loadJobGroup;
        CacheRegistry _cacheRegistry;
        ContentMount  _contentMount;
        Subscription  _configReloadedSubscription;      ///< 설정 다시 읽기 알림 구독(`publishLoadPolicy`)
        Subscription  _diskDomainUnmountedSubscription; ///< 디스크 도메인 떼기 알림 구독(`CacheRegistry::onDiskDomainUnmounted`)

        SW_SUBSYSTEM_SLOT( AssetManager, Required, GameVisible );
    };
} // namespace sw
