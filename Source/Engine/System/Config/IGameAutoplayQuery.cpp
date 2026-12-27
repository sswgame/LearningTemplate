#include "pch.h"

#include "Engine/System/Config/IGameAutoplayQuery.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"

namespace sw
{
    // 런타임 칸의 등록 — 구현(개발 구성의 `GameAutoplaySubsystem`)이 범위에 인터페이스로 건다. 게임 모듈(게임 모드)도 읽으므로 배포에서도 링크된다.
    SW_ENGINE_SUBSYSTEM_SLOT( IGameAutoplayQuery );
} // namespace sw
