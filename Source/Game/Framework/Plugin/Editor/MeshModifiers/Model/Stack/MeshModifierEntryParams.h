/**
 * @file MeshModifierEntryParams.h
 * @brief 스택 문서(`modifiers.json`)의 모디파이어 한 칸에서 공통 키를 읽는 리플렉션 구조체입니다(`JSONFields`).
 * @details `type` · `params` · `extra` 는 모디파이어 종류마다 모양이 달라 `MeshModifierStack` 이 손으로 읽는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Math/VectorMath.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /** @brief 모디파이어 한 칸의 이름 · 켬 · 기준 공간 · 기즈모입니다. 적지 않은 칸은 만든 모디파이어의 지금 값을 둔다(`JSONFields::overlayProperties`). */
    REFLECT()
    struct MeshModifierEntryParams
    {
        REFLECT_BODY();

        // 모디파이어 종류와 종류마다 다른 매개변수 · 덧붙임 객체는 스택이 종류를 고른 뒤 손으로 읽는다.
        PROPERTY( HandRead )
        string _type{};
        PROPERTY( HandRead )
        string _params{};
        PROPERTY( HandRead )
        string _extra{};

        PROPERTY()
        string _name{};
        PROPERTY()
        string _spaceReference{};
        PROPERTY()
        float3 _center{ 0.0f, 0.0f, 0.0f };
        PROPERTY()
        float3 _rotation{ 0.0f, 0.0f, 0.0f }; ///< X → Y → Z 순서의 오일러 각(도)
        PROPERTY( Max = 2 )
        uint32 _axis{ 1 }; ///< 주축 성분 번호(0 = X, 1 = Y, 2 = Z)
        PROPERTY()
        uint8 _bEnabled : 1;
        PROPERTY()
        uint8                  _bWorldSpace : 1;
        [[maybe_unused]] uint8 _reserved    : 6;

        MeshModifierEntryParams()
            : _bEnabled{ SW_TRUE }
            , _bWorldSpace{ SW_FALSE }
            , _reserved{ 0 }
        {
        }
    };
} // namespace sw::editor
