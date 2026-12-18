#include "pch.h"

#include "Dev/Engine/Behavior/ActionTraceSubsystem.h"

#include "Core/Base/Constants.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    /** @brief 범용 Action 추적을 켭니다(개발 명령 `action.trace`). 자동화 단계가 시작 값으로 되돌린다. */
    SW_TEST_GLOBAL_VARIABLE( bool, gv_actionTrace, false, "게임 동작(Action) 호출을 모두 기록한다 (개발 명령 action.trace 와 같다)" );

    ActionTraceSubsystem::ActionTraceSubsystem()
        : _mutex{}
        , _arrEntry{}
        , _count{ 0 }
        , _engineView{ *this }
    {
    }

    void ActionTraceSubsystem::resetGameInstanceState( GameInstanceBoundary boundary )
    {
        if ( boundary == GameInstanceBoundary::Starting )
            clear(); // 기록은 게임이 끝난 뒤에 읽는다
    }

    const utf8* ActionTraceSubsystem::findGameInstanceState() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _count == 0 ? nullptr : "action trace entries";
    }

    void ActionTraceSubsystem::setEnabled( bool bEnabled )
    {
        gv_actionTrace = bEnabled;
    }

    bool ActionTraceSubsystem::isEnabled() const
    {
        return gv_actionTrace;
    }

    void ActionTraceSubsystem::record( const ActionEntry& entry, const ActionContext& context, ActionResult result )
    {
        ScopedLock<mutex> lock{ _mutex };
        ActionTraceEntry& slot   = _arrEntry[_count % kCapacity];
        slot                     = ActionTraceEntry{};
        const string_view name   = entry._pName != nullptr ? string_view( entry._pName ) : string_view{};
        const size_t      length = name.size() < ActionTraceEntry::kNameCapacity - 1 ? name.size() : ActionTraceEntry::kNameCapacity - 1;
        for ( size_t index = 0; index < length; ++index )
        {
            slot._arrName[index] = name[index];
        }
        slot._sequence     = ++_count;
        slot._result       = result;
        slot._bJustStarted = context._bJustStarted;
        slot._bAborted     = context._bAborted;
    }

    void ActionTraceSubsystem::collect( vector<ActionTraceEntry>& outListEntry ) const
    {
        outListEntry.clear();
        ScopedLock<mutex> lock{ _mutex };
        const uint64      count = _count < kCapacity ? _count : kCapacity;
        for ( uint64 index = _count - count; index < _count; ++index )
        {
            outListEntry.push_back( _arrEntry[index % kCapacity] );
        }
    }

    void ActionTraceSubsystem::clear()
    {
        ScopedLock<mutex> lock{ _mutex };
        _count = 0;
    }
} // namespace sw

namespace sw
{
    namespace
    {
        struct ActionTraceSubsystemInternal
        {
            static constexpr uint32 kSectionLines = 24;  ///< 섹션 하나가 쓰는 줄의 상한
            static constexpr int32  kSectionOrder = 260; ///< HUD 섹션 순서(작을수록 위)

            /** @brief `action.trace on|off|clear` — 범용 Action 추적(HUD 섹션 `action`). */
            static DevCommandResult runTrace( const vector<string>& listArgument )
            {
                ActionTraceSubsystem& trace = engine::getSubsystem<ActionTraceSubsystem>();
                if ( listArgument[0] == "clear" )
                {
                    trace.clear();
                    return DevCommandReply::ok( "action.trace cleared" );
                }
                bool bEnabled = false;
                if ( StringUtil::tryParseBool( listArgument[0], bEnabled ) == false )
                    return DevCommandFailure::invalidArguments();
                trace.setEnabled( bEnabled );
                return DevCommandReply::ok( bEnabled ? "action.trace on" : "action.trace off" );
            }

            /** @brief HUD 섹션 `action` — 최근 동작 호출(늦은 것부터): 이름 · 결과 · 시작/중단. */
            static void writeSection( DebugHUDSectionWriter& writer )
            {
                const ActionTraceSubsystem& trace = engine::getSubsystem<ActionTraceSubsystem>();
                if ( trace.isEnabled() == false )
                {
                    writer.addLine( "trace", "off (action.trace on)" );
                    return;
                }
                vector<ActionTraceEntry> listEntry;
                trace.collect( listEntry );
                if ( listEntry.empty() )
                    writer.addLine( "trace", "on, no call yet" );
                uint32 lineCount = 0;
                for ( auto it = listEntry.rbegin(); it != listEntry.rend() && lineCount < kSectionLines; ++it, ++lineCount )
                {
                    StringBuilder<constant::buffer::kMax128> value;
                    value.appendFormat( "%# %#", it->_arrName, getEnumName( it->_result ) );
                    if ( it->_bAborted == SW_TRUE )
                        value.append( " (aborted)" );
                    else if ( it->_bJustStarted == SW_TRUE )
                        value.append( " (started)" );
                    fixed_string<constant::buffer::kMax32> label;
                    label.assignFormat( "#%#", it->_sequence );
                    writer.addLine( label, value.view() );
                }
            }
        };
    } // namespace

    SW_DEV_COMMAND( ActionTraceCommand, "action.trace", "action.trace on|off|clear",
                    "Record every game action call (dialogue, schedule, reward, behavior tree) for the action debugger (hud.print action)", &ActionTraceSubsystemInternal::runTrace );
    SW_DEBUG_HUD_SECTION( action, "action", "Action calls", ActionTraceSubsystemInternal::kSectionOrder, DebugHUDSectionFlag::kNone, &ActionTraceSubsystemInternal::writeSection );
} // namespace sw

namespace sw
{
    // 추적은 개발 도구가 들고, 엔진 창구 칸(`IActionCallObserver` — 정의는 ActionRegistry.cpp)에 엔진이 보는 면을 건다. 배포 구성은 이 줄이 없어 칸이 빈다.
    SW_ENGINE_SUBSYSTEM_SLOT( ActionTraceSubsystem );
    SW_ENGINE_SUBSYSTEM( ActionTraceSubsystem, Shared, []( engine::EngineSubsystemFactoryScope& scope, engine::EngineSubsystemBuild& build )
    {
        (void)build;
        ActionTraceSubsystem& trace    = scope.emplaceSubsystem<ActionTraceSubsystem>();
        const bool            bExposed = scope.exposeMember<IActionCallObserver>( trace, trace.getEngineView() );
        SW_ASSERT( bExposed );
        (void)bExposed;
    } );
} // namespace sw
