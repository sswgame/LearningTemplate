/**
 * @file ScheduleSimulationDevCommands.cpp
 * @brief `ScheduleSimulation` 의 개발 명령입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/Subsystem.h"

#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"
#include "Dev/Game/Character/AI/Schedule/ScheduleDebugText.h"

#include "Engine/Base/Module/ModuleSubsystemRegistrar.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"
#include "Game/Framework/Runtime/Base/Random/GameRandom.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleActivityRegistry.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleCatalog.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleSaveState.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleSimulation.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <mutex>

namespace sw
{
    namespace
    {
        struct ScheduleTraceCommandDevInternal
        {
            /**
             * @brief `schedule.trace <npc id | *>`: 살아 있는 일정 시스템마다 그 NPC 의 "왜 여기 있나" 와 오늘 시간표를 답합니다(개발 명령 — 배포본에는 등록되지 않는다).
             * @details 예전에는 테스트용 변수(`-gv_scheduleTrace`)를 일정 시스템이 틱마다 읽었다. 묻는 쪽이 부르는 명령으로 바꿔 런타임 틱에서 개발 분기를 뺐다.
             *          시작부터 찍으려면 `-gv_devConsoleExec=schedule.trace *`.
             */
            static DevCommandResult runTrace( const vector<string>& listArgument )
            {
                string reply;
                if ( listArgument.size() != 1 )
                    return DevCommandFailure::invalidArguments();
                const string&                     request = listArgument[0];
                const bool                        bAll    = request == "*";
                vector<const ScheduleSimulation*> listSystem;
                ScheduleSimulation::collectLiveSystems( listSystem );
                string text;
                for ( const ScheduleSimulation* pSystem : listSystem )
                {
                    for ( int32 npcIndex = 0; npcIndex < pSystem->getNPCCount(); ++npcIndex )
                    {
                        if ( bAll == false && pSystem->getNPCID( npcIndex ) != hashed_string( request ) )
                            continue;
                        ScheduleDebugText::describeNPC( *pSystem, npcIndex, text );
                        reply += text;
                        ScheduleDebugText::describeTimeline( *pSystem, npcIndex, text );
                        reply += text;
                    }
                }
                if ( reply.empty() )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "no live schedule NPC matches '%#'", request );
                    reply = string( replyBuilder.view() );
                }
                return DevCommandReply::ok( reply );
            }
        };
    } // namespace

    SW_DEV_COMMAND( ScheduleTrace, "schedule.trace", "schedule.trace <npc id | *>", "Reply the why-am-I-here trace and today's timeline of this schedule NPC (* = all)",
                    &ScheduleTraceCommandDevInternal::runTrace );
} // namespace sw
