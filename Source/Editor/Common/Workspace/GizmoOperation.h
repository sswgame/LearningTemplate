/**
 * @file GizmoOperation.h
 * @brief 씬 뷰 기즈모가 하는 조작(이동 · 회전 · 크기)입니다. 워크스페이스가 들고 툴바 · 단축키 · 기즈모 뷰모델이 읽습니다.
 * @details 언리얼 `UE::Widget::EWidgetMode`(Translate · Rotate · Scale), 유니티 Tool(Move · Rotate · Scale)과 같은 자리다. 감시 값 `Editor.GizmoOperation` 이 이름을 낸다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /** @brief 기즈모 조작입니다. 단축키 순환(Q · Space)은 `Count` 앞까지 차례로 돈다. */
    ENUM()
    enum class GizmoOperation : uint8
    {
        Translate = 0, ///< 이동(W)
        Rotate,        ///< 회전(E)
        Scale,         ///< 크기(R)
        Count
    };
} // namespace sw::editor
