/**
 * @file StateHashTestComponent.h
 * @brief 상태 해시 단위 테스트(`TestSceneStateHash.cpp`)가 다는 컴포넌트입니다 — 상태 역할 칸(`RuntimeState`)의 형식마다 하나씩, 개발 구성만 코드젠하고 메뉴에 나오지 않는다.
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Time/Countdown.h"

#include "Engine/World/Object/Component/Component.h"

#include "Engine/World/Object/GameObject/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"
#include "Unit/Engine/Data/Reflection/ReflectionTestSamples.h"

namespace sw
{
    /** @brief 상태 칸 안의 구조체 값입니다 — 안쪽 칸도 해시에 접힌다. */
    REFLECT()
    struct StateHashTestPart
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _count = 0;

        PROPERTY()
        float32 _weight = 1.0f;
    };

    /** @brief 상태 칸의 형식(정수 · 실수 · 벡터 · 정수 좌표 · 글 · 이름 · 오브젝트 핸들 · 값 형식 · 비트필드 · 구조체 · 시퀀스)을 하나씩 든 컴포넌트입니다. 상태가 아닌 칸(`_tuning`)은 해시에 들지 않는다. */
    REFLECT( HideInMenu )
    struct StateHashTestComponent : public Component
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        int32 _steps = 0;

        PROPERTY( RuntimeState )
        float32 _timeLeft = 2.0f;

        PROPERTY( RuntimeState )
        float3 _target{ 1.0f, 2.0f, 3.0f };

        PROPERTY( RuntimeState )
        string _phase = "idle";

        PROPERTY( RuntimeState )
        int2 _cell{ 0, 0 }; ///< i32 Layout — 성분마다 접는다

        PROPERTY( RuntimeState )
        hashed_string _label{}; ///< 손 처리기 — 글자로 접는다

        PROPERTY( RuntimeState )
        GameObjectHandle _targetObject; ///< 값 형식 — 가리키는 오브젝트의 이름으로 접는다

        PROPERTY( RuntimeState )
        vector<GameObjectHandle> _listTargetObject;

        PROPERTY( RuntimeState )
        StateHashTestPart _part;

        PROPERTY( RuntimeState )
        ValueTypeSubject _value; ///< 값 형식 — 자기 `hashState` 로 접는다

        PROPERTY( RuntimeState )
        vector<ValueTypeSubject> _listValue;

        PROPERTY( RuntimeState )
        vector<int32> _listVisited;

        PROPERTY()
        float32 _tuning = 0.5f; ///< 저작 값 — 상태가 아니다

        PROPERTY( RuntimeState )
        uint8                  _bOpen    : 1;
        [[maybe_unused]] uint8 _reserved : 7;

        explicit StateHashTestComponent( GameObject& owner )
            : Component{ owner }
        , _bOpen{ SW_FALSE }
            , _reserved{ 0 }
        {
        }
    };

    /** @brief 상태 칸이 오브젝트 핸들 하나뿐인 컴포넌트입니다 — 컴포넌트 해시가 곧 핸들이 접힌 바이트라 기대값을 적어 둘 수 있다. */
    REFLECT( HideInMenu )
    struct StateHashHandleTestComponent : public Component
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        GameObjectHandle _targetObject;

        explicit StateHashHandleTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }
    };

    /** @brief 값 형식의 갈래(`ReflectValueType`)마다 상태 칸을 하나씩 든 컴포넌트입니다 — 접히는 바이트를 모두 적어 둘 수 있게 칸을 그만큼만 둔다. */
    REFLECT( HideInMenu )
    struct StateHashValueTypeTestComponent : public Component
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        int32 _steps = 0;

        PROPERTY( RuntimeState )
        TestTrailingCountEnum _pick = TestTrailingCountEnum::Alpha;

        PROPERTY( RuntimeState )
        ValueTypeSubject _value;

        PROPERTY( RuntimeState )
        Countdown _cooldown;

        PROPERTY( RuntimeState )
        vector<Countdown> _listCooldown;

        PROPERTY( RuntimeState )
        StateHashTestPart _part;

        explicit StateHashValueTypeTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }
    };
} // namespace sw
