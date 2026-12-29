/**
 * @file LinuxWindowBackend.h
 * @brief 리눅스 창 계층(X11 · Wayland)의 종류입니다. 고르는 환경 변수는 `GenericWindow::tryReadLinuxWindowBackend` 가 읽는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 리눅스에서 고른 창 계층입니다. */
    ENUM()
    enum class LinuxWindowBackend : uint8
    {
        X11 = 0,
        Wayland,
    };
} // namespace sw
