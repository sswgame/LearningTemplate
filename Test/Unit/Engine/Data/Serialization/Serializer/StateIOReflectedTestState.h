/**
 * @file StateIOReflectedTestState.h
 * @brief `StateIO::reflected` 단위 테스트(`TestStateIOReflected.cpp`)가 쓰는 리플렉션 상태 형식입니다 — 칸 형식마다 하나씩, 판과 패치 사슬, 손 본문 더하기.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/RateAccumulator.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/ReflectTypeName.h"
#include "Unit/Engine/Data/Reflection/ReflectionTestSamples.h"

namespace sw
{
    ENUM()
    enum class StateIOReflectedTestPhase : uint8
    {
        Idle,
        Running,
        Done,
    };

    /** @brief 상태 칸 안의 구조체 값입니다 — 안쪽 칸은 머리 없이 실리고 배치는 바깥 타입의 해시에 든다. */
    REFLECT()
    struct StateIOReflectedTestPart
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _count = 0;

        PROPERTY()
        float32 _weight = 1.0f;
    };

    /** @brief 칸 형식(정수 · 실수 벡터 · 글 · 이름 · 열거 · 구조체 · 구조체 시퀀스 · 값 시퀀스 · 비트필드)을 하나씩 든 상태입니다. 상태가 아닌 칸(`_tuning`)은 실리지 않는다. */
    REFLECT()
    struct StateIOReflectedTestState
    {
        REFLECT_BODY();
        SW_DECLARE_STATE_IO() { io.reflected( *this ); }

        PROPERTY( RuntimeState, Min = 0 )
        int32 _steps = 0;

        PROPERTY( RuntimeState )
        float3 _target{ 1.0f, 2.0f, 3.0f };
        PROPERTY( RuntimeState )
        int2 _cell{ 1, 1 };

        PROPERTY( RuntimeState )
        string _note = "idle";

        PROPERTY( RuntimeState )
        hashed_string _label{};

        PROPERTY( RuntimeState )
        StateIOReflectedTestPhase _phase = StateIOReflectedTestPhase::Idle;

        PROPERTY( RuntimeState )
        StateIOReflectedTestPart _part;

        PROPERTY( RuntimeState )
        vector<StateIOReflectedTestPart> _listPart;

        PROPERTY( RuntimeState )
        vector<int32> _listVisited;

        PROPERTY()
        float32 _tuning = 0.5f; ///< 저작 값 — 상태가 아니다

        PROPERTY( RuntimeState )
        uint8                  _bOpen    : 1;
        [[maybe_unused]] uint8 _reserved : 7;

        StateIOReflectedTestState()
            : _bOpen{ SW_FALSE }
            , _reserved{ 0 }
        {
        }
    };

    /**
     * @brief 내장 표(`ReflectBuiltins.xxx`)의 State 역할 · Layout 으로 실리는 칸을 하나씩 든 상태입니다 — num(float64 · uint64) · f32(quaternion) · i32(int2 시퀀스) ·
     *        손 처리기(hashed_string 시퀀스).
     */
    REFLECT()
    struct StateIOReflectedTestBuiltins
    {
        REFLECT_BODY();
        SW_DECLARE_STATE_IO() { io.reflected( *this ); }

        PROPERTY( RuntimeState )
        float64 _clock = 0.0;
        PROPERTY( RuntimeState )
        uint64 _ticket = 0;
        PROPERTY( RuntimeState )
        quaternion _facing{ 0.0f, 0.0f, 0.0f, 1.0f };
        PROPERTY( RuntimeState )
        vector<int2> _listCell;
        PROPERTY( RuntimeState )
        vector<hashed_string> _listTag;
    };

    /** @brief 싣지 못하는 칸(상태 코덱이 없는 값 형식 `REFLECT( Value )` — 오브젝트 핸들이 이 갈래다)을 가진 상태입니다 — 싣는 순간 멈춘다. */
    REFLECT()
    struct StateIOReflectedTestValueType
    {
        REFLECT_BODY();
        SW_DECLARE_STATE_IO() { io.reflected( *this ); }

        PROPERTY( RuntimeState )
        ValueTypeSubject _target;
    };

    /** @brief int2 칸 하나뿐인 상태입니다 — 성분마다 싣는 바이트가 손 함수(`StateIO::writeInt2`)와 같은지 본다. */
    REFLECT()
    struct StateIOReflectedTestCell
    {
        REFLECT_BODY();
        SW_DECLARE_STATE_IO() { io.reflected( *this ); }

        PROPERTY( RuntimeState )
        int2 _cell{ 0, 0 };
    };

    /** @brief 비트필드 깃발 아홉과 그 사이의 정수 칸 하나입니다 — 잇닿은 깃발은 한 바이트에 8 개까지 묶이고, 다른 칸이 끼면 묶음이 끊긴다. */
    REFLECT()
    struct StateIOReflectedTestFlags
    {
        REFLECT_BODY();
        SW_DECLARE_STATE_IO() { io.reflected( *this ); }

        PROPERTY( RuntimeState )
        uint8 _bA : 1;
        PROPERTY( RuntimeState )
        uint8 _bB : 1;
        PROPERTY( RuntimeState )
        uint8 _bC : 1;
        PROPERTY( RuntimeState )
        uint8 _bD : 1;
        PROPERTY( RuntimeState )
        uint8 _bE : 1;
        PROPERTY( RuntimeState )
        uint8 _bF : 1;
        PROPERTY( RuntimeState )
        uint8 _bG : 1;
        PROPERTY( RuntimeState )
        uint8 _bH : 1;
        PROPERTY( RuntimeState )
        uint8                  _bI        : 1;
        [[maybe_unused]] uint8 _reservedA : 7;

        PROPERTY( RuntimeState )
        int32 _between = 0;

        PROPERTY( RuntimeState )
        uint8                  _bJ        : 1;
        [[maybe_unused]] uint8 _reservedB : 7;

        StateIOReflectedTestFlags()
            : _bA{ SW_FALSE }
            , _bB{ SW_FALSE }
            , _bC{ SW_FALSE }
            , _bD{ SW_FALSE }
            , _bE{ SW_FALSE }
            , _bF{ SW_FALSE }
            , _bG{ SW_FALSE }
            , _bH{ SW_FALSE }
            , _bI{ SW_FALSE }
            , _reservedA{ 0 }
            , _bJ{ SW_FALSE }
            , _reservedB{ 0 }
        {
        }
    };

    /** @brief 판 1 인 상태입니다. 판 0 은 체력 하나(int16)였고 `FormatUpgradeStep::makeTypePatch` 가 올린다(테스트 .cpp). */
    REFLECT( Version = 1 )
    struct StateIOReflectedTestVersioned
    {
        REFLECT_BODY();
        SW_DECLARE_STATE_IO() { io.reflected( *this ); }

        PROPERTY( RuntimeState )
        int32 _health = 0;

        PROPERTY( RuntimeState )
        float32 _speed = 0.0f;
    };

    /** @brief 자기 상태 코덱(`serializeState`)을 가진 위층 값 형식입니다. 반사 형식이 아니다. 읽을 때 홀수를 거절한다. */
    struct StateIOReflectedTestTicket
    {
        uint32 _value = 0;

        void serializeState( StateIO& io )
        {
            io.value( _value );
            io.validate( _value % 2 == 0 );
        }
    };

    /** @brief 값 형식이 낸 상태 코덱으로 실리는 칸(Core 오버로드 셋, 위층 `serializeState` 하나, 그 시퀀스)을 든 상태입니다. */
    REFLECT()
    struct StateIOReflectedTestValues
    {
        REFLECT_BODY();
        SW_DECLARE_STATE_IO() { io.reflected( *this ); }

        PROPERTY( RuntimeState )
        Countdown _cooldown;
        PROPERTY( RuntimeState )
        RateAccumulator _arrival;
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random;
        PROPERTY( RuntimeState )
        StateIOReflectedTestTicket _ticket;
        PROPERTY( RuntimeState )
        vector<Countdown> _listCooldown;
    };

    /** @brief 칸을 모두 바로 선언한 상태입니다. `StateIOReflectedTestFlattened` 와 칸 이름 · 형식 · 순서가 같다. */
    REFLECT()
    struct StateIOReflectedTestFlat
    {
        REFLECT_BODY();
        SW_DECLARE_STATE_IO() { io.reflected( *this ); }

        PROPERTY( RuntimeState )
        int32 _steps = 0;
        PROPERTY( RuntimeState, Min = 0 )
        float32 _elapsed = 0.0f;
        PROPERTY( RuntimeState )
        vector<int32> _listMark;
        PROPERTY()
        float32 _reach = 1.0f;
        PROPERTY( RuntimeState )
        uint32 _hitCount = 0;
        PROPERTY( RuntimeState )
        uint32 _swingHitCount = 0;
        PROPERTY( RuntimeState )
        uint8 _bOpen : 1;
        PROPERTY( RuntimeState )
        uint8 _bActive : 1;
        PROPERTY( RuntimeState )
        uint8                  _bOut     : 1;
        [[maybe_unused]] uint8 _reserved : 5;

        StateIOReflectedTestFlat()
            : _bOpen{ SW_FALSE }
            , _bActive{ SW_FALSE }
            , _bOut{ SW_FALSE }
            , _reserved{ 0 }
        {
        }
    };

    /** @brief `StateIOReflectedTestFlat` 의 칸 다섯을 안쪽 구조체로 모아 펼친 상태입니다(`PROPERTY( Flatten )`). 흩어져 있던 칸은 `FlattenAfter` 가 옛 자리로 보낸다. */
    REFLECT()
    struct StateIOReflectedTestFlattened
    {
        REFLECT_BODY();
        SW_DECLARE_STATE_IO() { io.reflected( *this ); }

        REFLECT()
        struct Swing
        {
            REFLECT_BODY();

            PROPERTY( RuntimeState )
            vector<int32> _listMark;
            PROPERTY()
            float32 _reach = 1.0f;
            PROPERTY( RuntimeState, Min = 0, FlattenAfter = "_steps" )
            float32 _elapsed = 0.0f;
            PROPERTY( RuntimeState, FlattenAfter = "_hitCount" )
            uint32 _swingHitCount = 0;
            PROPERTY( RuntimeState, FlattenAfter = "_bOpen" )
            uint8                  _bActive  : 1;
            [[maybe_unused]] uint8 _reserved : 7;

            Swing()
                : _bActive{ SW_FALSE }
                , _reserved{ 0 }
            {
            }
        };

        PROPERTY( RuntimeState )
        int32 _steps = 0;
        PROPERTY( Flatten )
        Swing _swing;
        PROPERTY( RuntimeState )
        uint32 _hitCount = 0;
        PROPERTY( RuntimeState )
        uint8 _bOpen : 1;
        PROPERTY( RuntimeState )
        uint8                  _bOut     : 1;
        [[maybe_unused]] uint8 _reserved : 6;

        StateIOReflectedTestFlattened()
            : _bOpen{ SW_FALSE }
            , _bOut{ SW_FALSE }
            , _reserved{ 0 }
        {
        }
    };

    /** @brief 리플렉션 칸에 손 본문이 리플렉션 밖 값(`_handOnly`)과 칸 사이 검사를 더하는 상태입니다. */
    REFLECT()
    struct StateIOReflectedTestMixed
    {
        REFLECT_BODY();
        SW_DECLARE_STATE_IO()
        {
            io.reflected( *this );
            io.value( _handOnly );
            io.validate( _handOnly <= _limit );
        }

        PROPERTY( RuntimeState )
        int32 _limit = 10;

        int32 _handOnly = 0; ///< 리플렉션 밖 값 — 손 본문이 싣는다
    };
} // namespace sw
