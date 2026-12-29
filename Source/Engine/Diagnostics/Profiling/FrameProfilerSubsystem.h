/**
 * @file FrameProfilerSubsystem.h
 * @brief 프레임 구간별 CPU 시간 · 카운터를 누적해 통계로 보고합니다.
 *
 * [왜 필요한가]
 * "코드를 읽어서 낭비라고 판정한 것" 이 프레임 시간의 1% 인지 30% 인지는 재 보지 않으면 모릅니다. 무엇이 실제로 비싼지
 * 모르면 다음 최적화는 근거 없이 고르게 되고 되돌리기도 어렵습니다.
 *
 * ScopedTimer 는 스코프마다 로그를 한 줄씩 남기므로 프레임 루프에 넣을 수 없습니다(초당 수천 줄).
 * 여기서는 누적만 하고, 보고는 요청할 때 한 번 합니다.
 *
 * [비용]
 * 꺼져 있으면 스코프 진입 · 이탈이 bool 검사 하나와 외부 출력 포인터 읽기 하나입니다. 켜져 있으면 시계 두 번 + relaxed
 * fetch_add 두 번입니다. 패스 · 프레임 단위로만 걸고 드로우 단위에는 걸지 마십시오. 측정이 측정 대상을
 * 바꾸면 의미가 없습니다.
 *
 * [두 출력]
 * `SW_PROFILE_SCOPE` 한 줄이 이 표(프로세스 안 집계 — 성능 회귀 · 에디터 패널 · Shipping 오버레이)와 외부 프로파일러
 * (`ProfilerBackend` — Tracy 타임라인)에 함께 기록합니다. 외부 출력은 Shipping 에서 컴파일되지 않습니다.
 */
#pragma once
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Container/PagedArray.h"
#include "Core/Container/string.h"
#include "Core/Diagnostics/ProfilerTimeline.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Subsystem/SubsystemSlot.h"
#include "Core/Subsystem/ToolState.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Diagnostics/Profiling/FrameProfileReport.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerEnableRequest.h"
#include "Engine/Diagnostics/Profiling/ProfileKey.h"
#include "Engine/Diagnostics/Profiling/ProfileScopeID.h"
#include "Engine/Diagnostics/Profiling/ProfilerBackend.h"

namespace sw
{
    /**
     * @class FrameProfilerSubsystem
     * @brief 이름 붙은 구간의 프레임당 시간 · 호출 수를 모읍니다.
     * @details 병렬 패스 기록이 여러 스레드에서 동시에 같은 구간을 누적하므로 relaxed 원자 덧셈을
     *          씁니다. 구간은 이름당 슬롯 하나로 고정되고, 슬롯 번호는 매크로가 static 으로 캐시합니다.
     *
     *          소유는 `Engine` 이고 조회는 `engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>()` 입니다(함수 지역 static 싱글턴은 수명이 아무에게도
     *          속하지 않아 종료 순서를 정할 수 없습니다).
     */
    class SW_API FrameProfilerSubsystem : public Subsystem
    {
    public:
        /**
         * @struct TraceSession
         * @brief 트레이스 저장(`ProfilerTraceFile`)이 프레임을 넘어 드는 세션 상태입니다 — 진행 중인 긴 캡처와 느린 틱 자동 캡처. 프로파일러가 값으로 든다.
         * @details 캡처는 그 프로파일러의 타임라인을 모으므로 상태도 프로파일러의 것이다. 시작 · 끝 · 갱신은
         *          모두 게임 스레드라 잠금이 없고, 다른 스레드는 `_bLongRecordingActive` 만 읽는다. 언리얼 `FTraceAuxiliary` 의 세션 상태 자리.
         *          Shipping 에는 트레이스 저장이 없어 쓰는 곳이 없다 — 칸 배치를 구성마다 가르지 않으려고 늘 둔다.
         */
        struct TraceSession
        {
            // 긴 캡처(`profile.trace record` · `-gv_profileTracePath`)
            atomic<bool>                   _bLongRecordingActive{ false };
            optional<MonotonicNanoseconds> _longRecordingEnd{}; ///< 비었으면 시간 제한 없음(`finishRecording` 이 끝낸다)
            AbsolutePath                   _longRecordingPath;
            string                         _longRecordingProcessName;
            // 느린 틱 자동 캡처(`-gv_traceSlowTickMs`)
            MonotonicNanoseconds _slowCooldownEnd{};
            uint64               _slowBeginNanos{ 0 };
            uint64               _slowEndNanos{ 0 };
            uint32               _slowFramesUntilSave{ 0 }; ///< 0 이면 저장 대기 없음
            uint32               _slowSavedFileCount{ 0 };
            bool                 _bSlowRecordingByCapture{ false }; ///< 느린 틱 캡처가 링 버퍼 기록을 켰다 — 끌 때 되돌린다
            // 켜 둘 요청(쥔 쪽마다 하나). 캡처는 제 끝에서 놓는다
            FrameProfilerEnableRequest _longRecordingRequest; ///< 긴 캡처
            FrameProfilerEnableRequest _slowCaptureRequest;   ///< 느린 틱 캡처
        };

