/**
 * @file Engine/CoreSubsystems/CrashHandlerSubsystem.h
 * @brief 크래시 핸들러를 설치하고 크래시 리포트에 함께 나갈 빌드 값(빌드 · 플랫폼 · 빌드 id · 실행 파일의 심볼 열쇠)을 적습니다. 명령줄이 크래시 보고 프로세스인지도 판정합니다.
 * @details 처리기(`CrashHandler`)를 이 서브시스템이 들고 설치한다 — 문맥 값 · 빵부스러기를 남기는 쪽은 `getHandler` 로 받는다. 보고 폴더는 로그 폴더다
 *          (사용자가 폴더 하나만 보내면 되도록 — 로거가 크래시 모듈을 부르지 않고 이 서브시스템이 로거에 묻는다).
 *          로거 다음에 서므로 이후 어디서 죽든 콜 스택이 남는다. 크래시 보고 프로세스(`-crash-reporter=<폴더>`)면 핸들러를 세우지 않고 그 사실만 적는다.
 *          핸들러를 세우면 그 프로세스가 죽을 때 보고 프로세스를 또 띄운다(재귀). 호스트는 이 범위가 선 뒤 `isCrashReporterProcess` 을 보고 엔진을 세우지 않는다.
 *          명령줄이 없는 실행 파일(도구 — 자기 인자를 스스로 읽는다)은 판정 없이 설치만 한다. 핸들러는 소멸자에서 뗀다(범위의 마지막 해제까지 콜 스택을 남긴다).
 *          콘텐츠 루트 · 게임 선택은 엔진을 세우는 호스트의 일이라 `ContentRootSubsystem` 이 따로 한다.
 */
#pragma once
#include "Core/Diagnostics/CrashHandler.h"
#include "Core/Foundation/Macros.h"
#include "Core/Subsystem/Subsystem.h"

namespace sw
{
    class CommandLineSubsystem;

    /** @class CrashHandlerSubsystem @brief 크래시 핸들러 서브시스템입니다. */
    class SW_API CrashHandlerSubsystem final : public Subsystem
    {
    public:
        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        static constexpr const utf8* kSubsystemName = "CrashHandler";

        /** @brief @p pCommandLine 은 같은 범위의 것이다(이것보다 먼저 선다). nullptr 이면 크래시 보고 프로세스를 판정하지 않는다(도구). */
        explicit CrashHandlerSubsystem( const CommandLineSubsystem* pCommandLine );
        /** @brief 처리기를 뗍니다(설치했으면). */
        ~CrashHandlerSubsystem() override;

        CrashHandlerSubsystem( const CrashHandlerSubsystem& )            = delete;
        CrashHandlerSubsystem& operator=( const CrashHandlerSubsystem& ) = delete;

        SubsystemInitResult initializeSubsystem() override;
        void                shutdownSubsystem() override {}
        const utf8*         getSubsystemName() const override { return kSubsystemName; }
        /** @brief 로거 뒤(보고 폴더가 로그 폴더다), 명령줄이 있으면 그 뒤에도 선다. */
        span<const utf8* const> getSubsystemDependencies() const override;

        /** @brief 명령줄이 크래시 보고 프로세스(`-crash-reporter=<폴더>`)였으면 true 입니다 — 핸들러를 세우지 않았다. */
        bool isCrashReporterProcess() const { return _bCrashReporterProcess; }
        /** @brief 이 범위의 크래시 처리기입니다(크래시 보고 프로세스면 설치되지 않은 채다). */
        CrashHandler& getHandler() { return _handler; }
        /**
         * @brief 문맥의 `BuildID` 를 지금 올라온 모듈까지 접은 값(`ModuleRegistrationHostSubsystem::findThisBuildID`)으로 다시 적습니다.
         * @details 모듈 등록 · 내림(`engine::registerModuleTypes` · `unregisterModuleTypes`)이 텔레메트리(`TelemetrySubsystem::refreshBuildID`)와 함께 부른다. 기동 때는 모듈이 아직 없어,
         *          모듈을 DLL 로 올리는 개발 구성에서는 첫 모듈이 오르기 전의 값이 리플레이 머리와 다르다.
         */
        void refreshBuildID();

    private:
        const CommandLineSubsystem* _pCommandLine;
        CrashHandler                _handler;
        uint8                       _bCrashReporterProcess : 1; ///< 명령줄이 크래시 보고 프로세스였다
    };
} // namespace sw
