/**
 * @file TelemetrySpool.h
 * @brief 텔레메트리 디스크 스풀입니다. 전용 스레드 하나가 줄을 JSON lines 파일에 덧붙이고, 크기 상한으로 회전하고, 닫힌 파일을 업로더로 올립니다.
 * @details `TelemetrySubsystem` 은 게임 쪽(스키마 대조 · 표본 · 묶음 · 빵부스러기)만 맡고, 묶음을 일(`TelemetrySpoolJob`)로 만들어 여기에 넘긴다.
 *          스풀은 게임 쪽 상태를 읽지 않는다. 필요한 값은 일에 담겨 오거나 `begin` 이 한 번 받는다.
 *          언리얼 분석 공급자의 파일 큐(`FAnalyticsProviderET` 의 배치 플러시) · 유니티 Analytics 오프라인 큐와 같은 자리다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Task/DedicatedWorker.h"
#include "Core/Time/ExponentialBackoff.h"

#include "Engine/Telemetry/ITelemetryUploader.h"
#include "Engine/Telemetry/TelemetrySchema.h"

#include <condition_variable>

namespace sw
{
    /** @brief 스풀 파일마다 첫 줄로 적는 이 실행의 문맥입니다. 빌드 id 는 모듈이 오르내릴 때 바뀌어 따로 든다(`TelemetrySpool::setBuildID`). */
    struct TelemetryContext
    {
        string _sessionID{};   ///< 크래시 보고 · 로그 파일과 같은 세션 id
        string _buildConfig{}; ///< Debug · Release · Shipping
        string _platform{};
        string _game{};
    };

    /** @brief 스풀 워커가 할 일의 종류입니다. */
    enum class TelemetrySpoolJobKind : uint8
    {
        Write = 0, ///< 줄을 덧붙이고 상한을 지키고 닫힌 파일을 올린다
        Close,     ///< Write 뒤 지금 파일을 닫아 올린다(종료 · 업로더 떼기)
        RemoveAll  ///< 동의를 거뒀다 — 스풀 파일을 모두 지운다
    };

    /** @brief 게임 쪽이 잠금 아래에서 만들어 스풀 워커에 넘기는 일 하나입니다(워커는 게임 쪽 상태를 읽지 않는다 — 필요한 값을 담아 간다). */
    struct TelemetrySpoolJob
    {
        vector<string>            _listLine{};
        TelemetryPipelineSettings _settings{};
        float64                   _nowSeconds{ 0.0 }; ///< 세션 시계 — 올리기 물러서기의 기준
        uint64                    _jobID{ 0 };
        int32                     _schemaVersion{ 0 };
        TelemetrySpoolJobKind     _kind{ TelemetrySpoolJobKind::Write };
    };

    /** @brief 스풀(`TelemetrySpool`)이 세는 계수입니다. */
    struct TelemetrySpoolStats
    {
        uint32 _writtenEvents{ 0 };
        uint32 _rotatedFiles{ 0 }; ///< 크기 상한으로 닫은 파일
        uint32 _droppedFiles{ 0 }; ///< 수 · 전체 크기 상한으로 지운 파일(보내지 못한 채)
        uint32 _uploadedFiles{ 0 };
        uint32 _removedFiles{ 0 }; ///< 동의를 거둬 지운 파일
    };

    /** @brief 파이프라인 계수입니다. 앞 넷은 게임 쪽(`TelemetrySubsystem`)이 세고, 스풀 쪽은 `_spool` 이다. */
    struct TelemetryStats
    {
        uint32              _recorded{ 0 };
        uint32              _blockedByConsent{ 0 };
        uint32              _sampledOut{ 0 };
        uint32              _rejected{ 0 };
        TelemetrySpoolStats _spool{};
    };
} // namespace sw