        /**
         * @struct CommandRequests
         * @brief 켜고 끄는 콘솔 명령이 쥐는 켜기 요청입니다. 명령은 상태가 없어 프로파일러가 값으로 든다.
         * @details 도구 상태 칸이라 자동화 단계 사이의 되돌리기(`Subsystem::resetToolState`)가 놓는다. 캡처 세션(`TraceSession`)과 나눈 까닭은
         *          되돌리는 시점이 달라서다(캡처는 제 끝에서 놓는다).
         */
        struct CommandRequests
        {
            FrameProfilerToolEnableRequest _timeline;   ///< `profile.trace on|off` 의 링 버퍼 기록
            FrameProfilerToolEnableRequest _gpuTimings; ///< `gpu.timings on|off`

            /** @brief 두 칸을 @p profiler 의 도구 상태 목록에 겁니다. */
            explicit CommandRequests( FrameProfilerSubsystem& profiler )
                : _timeline{ profiler }
                , _gpuTimings{ profiler }
            {
            }
        };

        /** @brief 서브시스템 이름입니다. 초기화 · 종료할 것이 없고 수명(서비스 범위 — 엔진 범위보다 먼저 서고 나중에 사라진다)만 컬렉션이 정한다. */
        SW_SUBSYSTEM_NAME( "FrameProfilerSubsystem", MemoryTag::EngineMisc );

        /** @brief 구간 쪽(page) 하나의 구간 수를 정하는 비트 수입니다. 구간은 쪽 단위로 처음 쓸 때 힙에 올라와 쓰지 않은 구간의 히스토그램(구간당 2 KB)은 메모리를 먹지 않습니다. */
        static constexpr uint32 kScopePageBit = 7;
        /** @brief 쪽 하나의 구간 수입니다. */
        static constexpr uint32 kScopePageSize = 1u << kScopePageBit;
        /** @brief 쪽 수의 상한입니다. 쪽 표(포인터 배열)만 고정이다. */
        static constexpr uint32 kMaxScopePage = 64;
        /**
         * @brief 등록할 수 있는 구간 수의 상한입니다. 넘으면 새 구간은 조용히 무시됩니다(측정이 실행을 막으면 안 되기 때문입니다).
         * @details 구간은 콘텐츠가 늘수록 는다(컴포넌트 형식마다 틱 구간, 패스마다 GPU 구간, 에셋 종류마다 로드 구간). 고정 512 칸은 한 프로세스에서 시나리오를 이어 돌리면
         *          넘쳐 `GPU.Frame` 이 등록되지 못하고 감시 값 `GPU.FrameMs` 가 비었다. 상한은 폭주(인스턴스마다 이름을 짓는 구간)만 막는다.
         */
        static constexpr uint32 kMaxScope = kMaxScopePage * kScopePageSize;
        /** @brief 슬롯을 받지 못했을 때의 값입니다. */
        static constexpr uint32 kInvalidSlot = constant::invalid_index::kUint32;
        /** @brief 분포 히스토그램에서 옥타브(2배 구간) 하나를 나누는 비트 수입니다. 3 이면 옥타브당 8 칸, 해상도는 약 9% 입니다. */
        static constexpr uint32 kSubBucketBit = 3;
        /** @brief 옥타브당 칸 수입니다. */
        static constexpr uint32 kSubBucketCount = 1u << kSubBucketBit;
        /** @brief 옥타브 안의 칸 번호를 뽑는 마스크입니다. */
        static constexpr uint32 kSubBucketMask = kSubBucketCount - 1;
        /** @brief 히스토그램 칸 수입니다. 64 옥타브(uint64 전체) × 옥타브당 칸 수. */
        static constexpr uint32 kBucketCount = 64u << kSubBucketBit;

