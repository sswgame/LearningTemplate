/**
 * @file CrashReportStore.h
 * @brief 크래시 보고 묶음들이 있는 폴더 하나입니다 — 목록 · 보관 개수 · 동의 적용 · 올리기. 묶음을 만드는 것은 `CrashReportSubsystem` 이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Diagnostics/Telemetry/CrashReportManifest.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct CrashReportPayload;

    template <typename TPayload>
    class IUploader;

    /** @brief 크래시 보고 동의 — 사용자 설정 `telemetry.crashReports` 의 선택지입니다. 글은 설정 값이자 번역 키(`settings.privacy.crashReports.local`)의 끝이다. */
    ENUM()
    enum class CrashReportConsent : uint8
    {
        Local ENUMERATOR( Text = "local" ) = 0, ///< 묶음만 만들어 기계 안에 둔다(기본)
        Ask   ENUMERATOR( Text = "ask" ),       ///< 묶음마다 "보낼까요?" — 게임 UI 가 `decide` 로 답한다
        Send  ENUMERATOR( Text = "send" ),      ///< 묶자마자 보낼 줄에 세운다
        Count,                                  ///< 값이 아니다 — 열거자 수
    };

    /**
     * @class CrashReportStore
     * @brief 묶음 폴더(`<폴더>/crash_<세션>/`)를 가리키는 값입니다. 상태는 모두 디스크의 매니페스트에 있어 사본 여럿과 다른 프로세스가 같은 폴더를 봐도 된다.
     * @details 보고 프로세스(`App -crash-reporter=<폴더>`)는 엔진 없이 이 형식만으로 올린다. 게임 프로세스는 끝점을 받았을 때 전용 스레드에서 같은 일을 한다(`TelemetryUploadSubsystem`).
     */
    REFLECT( DevReflect )
    class SW_API CrashReportStore
    {
    public:
        REFLECT_BODY( DevReflect );

        /** @brief 묶음 하나의 요약 — 게임의 "보낼까요?" 창이 읽습니다. */
        struct Summary
        {
            string           _sessionID{};
            string           _folder{};
            string           _reason{};
            string           _buildID{};
            uint64           _crashTime{ 0 }; ///< 크래시 파일 시각(초)
            uint32           _attempts{ 0 };
            CrashReportState _state{ CrashReportState::Local };
        };

        /** @brief 크래시 파일(`crash_<세션>.<확장자>`)과 묶음 안 이름입니다. 컨텍스트 파일이 있어야 크래시로 친다. */
        struct CrashFileType
        {
            const utf8* _pExtension;
            const utf8* _pReportFileName;
        };

        static constexpr const utf8*   kFolderPrefix   = "crash_";
        static constexpr const utf8*   kDumpFileName   = "crash.dmp";
        static constexpr const utf8*   kLogFileName    = "last.log"; ///< 묶음이 담는 세션 로그
        static constexpr CrashFileType kArrCrashFile[] = {
            {            "txt",             "crash.txt"},
            {            "dmp",           kDumpFileName},
            {      "stack.txt",       "crash.stack.txt"},
            {"breadcrumbs.txt", "crash.breadcrumbs.txt"},
        };
        static constexpr uint32 kMaxAttempts = 3;  ///< 묶음 하나를 올려 보는 횟수 상한
        static constexpr uint32 kMaxReports  = 10; ///< 남겨 두는 묶음 수

        /** @brief 아무 폴더도 가리키지 않습니다. */
        CrashReportStore() = default;
        explicit CrashReportStore( const AbsolutePath& folder );

        const AbsolutePath& getFolder() const { return _folder; }
        /** @brief 세션 @p sessionID 의 묶음 폴더(`<폴더>/crash_<세션>`)입니다. */
        AbsolutePath makeReportFolderPath( string_view sessionID ) const;

        /** @brief 새 묶음이 동의 @p consent 에서 받는 상태입니다. */
        static CrashReportState getInitialState( CrashReportConsent consent );
        /**
         * @brief 이미 있는 묶음의 상태를 동의 @p consent 에 맞춥니다: `Local` 이면 기다리던 · 보낼 줄의 묶음이 기계 안으로 돌아오고(철회),
         *        `Send` 면 답을 기다리던 묶음이 보낼 줄에 선다(이미 `Local` 로 모인 묶음은 소급해 보내지 않는다).
         */
        void applyConsent( CrashReportConsent consent ) const;
        /** @brief 묶음을 `kMaxReports` 개까지만 남기고 오래된 것부터 지웁니다. */
        void enforceReportCap() const;
        /** @brief 묶음들의 요약(크래시 시각 순)입니다. */
        void collectReports( vector<Summary>& outListReport ) const;
        /** @brief 보낼 줄에 있고 시도가 남은 묶음 수입니다. */
        uint32 countPendingUploads() const;
        /**
         * @brief 보낼 줄의 묶음을 업로더로 올립니다. `Sent` 면 상태를 바꾸고 덤프를 지우며(매니페스트 · 작은 파일은 남긴다),
         *        실패(`Failed`)면 시도 수만 올리고, 보내지 않은 업로더(`Kept`)면 매니페스트를 건드리지 않습니다. 올린 수입니다.
         * @details 매니페스트의 파일 이름은 묶기가 쓰는 이름만, 묶음 폴더 안(링크를 푼 실제 경로)만 올립니다. 결과를 쓰기 전에 매니페스트를 다시 읽어,
         *          올리는 동안 동의를 거둬 보낼 줄에서 빠진 묶음은 그 상태를 덮어쓰지 않습니다.
         */
        uint32 uploadQueuedReports( IUploader<CrashReportPayload>& uploader ) const;

    private:
        /** @brief 묶음 폴더들(이름 `crash_*`)입니다. */
        void collectReportFolders( vector<AbsolutePath>& outListFolder ) const;
        /** @brief 묶음 하나를 올립니다(`uploadQueuedReports`). 받는 쪽이 받았고 그 사이 상태가 바뀌지 않았으면 true 입니다. */
        bool uploadReport( const AbsolutePath& reportFolder, IUploader<CrashReportPayload>& uploader ) const;
        /** @brief 답을 기다리던 묶음에 답합니다(보낸다 → 보낼 줄, 아니다 → Declined). 그 상태가 아니면 false 입니다. */
        FUNCTION( TestCallable )
        bool decide( string_view sessionID, bool bSend ) const;

    private:
        AbsolutePath _folder;
    };
} // namespace sw
