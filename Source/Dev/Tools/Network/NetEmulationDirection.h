/**
 * @file NetEmulationDirection.h
 * @brief `net.emulation` 개발 명령의 방향입니다. 보내는 쪽(에디터 Multiplayer 창)과 받는 쪽(`NetEmulationSubsystem`)이 같은 글을 씁니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 회선 조건을 적용할 방향입니다. 대상 프로세스에서 본 방향이다 — 클라이언트의 Up 은 클라이언트 → 서버입니다. 글(`EnumNameCache::getEnumText`)이 명령의 낱말입니다. */
    ENUM()
    enum class NetEmulationDirection : uint8
    {
        Up   ENUMERATOR( Text = "up" ) = 0, ///< 보내는 쪽(`NetEmulationTransport::setDefaultConditions`)
        Down ENUMERATOR( Text = "down" ),   ///< 받는 쪽(`NetEmulationTransport::setIncomingConditions`)
        Both ENUMERATOR( Text = "both" ),
    };
} // namespace sw