        FrameProfilerSubsystem() = default;

        /**
         * @brief 이름 · 통계 그룹으로 슬롯을 등록하고 번호를 반환합니다. 이름과 그룹이 같으면 같은 번호입니다. @p pGroup 이 nullptr 이면 그룹 없는 CPU 구간입니다.
         * @details 그룹도 키다. 이름으로 슬롯만 찾는 읽는 쪽(HUD · 창)도 쓰는 쪽과 같은 그룹을 넘긴다. 이름만 키로 두면 먼저 등록한 쪽의 그룹이 남는다.
         *          이름은 복사해(intern) 듭니다. 부른 쪽의 포인터를 들면 이름이 핫 리로드되는 모듈의 문자열 상수거나 임시 버퍼일 때
         *          모듈이 내려간 뒤 · 버퍼가 바뀐 뒤 보고(`report`)와 같은 이름 찾기가 사라진 메모리를 읽는다.
         *          구간 이름은 유한한 집합이라 intern 이 늘어나지 않는다.
         * @note 처음 한 번만 부르도록 매크로가 static 지역 변수에 캐시합니다.
         */
        uint32 registerScope( const utf8* pName, const ProfileStatGroup* pGroup = nullptr );

        /**
         * @brief `SW_PROFILE_SCOPE` 의 등록입니다. 이 표의 슬롯과 외부 출력 지점을 함께 받습니다.
         * @details 자리(@p location, 함수 이름 포함)는 외부 출력(Tracy 소스 위치)에만 씁니다. Shipping 에서는 슬롯만 받습니다.
         */
        ProfileScopeID registerScopeSite( const utf8* pName, source_location location, const ProfileStatGroup* pGroup = nullptr );
        /** @brief 이름이 @p pPrefix 뒤에 @p pName 을 이은 것인 `registerScopeSite` 입니다. 엔진 창구(`registerEngineNamedScope`)와 에디터 창구(`ScopedEditorProfile::registerNamedScope`)가 함께 쓴다. */
        ProfileScopeID registerNamedScopeSite( const utf8* pPrefix, const utf8* pName, source_location location, const ProfileStatGroup* pGroup = nullptr );

        /** @brief 구간에 경과 나노초와 호출 1회를 더합니다. 스레드 안전합니다. */
        void addSample( uint32 slot, uint64 nanos );
        /** @brief 구간에 임의의 수를 더합니다(드로우 수 등). 시간이 아닌 카운터입니다. */
        void addCount( uint32 slot, uint64 count );

        /**
         * @brief 매크로(`SW_PROFILE_SCOPE` · `SW_PROFILE_COUNT`)가 부르는 엔진 범위 창구입니다 — 엔진의 FrameProfilerSubsystem 를 찾는 일을 .cpp 에 둡니다.
         * @details 매크로가 `engine::EngineScopeUtil::getSubsystem` 을 직접 펼치면 그 선언(엔진 · 앱 · 테스트 전용 `EngineSubsystems.h`)을 포함하지 않은 파일과
         *          모듈(GameFramework · 플러그인)에서 컴파일되지 않았다. 창구를 내보낸 함수로 두어 이 헤더 하나로 어디서나 쓴다.
         */
        static ProfileScopeID registerEngineScopeSite( const utf8* pName, source_location location = source_location::current() );
        /**
         * @brief 실행 중에 정해지는 이름(붙인 프레임 시스템 · 씬 서브시스템의 등록 이름)의 구간을 등록합니다 — 이름은 @p pPrefix 뒤에 @p pName 을 이은 것입니다.
         * @details 디스패치하는 쪽이 항목을 붙일 때 한 번 받아 항목에 들고, 부를 때마다 그 값으로 `ScopedFrameProfile` 을 엽니다 — 프레임마다 이름을 잇거나
         *          찾지 않는다. 시스템마다 손으로 구간을 더하지 않으므로 새 시스템도 계측에서 빠지지 않는다(언리얼 `FTickFunction` 이 틱 함수 이름으로
         *          stat 을 여는 자리). 이름은 두 표(이 표 · 외부 출력)가 사본을 든다.
         *          엔진 서비스가 묶이지 않았으면(엔진 없는 테스트 매니저) 어디에도 쌓이지 않는 지점입니다(`ScopedEditorProfile::registerScope` 와 같은 계약).
         *          무엇의 구간인지는 그룹 @p pGroup 으로 밝힌다(nullptr 이면 그룹 없음). 읽는 쪽은 이름 앞머리를 보지 않는다.
         */
        static ProfileScopeID registerEngineNamedScope( const utf8* pPrefix, const utf8* pName, const ProfileStatGroup* pGroup, source_location location = source_location::current() );
        /** @brief 엔진의 FrameProfilerSubsystem 에 카운터 이름을 등록합니다(`registerScope`). */
        static uint32 registerEngineCounter( const utf8* pName );
        /** @brief 엔진의 FrameProfilerSubsystem 의 카운터에 수를 더합니다(`addCount`). */
        static void addEngineCount( uint32 slot, uint64 count );
        /** @brief 엔진의 FrameProfilerSubsystem 이 켜져 있는가(`isEnabled`). `SW_PROFILE_COUNT` 가 값 식을 켜져 있을 때만 계산하려고 먼저 묻는다. */
        static bool isEngineEnabled();

