#include "pch.h"

#include "Engine/System/Subsystem/LoggerSubsystem.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/Log/Backend/AsyncLogBackend.h"

#include "Engine/System/Subsystem/CommandLineSubsystem.h"

namespace sw
{
    LoggerSubsystem::LoggerSubsystem( const CommandLineSubsystem& commandLine )
        : _commandLine{ commandLine }
        , _logger{ nullptr }
    {
    }

    LoggerSubsystem::~LoggerSubsystem() = default;

    SubsystemInitResult LoggerSubsystem::initializeSubsystem()
    {
        if ( _logger == nullptr )
        {
            AbsolutePath logFilePath; // 비면 기본 폴더(Saved/Logs)다
            _commandLine.getCommandLine().overrideIfGiven( CommandLineArgument::LOG_FILE, logFilePath );
            _logger = make_unique<AsyncLogBackend>( logFilePath ); // 명령줄이 받을 때 절대로 올렸다(`CommandLineDiskPath`)
            _logger->initialize();
        }
        return SubsystemInitResult::Succeeded;
    }

    void LoggerSubsystem::shutdownSubsystem()
    {
        if ( _logger != nullptr )
            _logger->shutdown();
    }

    bool LoggerSubsystem::enableJSONLinesOutput()
    {
        return _logger != nullptr && _logger->enableJSONLinesOutput();
    }

    span<const utf8* const> LoggerSubsystem::getSubsystemDependencies() const
    {
        // 로그 파일이 명령줄로 정해진다. 이름 풀은 명령줄이 먼저 기댄다(CommandLineSubsystem).
        static constexpr const utf8* kArrDependency[] = { CommandLineSubsystem::kSubsystemName };
        return kArrDependency;
    }
} // namespace sw