namespace sw
{
    /**
     * @class TelemetrySpool
     * @brief 스풀 파일 `telemetry_<세션>_<번호>.jsonl` 을 쓰고 올리는 전용 스레드 `TelemetrySpool`(`DedicatedWorker`)와 그 상태입니다.
     * @details 일은 받은 순서대로 한다. 상태는 스풀 잠금(`_mutex`) 하나가 지킨다. 디스크 쓰기는 그 잠금 아래이고, 파일 읽기와 네트워크 올리기는
     *          잠금을 놓고 한다(끝점이 느려도 조회 · 일 넘기기가 기다리지 않는다, 감사 N-6). 올리기가 `Failed` 면 지수 물러서기
     *          (`uploadRetry` ~ `uploadRetryMax`, 지터)만큼 세션 시계가 흐를 때까지 다시 보내지 않는다.
     *          올릴 파일은 `maxTotalBytes` 를 상한으로 읽는다. 지난 실행이 남긴 파일 · 다른 프로세스가 바꾼 파일이 상한보다 크면 읽지 않고 목록에서 뺀다
     *          (상한 정리 `enforceLimitsLocked` 가 그보다 큰 파일을 먼저 지우므로 정상 파일은 늘 상한 안이다).
     */
    class SW_API TelemetrySpool
    {
    public:
        static constexpr const utf8* kFilePrefix = "telemetry_";
        static constexpr const utf8* kExtension  = ".jsonl";

        /** @brief 스풀 스레드를 띄웁니다. 업로더는 값으로 든 `NullTelemetryUploader`(보내지 않는다)다. */
        TelemetrySpool();
        /** @brief 스풀 스레드를 멈춥니다(받은 일은 끝까지 한다). */
        ~TelemetrySpool();

        TelemetrySpool( const TelemetrySpool& )            = delete;
        TelemetrySpool& operator=( const TelemetrySpool& ) = delete;

        /**
         * @brief 스풀 폴더 · 문맥을 정하고 상태를 처음으로 돌립니다. 폴더에 지난 실행이 남긴 스풀 파일을 닫힌 파일로 이어 받습니다(부른 스레드에서 폴더를 읽는다).
         * @details 워커가 쉬고 있을 때만 부릅니다(처음이거나, 앞 일을 모두 기다린 뒤). 올리기 동의는 꺼진 채로 시작한다.
         */
        void begin( const AbsolutePath& folder, const TelemetryContext& context );
        /** @brief 일을 넘깁니다. 받으면 @p job 을 옮겨 가고 true 입니다. 워커가 멈춘 뒤(소멸 중)면 false 이고 @p job 은 그대로다. */
        [[nodiscard]] bool submit( TelemetrySpoolJob& job );
        /**
         * @brief 워커가 @p jobID 까지 마칠 때까지 기다립니다. @p pReleasedUploader 가 있으면 그것으로 보내는 중인 것도 끝나길 기다려, 같은 잠금 안에서
         *        기본 업로더로 되돌립니다(다음 올리기는 기본 업로더를 본다).
         */
        void wait( uint64 jobID, const ITelemetryUploader* pReleasedUploader ) SW_EXCLUDES_LOCK( _mutex );

        /** @brief 업로더(빌림)를 바꿉니다. 비는 때가 없다(처음에는 기본 업로더). */
        void setUploader( ITelemetryUploader& uploader );
        /** @brief @p uploader 가 지금 업로더면 true 입니다. */
        [[nodiscard]] bool isUploader( const ITelemetryUploader& uploader ) const;
        /** @brief 올리기 동의입니다. 워커가 보내기 직전에 본다. 게임 쪽이 동의를 바꿀 때 일을 넘기기 전에 부른다(앞서 넘긴 쓰기가 거둔 동의로 올리지 않게). */
        void setUploadConsent( bool bConsent );
        /** @brief 문맥 줄의 빌드 id 입니다. 이미 연 파일의 문맥 줄은 그대로이고, 새로 여는 파일부터 새 값이다. */
        void setBuildID( string buildID );

