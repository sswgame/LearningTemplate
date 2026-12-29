#include "pch.h"

#include "Engine/Audio/Interface/IEngineAudio.h"
#include "Engine/Audio/Interface/ISoundPlayer.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"

// 오디오 창구의 서비스 칸 등록입니다 — 인터페이스 헤더에는 .cpp 가 없어 등록 줄을 한 TU 에 모은다(구현은 위 층에 있다).
namespace sw
{
    // 구현(`AudioSubsystem`)이 범위에 인터페이스로 건다. 호스트(엔진 루프)만 읽는다.
    SW_ENGINE_SUBSYSTEM_SLOT( IEngineAudio );
    // 구현(오디오 서비스의 `AudioSubsystem::SoundPlayer`)이 범위에 멤버로 건다. 게임 모듈도 읽는다(`GameSound`).
    SW_ENGINE_SUBSYSTEM_SLOT( ISoundPlayer );
} // namespace sw