        /** @brief 측정 창이 열렸음을 표시합니다. 누적은 지우지 않습니다(endFrame 이 읽으면서 비웁니다). */
        void beginFrame();
        /** @brief 이번 프레임 누적을 읽어 비우면서 통계에 합칩니다. */
        void endFrame();

        /** @brief 켜져 있으면 true 입니다(프로세스 내내 켰거나 켜 둘 요청이 남았다). 꺼져 있으면 스코프는 시계를 읽지 않습니다. */
        bool isEnabled() const { return _bEnabled.get() || _enableRequestCount.load( std::memory_order_relaxed ) != 0; }
        /** @brief 프로세스 내내 켜 둡니다(기동 인자로 건 외부 출력 · 트레이스 기록). 켜 둘 요청과 상관없이 켜져 있다. */
        void enableForProcess() { _bEnabled.setStart( true ); }

        /** @brief endFrame 이 불린 횟수입니다. */
        uint64 getFrameCount() const { return _frameCount.load( std::memory_order_relaxed ); }

        /** @brief 스레드 미니 타임라인입니다(에디터 프로파일러 패널의 Timeline 탭). 계측이 켜져 있고 타임라인이 기록 중일 때만 사건이 쌓입니다. */
        ProfilerTimeline&       getTimeline() { return _timeline; }
        const ProfilerTimeline& getTimeline() const { return _timeline; }
        /** @brief 트레이스 저장의 세션 상태입니다(긴 캡처 · 느린 틱 캡처 — `ProfilerTraceFile` 만 쓴다). */
        TraceSession&       getTraceSession() { return _traceSession; }
        const TraceSession& getTraceSession() const { return _traceSession; }
        /** @brief 켜고 끄는 콘솔 명령의 켜기 요청입니다(자동화 단계 사이에 놓인다). */
        CommandRequests& getCommandRequests() { return _commandRequests; }

        // ------------------------------------------------------------------------------
        // 실시간 조회 — 에디터 프로파일러 패널이 프레임마다 읽는다(게임 스레드가 쓰는 중에 다른 스레드가 읽어도 된다)
        // ------------------------------------------------------------------------------
        /** @brief 등록된 구간 수입니다(`kMaxScope` 이하). 마지막 몇 슬롯은 이름이 아직 실리지 않았을 수 있다. */
        uint32 getScopeCount() const;
        /** @brief 슬롯의 구간 이름입니다. 아직 이름이 실리지 않았거나 범위 밖이면 nullptr 입니다. */
        const utf8* findScopeName( uint32 slot ) const;
        /** @brief 슬롯이 카운터(`SW_PROFILE_COUNT`)면 true 입니다. 카운터는 시간이 아니라 프레임당 합(`getLastFrameCount`)을 봅니다. */
        bool isCounterScope( uint32 slot ) const;
        /** @brief 슬롯을 등록할 때 넘긴 그룹입니다. 그룹이 없거나 범위 밖이면 nullptr 입니다. 그룹 상수의 주소와 견주는 데만 쓴다(가리키는 곳을 읽지 않는다). */
        const ProfileStatGroup* findScopeGroup( uint32 slot ) const;
        /** @brief 슬롯의 장치(그룹의 장치)입니다. 그룹이 없거나 범위 밖이면 `CPU` 입니다. */
        ProcessorType getScopeDevice( uint32 slot ) const;
        /** @brief 마지막으로 접힌 프레임(`endFrame`)의 구간 시간(나노초)입니다. 그 프레임에 안 불렸으면 0 입니다. */
        uint64 getLastFrameNanos( uint32 slot ) const;
        /** @brief `getLastFrameNanos` 의 밀리초 값입니다(HUD · GPU 시간표 · 감시 값이 보이는 단위). */
        float64 getLastFrameMilliseconds( uint32 slot ) const;
        /** @brief 마지막으로 접힌 프레임의 호출 수 · 카운터 합입니다. */
        uint64 getLastFrameCount( uint32 slot ) const;

