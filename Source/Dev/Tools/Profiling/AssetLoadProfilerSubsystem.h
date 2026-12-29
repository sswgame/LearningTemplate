/**
 * @file AssetLoadProfilerSubsystem.h
 * @brief 에셋 로딩 프로파일러 — 로더가 잰 로드(`ScopedAssetLoad`)를 모아 종류별 표와 가장 느린 로드를 냅니다.
 * @details 엔진 창구 `IAssetLoadListener` 에 걸린다. DevTools 에 있어 배포 구성에는 없다(배포 엔진의 칸은 비어 로더가 시계를 읽지 않는다).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Data/Asset/ScopedAssetLoad.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 에셋 종류 하나의 누적입니다. */
    struct AssetLoadTypeSummary
    {
        hashed_string                     _type{};
        EnumArray<AssetLoadPhase, uint64> _arrPhaseNanos{};
        uint64                            _maxTotalNanos{ 0 };
        uint64                            _bytes{ 0 };
        uint32                            _count{ 0 };
        uint32                            _asyncCount{ 0 };
        uint32                            _failedCount{ 0 };

        /** @brief 단계 시간의 합입니다(기록 하나의 `AssetLoadRecord::computeTotalNanoseconds` 와 같은 규칙 — 정렬 · 표가 쓴다). */
        [[nodiscard]] uint64 computeTotalNanoseconds() const
        {
            uint64 total = 0;
            for ( const uint64 nanos : _arrPhaseNanos )
            {
                total += nanos;
            }
            return total;
        }
    };

    /**
     * @class AssetLoadProfilerSubsystem
     * @brief 에셋 로드 기록부입니다. 엔진 서비스(`engine::EngineScopeUtil::findSubsystem<AssetLoadProfilerSubsystem>()`)로, 서비스 범위가 소유합니다(모듈 핫 리로드에 사라지지 않는다). 스레드 안전합니다.
     * @details 로더가 `ScopedAssetLoad` 를 열면 단계마다 시간이 측정되고, 닫힐 때 엔진 창구를 거쳐 여기 넘어온다. 여기서:
     *          - 종류별 누적(수 · 바이트 · 단계별 시간 · 가장 긴 로드 · 비동기 수 · 실패 수)
     *          - 가장 느린 로드 `kSlowestCount` 개(경로 · 단계별 시간)
     *          - 엔진 프레임 프로파일러가 있으면 `Asset.<종류>.<단계>` 구간 · `Asset.Bytes` 카운터에도 더한다(`frame breakdown` 표에 로딩이 보인다).
     *          `-gv_assetLoadProfile=0` 이면 아무것도 모으지 않는다. 보고는 `report`(`-gv_assetLoadReport=1` 이면 엔진 종료 때 `ProfilerLaunchSubsystem` 이 부른다).
     */
    REFLECT( DevReflect )
    class SW_DEV_TOOLS_API AssetLoadProfilerSubsystem final : public Subsystem
    {
    public:
        REFLECT_BODY( DevReflect );
        static constexpr uint32 kSlowestCount           = 16;
        static constexpr uint64 kSyncLoadLogNanoseconds = static_cast<uint64>( constant::time::kNanosecondsPerMillisecond ); ///< 씬 갱신 안의 동기 로드를 알리는 문턱
        SW_SUBSYSTEM_NAME( "AssetLoadProfilerSubsystem", MemoryTag::EngineMisc );

        SubsystemInitResult initializeSubsystem() override;

        AssetLoadProfilerSubsystem();

        /** @brief 사본을 지금 변수 값으로 다시 뜹니다. 게임 스레드 전용(Debug 단언) — 기동 때와 프레임마다 개발 도구가 부른다(`DevToolsHostSubsystem::onFrameBegin`). */
        void refreshEnabled();
        /** @brief 씬 갱신 안에서 일어난 동기 로드 수 · 시간 합입니다. */
        struct SyncLoadTotal
        {
            uint32 _count{ 0 };
            uint64 _nanoseconds{ 0 };
        };
        /** @brief 종류별 표와 가장 느린 로드를 로그로 남깁니다. 받은 것이 없으면 한 줄입니다. */
        void report( const utf8* pTitle ) const;
        /** @brief 엔진 창구(`IAssetLoadListener`)로 이 기록부를 봅니다. 등록이 이것을 그 칸에 건다. */
        IAssetLoadListener& getAssetLoadListener() { return _assetLoadListener; }

    private:
        /** @brief 로드 한 번을 더합니다. 꺼져 있으면 버립니다. */
        void submit( const AssetLoadRecord& record );
        /** @brief 종류별 누적을 총 시간이 긴 것부터 담습니다. */
        void collectSummaries( vector<AssetLoadTypeSummary>& outListSummary ) const;
        /** @brief 가장 느린 로드를 느린 것부터 담습니다. */
        void collectSlowest( vector<AssetLoadRecord>& outListRecord ) const;
        /** @brief 기록이 켜졌는지입니다(게임 스레드가 뜬 사본 — 어느 스레드에서든 부른다). */
        FUNCTION( TestCallable )
        bool isEnabled() const;
        /**
         * @brief 씬 갱신(컴포넌트 틱 · 프레임 시스템)이 도는 동안인지를 정합니다(게임 스레드 — `Engine::Frame::tickActiveScene`).
         * @details 그동안의 동기 로드는 그 프레임을 로드 시간만큼 멈춘다. 씬을 짓는 로드(로딩 화면 · 에디터 명령)는 이 밖이라 세지 않는다.
         */
        FUNCTION( TestCallable )
        void setSceneUpdateActive( bool bActive );
        /**
         * @brief 부른 스레드에서 끝난 동기 로드(`TaskExecutionThread::CallingThread`) 하나를 받습니다. 게임 스레드의 씬 갱신 안이면 세고, 경로마다 처음 한 번
         *        `kSyncLoadLogNanoseconds` 이상 걸린 것을 로그(`AssetLoad.SyncInSceneUpdate`)로 알립니다.
         * @details 언리얼이 게임 스레드의 동기 로드(`FlushAsyncLoading`)를 로그로 알리는 자리다(기억). 정보 로그인 까닭은 씬의 첫 프레임(BeginPlay)이 늘 얼마쯤 동기로 읽기 때문이다.
         */
        FUNCTION( TestCallable )
        void recordSyncLoad( const utf8* pType, string_view path, uint64 elapsedNanoseconds );
        FUNCTION( TestCallable )
        SyncLoadTotal getSceneUpdateSyncLoads() const;

    public:
        /** @brief 종류 하나의 누적과 프레임 프로파일러 구간 번호(단계마다)입니다. */
        struct TypeEntry
        {
            AssetLoadTypeSummary              _summary{};
            EnumArray<AssetLoadPhase, uint32> _arrProfilerSlot{};
        };

    private:
        /** @brief 엔진 창구 구현입니다. 다중 상속 대신 멤버로 건다(`VisualLoggerSubsystem` 과 같은 꼴). */
        class AssetLoadListener final : public IAssetLoadListener
        {
        public:
            explicit AssetLoadListener( AssetLoadProfilerSubsystem& owner )
                : _owner{ owner }
            {
            }

            bool isRecording() const override { return _owner.isEnabled(); }
            void submit( const AssetLoadRecord& record ) override { _owner.submit( record ); }
            void recordSyncLoad( const utf8* pType, string_view path, uint64 elapsedNanoseconds ) override { _owner.recordSyncLoad( pType, path, elapsedNanoseconds ); }
            void setSceneUpdateActive( bool bActive ) override { _owner.setSceneUpdateActive( bActive ); }

        private:
            AssetLoadProfilerSubsystem& _owner;
        };

    private:
        PROPERTY( NoSave )
        mutable mutex _mutex;
        PROPERTY( NoSave )
        vector<TypeEntry> _listType SW_GUARDED_BY( _mutex );
        PROPERTY( NoSave )
        vector<AssetLoadRecord> _listSlowest SW_GUARDED_BY( _mutex ); ///< 느린 것부터(최대 kSlowestCount)
        PROPERTY( NoSave )
        SyncLoadTotal _syncLoadTotal SW_GUARDED_BY( _mutex );
        PROPERTY( NoSave )
        unordered_set<string> _uniqueSyncLoadPath SW_GUARDED_BY( _mutex ); ///< 이미 알린 경로
        atomic<uint8>                             _bEnabled;               ///< `-gv_assetLoadProfile` 의 사본(게임 스레드가 뜬다) — 로드 워커 · 렌더 스레드의 `submit` 이 잠금 없이 읽는다
        atomic<uint8>                             _bSceneUpdateActive;     ///< 게임 스레드가 쓰고, 로드를 끝낸 스레드가 읽는다
        AssetLoadListener                         _assetLoadListener;

        SW_SUBSYSTEM_SLOT( AssetLoadProfilerSubsystem, Optional, HostOnly );
    };
} // namespace sw
