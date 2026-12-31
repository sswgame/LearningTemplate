/**
 * @file LogDevCommands.cpp
 * @brief 로그의 개발 명령 `log.level [<level>]` 입니다 — 실행을 멈추지 않고 런타임 상세도(`Logger::setRuntimeVerbosity`)를 바꿉니다(언리얼 콘솔 `Log <범주> <수준>` 자리).
 * @details shortcut: 상세도는 프로세스에 하나다(언리얼은 범주마다 따로다). 한 영역의 Trace 만 켜야 할 만큼 줄이 많아지면 `Logger::shouldLog` 가 줄의 id 영역을 받게 넓힌다.
 */
#include "pch.h"

#include "Core/Container/EnumArray.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"

namespace sw
{
    /**
     * @class LogLevelOverrideSubsystem
     * @brief `log.level` 이 바꾸기 전의 상세도를 듭니다. 자동화 단계 사이의 되돌리기(`Subsystem::resetToolState`)와 종료가 그 값으로 돌린다.
     * @details 값의 주인은 `Logger` 하나라 `ToolState<LogLevel>` 로 사본을 두지 않는다.
     */
    class LogLevelOverrideSubsystem final : public Subsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "LogLevelOverride", MemoryTag::EngineMisc );

        LogLevelOverrideSubsystem()
            : _override{ *this }
        {
        }

        void shutdownSubsystem() override { resetToolState(); }

        /** @brief 상세도를 @p level 로 바꿉니다. */
        void setLevel( LogLevel level ) { _override.set( level ); }

    private:
        class Override final : public ToolStateSlot
        {
        public:
            explicit Override( Subsystem& owner )
                : _startLevel{}
            {
                registerOwner( owner );
            }

            void set( LogLevel level )
            {
                if ( _startLevel.has_value() == false )
                    _startLevel = Logger::getRuntimeVerbosity();
                Logger::setRuntimeVerbosity( level );
            }

        private:
            void resetToStart() override
            {
                if ( _startLevel.has_value() )
                    Logger::setRuntimeVerbosity( *_startLevel );
                _startLevel.reset();
            }

        private:
            optional<LogLevel> _startLevel; ///< 명령이 처음 바꾸기 전의 값. 바꾼 적이 없으면 비어 있다
        };

    private:
        Override _override;

        SW_SUBSYSTEM_SLOT( LogLevelOverrideSubsystem, Required, HostOnly );
    };

    namespace
    {
        struct LogDevCommandsInternal
        {
            /** @brief 이 빌드에 컴파일된 가장 자세한 수준입니다. 그 위로 올려도 줄이 늘지 않는다. */
            static constexpr LogLevel kMostVerboseLevel = static_cast<LogLevel>( SW_LOG_COMPILED_VERBOSITY );

            /** @brief 수준 이름(`Error` · `Warning` · `Info` · `Trace`, 대소문자 무관)을 읽습니다. */
            static optional<LogLevel> parseLevel( string_view text )
            {
                const string lowered = StringUtil::toLower( text );
                for ( const LogLevel level : EnumRange<LogLevel>{} )
                {
                    if ( lowered == StringUtil::toLower( ParsedLogLine::getLevelLabel( level ) ) )
                        return level;
                }
                return nullopt;
            }

            static DevCommandResult runLevel( const vector<string>& listArgument )
            {
                if ( listArgument.empty() == false )
                {
                    // 이 빌드에 없는 수준은 거절한다 — 받아 놓고 아무 줄도 늘지 않는 답을 하지 않는다.
                    const optional<LogLevel> level = parseLevel( listArgument[0] );
                    if ( level.has_value() == false )
                        return DevCommandFailure::invalidArguments();
                    if ( *level > kMostVerboseLevel )
                    {
                        return DevCommandFailure::makeFormat( "log.level: %# lines are not compiled into this build (most verbose is %#)", ParsedLogLine::getLevelLabel( *level ),
                                                              ParsedLogLine::getLevelLabel( kMostVerboseLevel ) );
                    }
                    engine::EngineScopeUtil::getSubsystem<LogLevelOverrideSubsystem>().setLevel( *level );
                }
                return DevCommandReply::okFormat( "log level = %#", ParsedLogLine::getLevelLabel( Logger::getRuntimeVerbosity() ) );
            }
        };
    } // namespace

    SW_ENGINE_SUBSYSTEM( LogLevelOverrideSubsystem, Shared, engine::kDefaultSubsystemFactory );
    SW_DEV_COMMAND( LogLevel, "log.level", "log.level [<error|warning|info|trace>]", "Show or set the most verbose log level that is written", &LogDevCommandsInternal::runLevel );
} // namespace sw