        /**
         * @brief 구간의 프레임 값 분포에서 @p percent 백분위(나노초)를 반환합니다.
         * @details 평균 · 최소 · 최대만으로는 히치가 평균에 묻힙니다(평균 400 us 가 600 프레임 중 40 개의 1~18 ms 일 수 있다).
         *          값은 해당 칸의 아래 끝이라 표본보다 작거나 같고 한 칸(약 12%)
         *          안입니다. 표본이 없으면 0 입니다.
         */
        uint64 getPercentileNanos( uint32 slot, uint32 percent ) const;

        /** @brief 측정 창에 표본이 있는 구간마다 요약(avg · p50 · p99 · min · max · 프레임당 호출)을 @p outListSummary 에 붙입니다(`report` 표와 기계 판독 보고가 같은 값을 쓴다). */
        void collectScopeSummaries( vector<FrameProfileScopeSummary>& outListSummary ) const;
        /** @brief 모은 통계를 로그로 남깁니다. avg · p50 · p99 · min · max · per_frame 순입니다. */
        void report( const utf8* pTitle ) const;
        /** @brief 통계와 프레임 수를 비웁니다. 워밍업 구간을 버릴 때 씁니다. */
        void reset();

    private:
        /** @brief 구간 하나의 누적치입니다. */
        struct ScopedProfile
        {
            /**
             * @brief 구간 이름입니다. 등록한 쪽이 넘긴 이름의 intern 사본을 가리킵니다.
             * @details 원자적이어야 합니다. 슬롯을 잡는 쪽은 아무 스레드나 될 수 있고(워커가
             *          자기 구간을 처음 만날 때 등록합니다), 같은 순간 다른 스레드가 중복을 찾느라
             *          이 칸을 읽습니다. 평범한 포인터면 그 둘은 데이터 레이스입니다.
             * @note 이름이 같은 구간을 두 스레드가 동시에 처음 등록하면 슬롯이 둘 생길 수
             *       있습니다(표에 같은 이름이 두 줄). 슬롯 번호는 호출 지점마다 함수 지역 static 에
             *       한 번만 담기므로 실제로는 같은 이름이 두 지점에서 동시에 처음 불릴 때뿐이고,
             *       그때도 결과는 줄이 나뉘는 것까지입니다. 막으려면 등록에 잠금이 필요한데,
             *       측정이 실행을 막지 않는다는 이 파일의 방침과 맞지 않습니다.
             */
            atomic<const utf8*> _pName{ nullptr };
            atomic<uint64>      _frameNanos{ 0 }; ///< 이번 프레임 누적 (endFrame 에서 비움)
            atomic<uint64>      _frameCalls{ 0 }; ///< 이번 프레임 호출/카운트
            atomic<uint64>      _lastNanos{ 0 };  ///< 마지막으로 접힌 프레임의 시간(실시간 조회용, endFrame 이 쓴다)
            atomic<uint64>      _lastCalls{ 0 };  ///< 마지막으로 접힌 프레임의 호출 수 · 카운터 합
            /** @brief 외부 출력 그래프 이름(프로세스 수명 사본). 카운터가 처음 그래프로 나갈 때 채웁니다. */
            atomic<const utf8*> _pPlotName{ nullptr };
            atomic<bool>        _bCounter{ false }; ///< `addCount` 로 쌓인 적이 있다
            // 아래 두 칸은 슬롯을 잡은 스레드가 `_pName` 을 release 로 싣기 전에 한 번 쓴다(읽는 쪽은 이름을 acquire 로 본 뒤 읽는다).
            const ProfileStatGroup* _pGroup{ nullptr };            ///< 견주기만 한다. 장치는 `_device` 사본을 읽는다
            ProcessorType           _device{ ProcessorType::CPU }; ///< 그룹의 장치 사본
            uint64                  _totalNanos{ 0 };              ///< 전체 프레임 누적
            uint64                  _totalCalls{ 0 };
            uint64                  _minNanos{ 0 }; ///< 프레임 단위 최소/최대
            uint64                  _maxNanos{ 0 };
            uint64                  _sampledFrames{ 0 };
            /**
             * @brief 프레임 값의 분포입니다. 옥타브마다 `kSubBucketCount` 칸이라 해상도는 약 ±9% 입니다.
             * @details `endFrame` 만 씁니다(게임 스레드 하나). 그래서 원자가 아니어도 됩니다. 구간당 칸 512 × 4 바이트 = 2 KB 라 쪽(`kScopePageSize` 구간)을 올릴 때 약 270 KB 다.
             */
            uint32 _arrBucket[kBucketCount]{};
        };