        /** @brief 스풀 파일(닫힌 것 · 지금 것)입니다. 아직 처리하지 않은 일은 반영되지 않는다(`wait`). */
        void collectFiles( vector<AbsolutePath>& outListFilePath ) const;
        /** @brief 스풀 쪽 계수의 사본입니다. */
        [[nodiscard]] TelemetrySpoolStats readStats() const;

    private:
        void         processJob( TelemetrySpoolJob& job, bool bStopping );
        void         writeLinesLocked( const TelemetrySpoolJob& job ) SW_REQUIRES_LOCK( _mutex );
        string       makeContextLineLocked( int32 schemaVersion ) const SW_REQUIRES_LOCK( _mutex );
        AbsolutePath makeFilePathLocked( uint32 fileIndex ) const SW_REQUIRES_LOCK( _mutex );
        void         closeCurrentFileLocked() SW_REQUIRES_LOCK( _mutex );
        void         enforceLimitsLocked( const TelemetryPipelineSettings& settings ) SW_REQUIRES_LOCK( _mutex );
        void         removeFilesLocked() SW_REQUIRES_LOCK( _mutex );
        /** @brief 닫힌 파일을 오래된 것부터 올립니다. 파일 읽기 · 보내기 동안은 잠금을 놓는다. */
        void uploadClosedFiles( const TelemetrySpoolJob& job ) SW_EXCLUDES_LOCK( _mutex );

    private:
        mutable mutex                        _mutex;
        std::condition_variable_any          _progress;               ///< 일 하나를 마치거나 올리기 하나가 끝날 때 깨운다(`wait`)
        AbsolutePath _folder                 SW_GUARDED_BY( _mutex ); ///< `begin` 이 정한다
        TelemetryContext _context            SW_GUARDED_BY( _mutex ); ///< `begin` 이 정한다
        TelemetrySpoolStats _stats           SW_GUARDED_BY( _mutex );
        vector<AbsolutePath> _listClosedFile SW_GUARDED_BY( _mutex ); ///< 올릴 파일(오래된 것부터)
        AbsolutePath _currentFile            SW_GUARDED_BY( _mutex );
        NullTelemetryUploader                _nullUploader;           ///< 기본 업로더(값) — 아무 데도 보내지 않는다
        ITelemetryUploader* _pUploader       SW_GUARDED_BY( _mutex ); ///< 빌린 업로더. 처음에는 `_nullUploader` 를 가리키고 비는 때가 없다
        ITelemetryUploader* _pUploadingWith  SW_GUARDED_BY( _mutex ); ///< 지금 잠금 밖에서 보내고 있는 업로더(없으면 nullptr)
        ExponentialBackoff _uploadBackoff    SW_GUARDED_BY( _mutex ); ///< 연속 실패의 물러서기 — 실패가 시작될 때 그 일의 설정 값으로 다시 만든다
        float64 _uploadRetryAtSeconds        SW_GUARDED_BY( _mutex ); ///< 이 세션 시각 전에는 올리지 않는다
        uint64 _currentFileBytes             SW_GUARDED_BY( _mutex );
        uint64 _completedJob                 SW_GUARDED_BY( _mutex ); ///< 워커가 마친 마지막 일의 id
        uint32 _fileIndex                    SW_GUARDED_BY( _mutex );
        uint32 _currentFileEvents            SW_GUARDED_BY( _mutex );
        uint8 _bUploadConsent                SW_GUARDED_BY( _mutex ); ///< 게임 쪽 동의의 사본. 워커가 보내기 직전에 본다
        string _buildID                      SW_GUARDED_BY( _mutex ); ///< 문맥 줄의 빌드 id(`setBuildID`)
        DedicatedWorker<TelemetrySpoolJob>   _worker;                 ///< 맨 뒤 — 생성자가 띄우고 소멸자가 멈춘다(처리 함수가 위 멤버를 쓴다)
    };
} // namespace sw
