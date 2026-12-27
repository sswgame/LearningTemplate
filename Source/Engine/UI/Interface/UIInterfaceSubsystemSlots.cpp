#include "pch.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/UI/Interface/IEngineUI.h"
#include "Engine/UI/Interface/IPlayerNotificationSink.h"
#include "Engine/UI/Interface/ISubtitleSink.h"
#include "Engine/UI/Interface/IUILayerVisibility.h"

// UI 창구의 서비스 칸 등록입니다 — 인터페이스 헤더에는 .cpp 가 없어 등록 줄을 한 TU 에 모은다(구현은 위 층에 있다).
namespace sw
{
    // 구현(`UISubsystem`)이 범위에 인터페이스로 건다. 호스트(게임 호스트 루프)도 읽는다.
    SW_ENGINE_SUBSYSTEM_SLOT( IEngineUI );
    // 구현(`UINotificationSubsystem`)이 범위에 인터페이스로 건다. 게임 모듈도 읽는다.
    SW_ENGINE_SUBSYSTEM_SLOT( IPlayerNotificationSink );
    // 구현(`UISubtitleSubsystem`)이 범위에 인터페이스로 건다. 게임 모듈도 읽는다.
    SW_ENGINE_SUBSYSTEM_SLOT( ISubtitleSink );
    // 구현(`UISubsystem`)이 범위에 인터페이스로 건다. 게임 모듈도 읽는다.
    SW_ENGINE_SUBSYSTEM_SLOT( IUILayerVisibility );
} // namespace sw
