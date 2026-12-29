/**
 * @file MemorySnapshotSources.h
 * @brief 메모리 스냅숏(`MemorySnapshot`)을 원천에서 모읍니다 — 태그 · 할당 사이트(`MemoryProfiler`), 에셋(`AssetCacheBase::collectMemoryEntries`),
 *        GPU 자원(`RHIMemoryTracker::collectResources`), 오브젝트 · 컴포넌트 형식(씬의 오브젝트 저장소), 캐시 계수(`CacheStats`).
 * @details 원천은 값 묶음(`MemorySnapshotSources`)으로 받는다 — 테스트는 가짜 캐시 · 추적기를 넣고, 엔진은 `collectEngineSources` 이 서비스에서 채운다.
 *          수집은 게임 스레드에서 부르고, 원천마다 자기 잠금을 복사하는 동안만 잡는다(추적기 · 캐시 표). 해제는 백엔드가 펜스 뒤 콜백에서 추적기에서 내리므로
 *          GPU 자원 목록은 렌더 스레드를 따로 세우지 않아도 "GPU 가 놓은 뒤" 의 목록이다. 기호 풀기(할당 사이트)는 상위 N 줄만 한다(설정).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Diagnostics/CacheStats.h"
#include "Core/Registry/NamedEntryRegistry.h"

#include "Dev/Tools/Profiling/Memory/MemorySnapshot.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AssetCacheBase;
    class GameObjectManager;
    class MemoryProfiler;
    struct MemorySheet;
    struct MemorySnapshotPolicy;
    class RHIMemoryTracker;

    /**
     * @struct MemorySnapshotSources
     * @brief 스냅숏 하나를 모을 원천과, 그 원천에서 스냅숏을 짓는 함수들입니다. 없는 원천(nullptr · 빈 목록)의 시트는 빈다. 포인터는 `collect` 가 도는 동안만 쓴다.
     * @details 시트마다 함수 하나다(시트를 더하면 함수 하나가 는다).
     */
    REFLECT( DevReflect )
    struct SW_DEV_TOOLS_API MemorySnapshotSources
    {
        REFLECT_BODY( DevReflect );
        /**
         * @struct CacheRow
         * @brief 캐시 한 줄 — 캐시 계수(`CacheStats`)와 에셋 캐시 목록을 합친 것입니다. 측정 창 로그와 캐시 시트가 같은 줄을 쓴다.
         * @details 항목 수를 계수에 알리지 않은 캐시는 같은 이름의 에셋 캐시에게 묻는다. 계수 칸이 없는 에셋 캐시(조회가 없는 어댑터 — 오디오 · 현지화)도 줄을 낸다(`_bCounted` 거짓).
         */
        struct CacheRow
        {
            string _name{};
            uint64 _hitCount{ 0 };
            uint64 _missCount{ 0 };
            uint64 _clearCount{ 0 };
            int64  _itemCount{ 0 };
            bool   _bItemCountKnown{ false };
            bool   _bCounted{ false };
            string _uncountedReason{}; ///< `_bCounted` 가 아닐 때 캐시가 선언한 사유(`AssetCacheBase::Tracking::uncounted`). 칸이 없는데 선언도 없으면 비어 있다(오류)
        };

        const MemoryProfiler*            _pProfiler{ nullptr };     ///< 태그 · 할당 사이트
        uint32                           _allocationSiteLimit{ 0 }; ///< 할당 사이트 줄 상한(`Config/Dev/DevConfig.json:_memorySnapshot`)
        vector<const AssetCacheBase*>    _listAssetCache{};         ///< 에셋 캐시
        const RHIMemoryTracker*          _pGPUTracker{ nullptr };   ///< GPU 자원
        string                           _gpuBackendName{};         ///< GPU 백엔드 이름(요약 글)
        vector<const GameObjectManager*> _listObjectManager{};      ///< 형식별 수 — 올라온 씬마다 하나
        vector<CacheStatsSnapshot>       _listCacheStats{};         ///< 캐시 계수(측정 창은 `CacheStats::markWindowStart` 의 것)

        /**
         * @brief 이 프로세스의 엔진 서비스에서 원천을 채웁니다(게임 스레드). 편집 씬 · PIE 씬 · 미리보기 씬이 모두 든다(`SceneSubsystem::collectAllScenes`).
         * @details 엔진 서비스가 없으면(헤드리스 도구) 프로파일러 · 캐시 계수만 있는 원천이다. 반환한 포인터는 다음 프레임까지만 유효하다 — 같은 프레임에 `collect` 한다.
         */
        static MemorySnapshotSources collectEngineSources( uint32 allocationSiteLimit );
        /** @brief 이 프로세스의 스냅숏을 지금 시각 머리 글(`MemorySnapshot::makeTimeLabel`) · 출처 "local" 로 찍습니다(게임 스레드). 개발 명령 · 실행 인자 · 에디터 창이 같은 길이다. */
        static MemorySnapshot captureLocal( const MemorySnapshotPolicy& policy );

        /** @brief 캐시마다 한 줄(`CacheRow`)을 이름 순으로 돌려줍니다. */
        [[nodiscard]] vector<CacheRow> collectCacheRows() const;

    private:
        void collectTags( MemorySheet& outSheet ) const;
        void collectAllocationSites( MemorySheet& outSheet ) const;
        void collectAssets( MemorySheet& outSheet ) const;
        /** @brief GPU 자원 줄을 채우고 바이트 합을 돌려줍니다(크기 모름은 0 으로 센다). */
        uint64 collectGPUResources( MemorySheet& outSheet ) const;
        void   collectTypes( MemorySheet& outSheet ) const;
        void   collectCaches( MemorySheet& outSheet ) const;
        /** @brief 이 원천에서 스냅숏을 짓습니다. @p label · @p source 는 머리 글입니다. */
        FUNCTION( TestCallable )
        MemorySnapshot collect( string_view label, string_view source ) const;
    };

    /** @brief 원천 하나를 채우는 함수입니다(게임 스레드, `MemorySnapshotSources::collectEngineSources` 끝에서 등록 순서로). */
    using MemorySnapshotSourceFillFunction = void ( * )( MemorySnapshotSources& inoutSources );

    /**
     * @struct MemorySnapshotSourceRegistration
     * @brief 구성마다 있고 없는 원천 하나의 등록입니다(`SW_MEMORY_SNAPSHOT_SOURCE`) — 클라이언트의 GPU 자원처럼 전용 서버가 짓지 않는 원천을 그 구성의 파일이 스스로 등록한다.
     * @details 공용 수집은 등록된 원천만 돈다 — 서버 구성이 렌더 이음매를 알 일이 없다(언리얼 memreport 가 모듈마다 등록된 명령을 도는 것과 같은 자리).
     */
    struct SW_DEV_TOOLS_API MemorySnapshotSourceRegistration
    {
        static constexpr const utf8* kEntryType = "Memory snapshot source";

        const utf8*                      _pName;     ///< 원천 이름(중복 검사 · 로그)
        MemorySnapshotSourceFillFunction _pFunction; ///< 채우는 함수

        const utf8* getEntryName() const { return _pName; }
        bool        isEntryValid() const { return _pFunction != nullptr; }
        /** @brief 등록 목록입니다(등록 순서). DevTools 이미지의 함수 정적이다. 올리기 · 내리기는 `NamedEntryRegistry` 다. */
        static RegistrationList<const MemorySnapshotSourceRegistration>& getEntries();
        /** @brief 등록된 원천을 등록 순서로 모두 채웁니다. */
        static void fillAll( MemorySnapshotSources& inoutSources );
    };

    /** @brief `SW_MEMORY_SNAPSHOT_SOURCE` 가 두는 정적 등록자입니다. */
    SW_DEFINE_NAMED_ENTRY_AUTO_REGISTER( MemorySnapshotSourceAutoRegister, MemorySnapshotSourceRegistration );
} // namespace sw

/** @brief 메모리 스냅숏 원천을 등록합니다(.cpp 의 파일 범위, `namespace sw` 안). @p id 는 정적 이름을 만드는 식별자입니다. */
#define SW_MEMORY_SNAPSHOT_SOURCE( id, pName, pFunction ) SW_STATIC_REGISTRATION( memorySnapshotSource, ::sw::MemorySnapshotSourceRegistration, ::sw::MemorySnapshotSourceAutoRegister, id, pName, pFunction )