    private:
        friend class FrameProfilerEnableRequest; // 요청 수는 쥔 칸만 바꾼다. 한쪽이 두 번 놓아 남의 요청을 지우지 못하게 한다

        /** @brief 카운터 구간의 프레임 합을 외부 출력 그래프 한 점으로 냅니다(`endFrame`, 게임 스레드). */
        static void plotCounter( IProfilerBackend& backend, ScopedProfile& scope, uint64 value );

        /** @brief 슬롯의 구간입니다. 범위 밖이거나 그 쪽이 아직 올라오지 않았으면 nullptr 입니다(슬롯을 잡은 스레드가 쪽을 올리기 전의 짧은 틈). */
        ScopedProfile* findScope( uint32 slot ) const;
        /** @brief 슬롯의 구간입니다. 쪽이 없으면 올립니다. 슬롯을 잡은 스레드만 부릅니다(`slot < kMaxScope`). */
        ScopedProfile& requireScope( uint32 slot );

    private:
        /**
         * @brief 구간 표입니다(쪽 하나가 청크 하나). 쪽은 한 번 올라오면 프로세스 끝까지 그대로라 읽는 쪽은 잠금 없이 읽고, 같은 쪽의 슬롯을 여러 스레드가 동시에 올려도 하나만 선다.
         *        쪽을 힙에 두는 까닭은 스택(테스트의 지역 프로파일러)에 못 놓아서다. `findScope` 가 const 이면서 구간을 비const 로 내주므로 mutable 이다.
         */
        mutable PagedArray<ScopedProfile, PagedArrayIndexed<kScopePageSize, kMaxScopePage>> _scopeTable;
        ProfilerTimeline                                                                    _timeline;
        TraceSession                                                                        _traceSession; ///< 트레이스 저장의 긴 캡처 · 느린 틱 캡처 상태
        CommandRequests                                                                     _commandRequests{ *this };
        atomic<uint32>                                                                      _scopeCount{ 0 };
        atomic<uint64>                                                                      _frameCount{ 0 };
        ToolState<bool>                                                                     _bEnabled{ *this, false }; ///< 프로세스 내내 켜 둠(`enableForProcess` 의 시작 값만 쓴다)
        atomic<uint32>                                                                      _enableRequestCount{ 0 };  ///< 켜 둘 요청 수(`FrameProfilerEnableRequest`). 자동화 단계 되돌리기가 지우지 않는다(쥔 쪽이 놓는다)

        SW_SUBSYSTEM_SLOT( FrameProfilerSubsystem, Required, GameVisible );
    };

    /**
     * @class ScopedFrameProfile
     * @brief 스코프 경과를 FrameProfilerSubsystem 에 더하는 RAII 도우미입니다.
     */
    class SW_API ScopedFrameProfile final
    {
    public:
        /** @brief 계측이 켜져 있을 때만 시작 시각을 읽고, 외부 출력이 있으면 그 구간을 엽니다. */
        explicit ScopedFrameProfile( const ProfileScopeID& scopeID ) noexcept;
        /** @brief 경과를 슬롯에 더하고 외부 구간을 닫습니다. */
        ~ScopedFrameProfile() noexcept;

