/**
 * @file HotReloadTrackerSubsystem.h
 * @brief 설정 · 에셋 · 셰이더 · 모듈 리로드의 결과와 걸린 시간을 한 곳에 모읍니다(읽기 전용 집계 — 리로드 주인과 오류 처리는 그대로).
 * @details 세 리로드는 감시 · 갱신 길이 다르고(설정 `ConfigHotReloadSubsystem`, 셰이더 `ShaderRecompiler`, 에셋 에디터 `AssetHotReloadSubsystem`), 실패하면 이전 값을 지킨 채
 *          로그 한 줄만 남겼다 — "이 파일은 지금 낡은 값으로 돈다" 를 어디서도 물을 수 없었다. 각 주인이 결과를 여기에 적고, 개발 명령 `reload.status` 가 보여 준다.
 *          언리얼은 Live Coding · 설정 리로드 · 셰이더 재컴파일이 각자 로그를 쓰고 모으는 뷰가 없다 — Godot 의 "Reimport" 독도 에셋만이다. 그래서 모으는 쪽을 둔다.
 *          고정 용량: 경로마다 마지막 상태 한 줄(`kMaxPathCount`, 넘으면 가장 오래된 경로를 밀어낸다). 길마다 적은 수 · 실패 수 · 마지막 리로드 시간(ms)은 밀어내지 않는 칸이다 —
 *          플레이 중 리로드 시나리오가 감시 값 `Reload.Count.<길>` · `Reload.FailedCount` · `Reload.LastMs.<길>` 로 본다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Subsystem/Subsystem.h"

#include "Engine/Data/Serialization/Serializer/ReloadResult.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @enum HotReloadType @brief 결과를 적은 리로드 길입니다. 이름(표 · 감시 값 `Reload.Count.<길>`)은 열거자 이름이다(`getEnumName`). */
    ENUM()
    enum class HotReloadType : uint8
    {
        Config, ///< `ConfigHotReloadSubsystem`(호스트 설정 · 등록된 설정 처리기)
        Asset,  ///< 에디터 `AssetHotReloadSubsystem`(에셋 캐시 · 원본 임포트)
        Shader, ///< `ShaderRecompiler`(셰이더 재컴파일)
        Module, ///< `ModuleHotReloadManager`(모듈 빌드 · 교체)
        Count,  ///< 끝 표식(길의 수)이라 길이 아니다
    };

    /**
     * @struct HotReloadTrackerEntry
     * @brief 경로 하나의 마지막 리로드 상태입니다. 순번(`_sequence`)은 이 실행에서 적은 차례라 시계와 상관없이 앞뒤를 가른다.
     */
    struct HotReloadTrackerEntry
    {
        string        _path;                     ///< 바뀐 파일(설정은 절대 경로, 에셋은 에셋 id, 셰이더는 소스 경로)
        string        _reason;                   ///< 마지막 실패의 까닭 한 줄(성공이면 빈 값)
        uint64        _lastRequestSequence{ 0 }; ///< 마지막으로 적은 차례
        uint64        _appliedSequence{ 0 };     ///< 마지막으로 성공한 차례(0 이면 이 실행에서 한 번도 성공하지 않았다 — 처음 읽은 값으로 돈다)
        uint32        _attemptCount{ 0 };        ///< 적은 횟수
        uint32        _failureCount{ 0 };        ///< 실패 횟수
        HotReloadType _source{};                 ///< 0 은 `Config` 다 — 적을 때 늘 채운다
        ReloadResult  _lastResult{ ReloadResult::NotTracked };

        /** @brief 마지막 시도가 실패해 이전 값으로 돌고 있으면 true 입니다. */
        bool isStale() const { return _lastResult == ReloadResult::Failed; }
    };

    /** @brief 묶음 리로드에서 결과 하나(파일 하나의 변형 하나)의 결과입니다. 경로마다 가장 나쁜 것이 그 파일의 결과다(`Failed` > `Reloaded` > `Unchanged`). */
    ENUM()
    enum class ReloadBatchResultType : uint8
    {
        Unchanged, ///< 다시 읽었지만 쓰는 값이 같다(셰이더 바이트가 같다) — 갱신으로 세지 않되, 파일 전체가 이것이면 앞의 낡음을 푼다
        Reloaded,  ///< 다시 읽어 바뀐 값을 입혔다
        Failed,    ///< 다시 읽지 못해 이전 값으로 돈다
    };

    /** @struct ReloadBatchResult @brief 묶음 리로드의 결과 하나입니다(`HotReloadTrackerSubsystem::recordBatch`). */
    struct ReloadBatchResult
    {
        string                _path;   ///< 그 결과를 낸 파일(셰이더는 소스 경로 — 한 파일에 변형이 여럿이다)
        string                _reason; ///< 실패의 까닭(성공이면 빈 값)
        ReloadBatchResultType _type{ ReloadBatchResultType::Unchanged };
    };

    /**
     * @struct ModuleReloadPhases
     * @brief 모듈 연쇄 리로드 한 번의 단계별 시간(ms)입니다. 사람이 기다리는 시간은 빌드 끝 감지부터 화면이 돌아오기까지라 대기 구간을 함께 잰다.
     * @details 언리얼 Live Coding · Live++ 는 패치 시간을 매번 보고하고, 유니티는 도메인 리로드를 잰 뒤에야 줄였다. 어느 단계가 긴지 보이지 않으면 줄일 곳을 고를 수 없다.
     */
    struct ModuleReloadPhases
    {
        Duration _wait;    ///< 빌드 끝 감지(이 프로세스의 빌드 끝 · 바깥 빌드 스탬프) → 연쇄 시작(디바운스 · 리로드 잡음 대기). 모르면 0
        Duration _prepare; ///< 섀도 복사 · 새 라이브러리 로드 · 검사(옛 라이브러리가 아직 돈다)
        Duration _suspend; ///< 배치 직전 콜백 — 게임 상태 맡기기와 게임 인스턴스 내리기
        Duration _commit;  ///< 옛 라이브러리 언로드 · 교체 · 리로드 직후 콜백(인스턴스 다시 세우기 · 상태 되찾기)

        /** @brief 단계 @p pPhase 의 길이를 밀리초 수(실수)로 셉니다. 감시 값 · 로그가 ms 수로 내는 환산은 여기 하나다. */
        [[nodiscard]] float64 getPhaseMilliseconds( Duration ModuleReloadPhases::* pPhase ) const { return ( this->*pPhase ).toKeyUnit( constant::time::kNanosecondsPerMillisecond ); }
    };

    /** @brief `HotReloadTrackerSubsystem::formatReport` 가 줄로 적을 경로입니다. 맨 위 요약 줄은 늘 모든 경로를 셉니다. */
    ENUM()
    enum class HotReloadReportFilter : uint8
    {
        All = 0,
        StaleOnly, ///< 낡은 경로만(`reload.status stale`)
    };

    /**
     * @class HotReloadTrackerSubsystem
     * @brief 리로드 결과 집계입니다(개발 도구 서브시스템). 적기는 어느 스레드에서도 되고(잠금 하나), 읽기는 복사본을 돌려준다.
     */
    class SW_DEV_TOOLS_API HotReloadTrackerSubsystem final : public Subsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "HotReloadTrackerSubsystem", MemoryTag::Asset );
        static constexpr SubsystemModuleVisibility kModuleVisibility = SubsystemModuleVisibility::HostModules; ///< 에디터 에셋 리로드가 결과를 적는다(`AssetHotReloadSubsystem`)
        /** @brief 기억하는 경로 수의 상한입니다(고정 용량 — 체크아웃 한 번에 수천 파일이 바뀌어도 이 이상 쌓지 않는다). */
        static constexpr uint32 kMaxPathCount = 256;
        static constexpr uint32 kTypeCount    = static_cast<uint32>( HotReloadType::Count ); ///< 길마다 세는 배열의 크기

        HotReloadTrackerSubsystem();
        ~HotReloadTrackerSubsystem() override                                    = default;
        HotReloadTrackerSubsystem( const HotReloadTrackerSubsystem& )            = delete;
        HotReloadTrackerSubsystem& operator=( const HotReloadTrackerSubsystem& ) = delete;

        /**
         * @brief 리로드 하나의 결과를 적습니다. `NotTracked` 는 맡은 곳이 없다는 정상 결과라 적지 않습니다.
         * @param reason 실패의 까닭(첫 줄만 남긴다). 성공이면 비워 둔다.
         */
        void record( HotReloadType source, string_view path, ReloadResult result, string_view reason = {} );

        /**
         * @brief 묶음 리로드 한 번(셰이더 재컴파일 묶음)의 결과를 경로마다 한 번씩 적습니다. 실패 수와 낡음을 같은 판정이 매긴다.
         * @details 한 파일의 변형이 여럿이라 결과를 하나씩 적으면 뒤의 성공(바이트가 같은 정점 셰이더)이 앞의 실패(픽셀 셰이더)가 만든 낡음을 지웠다.
         *          경로마다 가장 나쁜 결과 하나를 적는다: 하나라도 실패면 `Failed`(첫 까닭), 바뀐 것이 있으면 `Reloaded`, 모두 같으면 낡은 경로만 `Reloaded` 로 낡음을 푼다.
         */
        void recordBatch( HotReloadType source, const vector<ReloadBatchResult>& results );

        /** @brief 지금 이전 값으로 돌고 있는(마지막 시도가 실패한) 경로 수입니다. */
        [[nodiscard]] uint32 countStale() const;
        /** @brief 그 길에서 결과를 적어 둔 경로 수입니다(복사 · 정렬 없이 잠금 안에서 센다 — 감시 값이 기다리는 동안 매 프레임 읽는다). */
        [[nodiscard]] uint32 countPaths( HotReloadType source ) const;

        /** @brief 리로드 한 번(설정 파일 하나 · 에셋 하나 · 셰이더 묶음 하나 · 모듈 연쇄 하나)에 걸린 시간을 적습니다. 감시 값 `Reload.LastMs.<길>` 이 읽는다. */
        void recordElapsed( HotReloadType source, Duration elapsed );
        /** @brief 그 길에서 적은 결과 수입니다(Reloaded · Failed — 밀어낸 경로도 센다). */
        [[nodiscard]] uint32 getAttemptCount( HotReloadType source ) const;
        /** @brief 모든 길의 실패 수입니다(밀어낸 경로도 센다). */
        [[nodiscard]] uint32 getFailedCount() const;
        /** @brief 그 길의 마지막 리로드 시간(ms)입니다. 적은 적이 없으면 0 입니다. */
        [[nodiscard]] float64 getLastElapsedMs( HotReloadType source ) const;
        /** @brief 마지막 모듈 연쇄 리로드의 단계별 시간을 적습니다(`ModuleHotReloadManager`). 감시 값 `Reload.Last<단계>Ms.Module` 이 읽는다. */
        void recordModulePhases( const ModuleReloadPhases& phases );
        /** @brief 마지막 모듈 연쇄 리로드의 단계별 시간입니다. 적은 적이 없으면 모두 0 입니다. */
        [[nodiscard]] ModuleReloadPhases getLastModulePhases() const;

        /**
         * @brief 사람이 읽는 표를 씁니다(`reload.status`). 줄은 @p filter 에 맞는 경로만 씁니다.
         * @details 한 줄: `<source> <OK|STALE> <path> attempts=N failures=M applied=#seq [reason]`. 맨 위에 경로 수와 낡은 수를 적는다.
         */
        [[nodiscard]] string formatReport( HotReloadReportFilter filter ) const;

        /** @brief 이 집계를 비웁니다(테스트 · `reload.status clear`). */
        void clear();

    private:
        friend struct HotReloadTrackerSubsystemTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 경로마다 마지막 상태의 복사본입니다(마지막 차례가 늦은 것부터). */
        [[nodiscard]] vector<HotReloadTrackerEntry> copyEntries() const;
        /** @brief 그 길의 그 경로가 지금 이전 값으로 돌고 있으면 true 입니다. */
        [[nodiscard]] bool isStale( HotReloadType source, string_view path ) const;

    private:
        mutable mutex                          _mutex;
        vector<HotReloadTrackerEntry> _entries SW_GUARDED_BY( _mutex );
        IDAllocator<uint64> _sequenceAllocator SW_GUARDED_BY( _mutex );
        uint32                                 _attemptCounts[kTypeCount] SW_GUARDED_BY( _mutex );
        Duration                               _lastElapsedArray[kTypeCount] SW_GUARDED_BY( _mutex );
        ModuleReloadPhases _lastModulePhases   SW_GUARDED_BY( _mutex );
        uint32 _failedCount                    SW_GUARDED_BY( _mutex );
    };
} // namespace sw
