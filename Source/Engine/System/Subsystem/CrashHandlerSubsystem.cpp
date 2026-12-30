#include "pch.h"

#include "Engine/System/Subsystem/CrashHandlerSubsystem.h"

#include "Core/Base/BuildConfig.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Diagnostics/CrashHandler.h"
#include "Core/Log/Logger.h"
#include "Core/Module/ModuleBuildID.h"

#include "Engine/Base/Module/ModuleRegistrationHostSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/System/Subsystem/CommandLineSubsystem.h"
#include "Engine/System/Subsystem/LoggerSubsystem.h"

namespace sw
{
    CrashHandlerSubsystem::CrashHandlerSubsystem( const CommandLineSubsystem* pCommandLine )
        : _pCommandLine{ pCommandLine }
        , _handler{}
        , _bCrashReporterProcess{ SW_FALSE }
    {
    }

    CrashHandlerSubsystem::~CrashHandlerSubsystem() = default; // 처리기가 소멸자에서 스스로 뗀다

    SubsystemInitResult CrashHandlerSubsystem::initializeSubsystem()
    {
        if ( _pCommandLine != nullptr )
        {
            _bCrashReporterProcess = _pCommandLine->getCommandLine().isTextGiven( CommandLineArgument::CRASH_REPORTER );
            if ( _bCrashReporterProcess )
                return SubsystemInitResult::Succeeded;
        }

        // 덤프 · 리포트는 로그 폴더에 둔다 — 사용자가 폴더 하나만 보내면 되도록. 로그가 고정 이름 파일(`-log-file`)이면 다음 실행의 보고 묶음이
        // 그 파일을 찾도록 문맥에 적는다(기본 로그는 세션 접미사로 찾는다 — `CrashContextKeys::_pLogFile`).
        _handler.setReportFolder( Logger::getGlobalBackend()->getLogFolderPath() );
        string     fixedLogFile;
        const bool bLogFileGiven = _pCommandLine != nullptr && _pCommandLine->getCommandLine().readText( CommandLineArgument::LOG_FILE, fixedLogFile );
        if ( bLogFileGiven )
            _handler.setContextValue( &CrashContextKeys::_pLogFile, fixedLogFile );
        _handler.install();

        // 크래시 리포트에 함께 나갈 값들이다. 덤프만으로는 알 수 없는 것들이다. 게임은 콘텐츠 루트 단계가, 백엔드는 RHI 단계가 덧붙인다.
        _handler.setContextValue( &CrashContextKeys::_pBuild, build::kConfigName );
        _handler.setContextValue( &CrashContextKeys::_pPlatform, build::kPlatformName );
        // 호스트 코드 이미지(실행 파일, Windows 는 부트스트랩이 올린 `<이름>Main.dll`)의 심볼 서버 열쇠. 덤프가 없는 리눅스 · 안드로이드 보고는 이것으로 심볼을 찾는다(덤프의 모듈 목록에도 같은 값이 있다).
        _handler.setContextValue( &CrashContextKeys::_pSymbolKey, ModuleBuildID::find( nullptr )._id );
        refreshBuildID();
        return SubsystemInitResult::Succeeded;
    }

    void CrashHandlerSubsystem::refreshBuildID()
    {
        _handler.setContextValue( &CrashContextKeys::_pBuildID, ModuleRegistrationHostSubsystem::findThisBuildIDText() );
    }

    span<const utf8* const> CrashHandlerSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrAfterCommandLine[] = { CommandLineSubsystem::kSubsystemName, LoggerSubsystem::kSubsystemName };
        static constexpr const utf8* kArrAfterLogger[]      = { LoggerSubsystem::kSubsystemName };
        if ( _pCommandLine != nullptr )
            return kArrAfterCommandLine;
        return kArrAfterLogger;
    }

    // 이 서브시스템이 든 크래시 처리기의 서브시스템 칸(문맥 값 · 빵부스러기 · 행 보고). 게임도 빵부스러기를 남긴다.
    SW_ENGINE_SUBSYSTEM_SLOT( CrashHandler );
} // namespace sw