        ScopedFrameProfile( const ScopedFrameProfile& )            = delete;
        ScopedFrameProfile& operator=( const ScopedFrameProfile& ) = delete;

    private:
        uint64 _startNanos;
#if SW_PROFILER_BACKEND_COMPILED
        IProfilerBackend* _pBackend;  ///< 구간을 연 출력(닫을 때 같은 출력으로 닫는다). 없으면 nullptr
        uint64            _zoneToken; ///< 그 출력이 돌려준 구간 값
#endif
        uint32 _slot;
        uint16 _depth; ///< 이 스레드에서 이 구간을 감싼 계측 구간 수(타임라인의 겹)
    };
} // namespace sw

/**
 * @brief 프레임 계측(GPU 타임스탬프 · 보고표)이 이 빌드에 컴파일되는지 나타냅니다.
 * @details 계측은 Info 로그를 따라갑니다. 결과가 `SW_LOG_INFO` 로만 나가므로, 그것이 사라지는 빌드(Shipping)
 *          에서는 계측 자체도 사라져야 쓸모없는 비용이 남지 않습니다. 호출부는 "왜 Info 인가" 를 몰라도
 *          되도록 이 이름 하나만 봅니다.
 */
#define SW_PROFILE_COMPILED SW_LOG_LEVEL_COMPILED( SW_LOG_VERBOSITY_INFO )

// 엔진 · 에디터 구간 매크로가 함께 펼치는 몸통이다. 지점을 등록하는 함수만 다르다(에디터 모듈은 엔진 내부 서비스 테이블을 못 부른다, `ScopedEditorProfile.h`).
#define SW_PROFILE_SCOPE_INTERNAL( registerSite, name )                                             \
    static const ::sw::ProfileScopeID SW_CONCAT( swProfileSlot_, __LINE__ ) = registerSite( name ); \
    ::sw::ScopedFrameProfile          SW_CONCAT( swProfileScope_, __LINE__ )                        \
    {                                                                                               \
        SW_CONCAT( swProfileSlot_, __LINE__ )                                                       \
    }

/**
 * @brief 이 스코프의 CPU 시간을 name 구간에 누적하고, 외부 프로파일러(Tracy)가 켜져 있으면 같은 이름의 구간을 남깁니다.
 * @details 슬롯 번호 · 외부 지점은 함수 지역 static 으로 한 번만 받습니다(C++11 이후 스레드 안전 초기화).
 */
#define SW_PROFILE_SCOPE( name ) SW_PROFILE_SCOPE_INTERNAL( ::sw::FrameProfilerSubsystem::registerEngineScopeSite, name )

/**
 * @brief name 카운터에 value 를 더합니다(드로우 수 등). 시간이 아닙니다.
 * @details value 식은 계측이 켜져 있을 때만 계산한다(꺼져 있으면 `addCount` 가 버릴 값이라, 힙 예산 질의 같은 식이 프레임마다 헛돌지 않게). 그래서 value 에 부작용을 두지 않는다.
 */
#define SW_PROFILE_COUNT( name, value )                                                                                           \
    do                                                                                                                            \
    {                                                                                                                             \
        static const uint32 SW_CONCAT( swProfileCount_, __LINE__ ) =                                                              \
            ::sw::FrameProfilerSubsystem::registerEngineCounter( name );                                                          \
        if ( ::sw::FrameProfilerSubsystem::isEngineEnabled() )                                                                    \
            ::sw::FrameProfilerSubsystem::addEngineCount( SW_CONCAT( swProfileCount_, __LINE__ ), static_cast<uint64>( value ) ); \
    } while ( false )

/**
 * @brief 비싼 카운터(항목마다 세는 값)입니다. `build::kVerboseProfileCounters` 인 구성(Debug)만 세고, 다른 구성은 식만 컴파일한다(언리얼 stat verbose 자리).
 * @details 구성 스위치는 여기 한 곳이다. 부르는 곳마다 `if constexpr ( build::kDebug )` 를 두지 않는다.
 */
#define SW_PROFILE_COUNT_VERBOSE( name, value )               \
    do                                                        \
    {                                                         \
        if constexpr ( ::sw::build::kVerboseProfileCounters ) \
        {                                                     \
            SW_PROFILE_COUNT( name, value );                  \
        }                                                     \
        else                                                  \
        {                                                     \
            (void)( value );                                  \
        }                                                     \
    } while ( false )
