/**
 * @file CrashReportSubsystem.h
 * @brief 크래시 보고 — 다음 실행이 지난 크래시의 파일(미니덤프 · 컨텍스트 · 스택 · 빵부스러기 · 그 세션의 로그)을 묶음 폴더 하나로 모으고, 동의에 따라
 *        두거나 · 묻거나 · 보고 프로세스(`App -crash-reporter=<폴더>`)에 넘겨 올립니다.
 * @details 참고: 언리얼 CrashReportClient(별도 프로세스가 덤프 · 로그 · 컨텍스트를 묶어 "보내기?" 를 묻고 올린다), Sentry · Backtrace(미니덤프 업로드 ·
 *          빵부스러기 · 빌드 id 로 심볼 매칭). 크래시 순간에는 아무것도 보내지 않습니다 — 죽어 가는 프로세스는 할당 없이 파일만 씁니다(`CrashHandler`).
 *          기본은 기계 안에만(`telemetry.crashReports` = `local`) — 묶음은 만들지만 보내지 않습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Base/Subsystem/EngineSubsystemHost.h"
#include "Engine/Diagnostics/Telemetry/ConsentSettingListener.h"
#include "Engine/Diagnostics/Telemetry/CrashReportStore.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class UserSettingsSubsystem;

    /**
     * @class CrashReportSubsystem
     * @brief 엔진 서비스입니다(`GameInstanceSubsystem::findSubsystem<CrashReportSubsystem>()`). 클라이언트는 `CrashReportStartupSubsystem`, 전용 서버는 `ServerApp` 이 세우고 지난 크래시를 묶습니다.
     * @details 묶음 `<보고 폴더>/crash_<세션>/`: `crash.dmp` · `crash.txt`(컨텍스트 — 사유 · 주소 · 백엔드 · GPU · 빌드 id) · `crash.stack.txt` ·
     *          `crash.breadcrumbs.txt`(최근 사건) · `last.log`(그 세션의 로그, 끝 `kMaxLogBytes`) · `manifest.json`(세션 · 상태 · 사유 · 빌드 id · 시스템 정보 · 파일 목록).
     *          원래 크래시 파일은 묶음으로 옮기고(다시 묶지 않는다), 로그는 복사합니다. 묶은 뒤의 일(보관 개수 · 동의 적용 · 목록 · 올리기)은 묶음 폴더 `CrashReportStore` 가 합니다.
     */
    REFLECT( DevReflect )
    class SW_API CrashReportSubsystem : public Subsystem
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 서브시스템 이름입니다. 초기화 · 종료할 것이 없고 수명(서비스 범위 — 엔진 범위보다 먼저 서고 나중에 사라진다)만 컬렉션이 정한다. */
        SW_SUBSYSTEM_NAME( "CrashReport", MemoryTag::EngineMisc );

        static constexpr const utf8* kConsentSettingID = "telemetry.crashReports";
        /** @brief 보고 프로세스를 띄우는 명령줄 키입니다 — `ArgumentList.xxx` 의 CRASH_REPORTER 철자(`-crash-reporter=<폴더>`). */
        static constexpr const utf8* kReporterArgument = "-crash-reporter";
        static constexpr uint64      kMaxLogBytes      = uint64{ 512 } * 1024u;

        CrashReportSubsystem();
        ~CrashReportSubsystem() override;
        CrashReportSubsystem( const CrashReportSubsystem& )            = delete;
        CrashReportSubsystem& operator=( const CrashReportSubsystem& ) = delete;

        /**
         * @brief 크래시 파일 폴더(`CrashHandler::getReportFolder` — 로그 폴더), 묶음 폴더, 지금 세션 id 를 정합니다. 지금 세션의 파일은 묶지 않습니다(살아 있다).
         */
        void initialize( const AbsolutePath& crashFolder, const AbsolutePath& reportsFolder, string_view currentSessionID );
        void shutdown();

        /** @brief 동의를 정하고 이미 있는 묶음의 상태에 적용합니다(`CrashReportStore::applyConsent`). */
        void setConsent( CrashReportConsent consent );
        /** @brief 사용자 설정 `kConsentSettingID` 를 동의로 씁니다 — 지금 값을 읽고, 적용 · 되돌리기 · 로드 통보마다 다시 읽습니다. */
        void linkConsentSetting( UserSettingsSubsystem& settings ) { _consentSettingListener.link( settings ); }

        /** @brief 지난 실행의 크래시를 묶습니다(원본은 매니페스트를 쓴 뒤에 지운다). 새로 만든 묶음 수입니다. */
        uint32 collectNewCrashes();
        /**
         * @brief 보고 프로세스로 띄울 실행 파일입니다(`kReporterArgument` 를 알아듣는 것, App). 비면(기본) 띄우지 않습니다. 테스트 실행 파일 같은
         *        다른 호스트가 자기를 보고 프로세스로 다시 띄우지 않게, 띄울 쪽(Engine)이 정합니다.
         */
        void setReporterExecutable( const AbsolutePath& executablePath ) { _reporterExecutable = executablePath; }
        /** @brief 보낼 것이 있고 보고 실행 파일이 정해져 있으면 보고 프로세스(`<실행 파일> -crash-reporter="<묶음 폴더>"`)를 기다리지 않고 띄웁니다. 띄웠으면 true 입니다. */
        bool launchReporterProcess() const;
        /** @brief 묶음 폴더입니다(`initialize` 전이면 아무 폴더도 가리키지 않는다). */
        const CrashReportStore& getStore() const { return _store; }

        /** @brief 설정 값(`local` · `ask` · `send`)을 읽습니다. 모르는 값이면 false 입니다. */
        [[nodiscard]] static bool parseCrashReportConsent( string_view text, CrashReportConsent& outConsent );

        static const utf8* toString( CrashReportConsent consent );

    private:
        /** @brief 세션 하나의 크래시 파일 · 로그를 묶음 폴더로 모으고 매니페스트를 씁니다. 새로 묶었으면 true 입니다. */
        [[nodiscard]] bool createReportFolder( string_view sessionID, const AbsolutePath& contextPath );

    private:
        AbsolutePath                               _crashFolder;
        CrashReportStore                           _store;
        string                                     _currentSessionID;
        AbsolutePath                               _reporterExecutable;
        ConsentSettingListener<CrashReportConsent> _consentSettingListener; ///< 동의 설정 `kConsentSettingID` → `setConsent`(`linkConsentSetting` ~ `shutdown`)
        PROPERTY( NoSave )
        CrashReportConsent _consent;
        uint8              _bInitialized;

        SW_SUBSYSTEM_SLOT( CrashReportSubsystem, Required, GameVisible );
    };

    /**
     * @class CrashReportStartupSubsystem
     * @brief 클라이언트 기동에서 지난 크래시를 묶는 기동 단계 엔진 서브시스템입니다. 묶음 폴더 · 동의 연결 · 보고 프로세스를 세우고, 종료 때 동의 구독을 뗍니다.
     * @details 텔레메트리(`TelemetrySubsystem`)와 따로 선다. 한 서브시스템의 시동에 묶여 있으면 텔레메트리가 서지 못할 때 크래시도 묶이지 않는다.
     *          의존은 동의 설정(`UserSettingsSubsystem`) 하나다. 크래시 서비스 · 크래시 핸들러는 서비스 범위라 먼저 서고 늦게 사라진다.
     *          전용 서버는 운영 설정의 동의로 따로 세운다(`ServerApp::collectPreviousCrashes`). 언리얼도 크래시 보고 클라이언트를 분석(`FEngineAnalytics`)과 따로 띄운다.
     */
    REFLECT( DevReflect )
    class SW_API CrashReportStartupSubsystem final : public Subsystem
    {
    public:
        REFLECT_BODY( DevReflect );
        SW_SUBSYSTEM_NAME( "CrashReportStartup", MemoryTag::EngineMisc );
        SW_SUBSYSTEM_SLOT( CrashReportStartupSubsystem, Optional, ScopeOnly );
        static constexpr SubsystemHostMask kSubsystemHost = EngineSubsystemHost::kClient; ///< 동의가 플레이어 설정이다

        SubsystemInitResult     initializeSubsystem() override;
        void                    shutdownSubsystem() override;
        span<const utf8* const> getSubsystemDependencies() const override;

    private:
        /**
         * @brief 클라이언트 시동 본문입니다. @p crashFolder 옆 `constant::path::kOutputFolders._pCrashes` 을 묶음 폴더로 세우고, 동의를 @p settings 에 묶고,
         *        지난 크래시를 묶고, 보낼 것이 있으면 @p reporterExecutable 로 보고 프로세스를 띄웁니다(비면 띄우지 않는다).
         * @return 새로 묶은 수입니다. @p crashFolder 가 비면(크래시 파일을 쓰지 않는 실행) 아무것도 하지 않고 0 이다.
         */
        FUNCTION( TestCallable )
        static uint32 start( CrashReportSubsystem& crashReports, UserSettingsSubsystem& settings, const AbsolutePath& crashFolder, const AbsolutePath& reporterExecutable );
    };
} // namespace sw
