/**
 * @file NetLimitSettings.h
 * @brief 게임 세션의 방어용 상한입니다 — 깨졌거나 조작된 상대가 메모리 · 시간을 쓰지 못하게 막는 값이고 콘텐츠의 크기를 정하는 값이 아닙니다.
 * @details 값은 서버 설정(`ServerConfig::_netLimit`, 배포한 서버도 디스크에서 읽는다)이 덮고, 접속한 클라이언트는 서버의 값을 받아 쓴다(`NetSessionLimitMessage`).
 *          그래서 두 쪽의 파일을 맞출 일이 없다. 선언의 초기값은 서버 설정이 적지 않은 칸과 세션 밖(리슨 호스트 · 하니스 · 접속 전)의 값이다.
 *          읽는 창구는 `NetSessionSubsystem::getLimits()` 하나다. 상한을 더할 때는 여기 칸 하나만 적는다 — 설정 읽기 · 범위 검사 · 전달은 리플렉션이 한다.
 *          와이어 개수 칸의 폭(`MaxCount`)은 설정이 오를 수 있는 끝(`kMax…Limit`)으로 적는다. 폭을 바꾸면 형식이 달라지므로 코드에 둔다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 게임 세션의 방어용 상한 전체입니다. 접속 때 서버가 클라이언트에 보내는 메시지의 본문이기도 하다. */
    REFLECT()
    struct SW_API NetLimitSettings
    {
        REFLECT_BODY();

        static constexpr int32 kMinObjectStateLimit  = 1024;             ///< `_maxObjectStateBytes` 의 하한. 비신뢰 메시지 하나의 크기라, 거기 실린 상태는 늘 상한 안이다
        static constexpr int32 kMaxObjectStateLimit  = 60 * 1024;        ///< `_maxObjectStateBytes` 의 상한. 신뢰 메시지 하나(64 KB)에 머리와 함께 든다. 와이어의 개수 칸 폭도 이것이 정한다
        static constexpr int32 kMinSplitStateLimit   = 64 * 1024;        ///< `_maxSplitStateBytes` 의 하한. 조각 하나(`kMaxObjectStateLimit`)보다 커야 나눠 보내는 길이 통째보다 좁지 않다
        static constexpr int32 kMaxSplitStateLimit   = 64 * 1024 * 1024; ///< `_maxSplitStateBytes` 의 상한. 상태 하나가 비트 스트림 하나(`ReadLimits::kMaxBitStreamByteCount`) 안에 든다
        static constexpr int32 kMaxTurnActionLimit   = 60 * 1024;        ///< `_maxTurnActionBytes` 의 상한. 행동과 머리가 신뢰 메시지 하나(64 KB)에 든다. 와이어의 개수 칸 폭이다
        static constexpr int32 kMaxCallTextLimit     = 1024;             ///< `_maxCallTextBytes` 의 상한. 와이어의 개수 칸 폭이다
        static constexpr int32 kMaxCallArgumentLimit = 16;               ///< `_maxCallArguments` 의 상한. 와이어의 개수 칸 폭이다
        static_assert( kMinSplitStateLimit > kMaxObjectStateLimit, "a split state must never be limited below one piece" );

        PROPERTY( Min = NetLimitSettings::kMinObjectStateLimit, Max = NetLimitSettings::kMaxObjectStateLimit, Tooltip = "Largest state of one replicated object in bytes, also the piece size of a rollback match state. Senders refuse and receivers reject larger ones" )
        int32 _maxObjectStateBytes{ 16 * 1024 };
        PROPERTY( Min = NetLimitSettings::kMinSplitStateLimit, Max = NetLimitSettings::kMaxSplitStateLimit, Tooltip = "Largest state sent in pieces in bytes (match state, seat record, destruction snapshot, housing plot, rollback state). Only guards receiver memory against a broken size - raise it when content outgrows it" )
        int32 _maxSplitStateBytes{ 4 * 1024 * 1024 };
        PROPERTY( Min = 1, Max = NetLimitSettings::kMaxTurnActionLimit, Tooltip = "Largest single action of a turn relay room in bytes" )
        int32 _maxTurnActionBytes{ 8 * 1024 };
        PROPERTY( Min = 1, Max = NetLimitSettings::kMaxCallTextLimit, Tooltip = "Largest text argument of a remote call in bytes" )
        int32 _maxCallTextBytes{ 256 };
        PROPERTY( Min = 1, Max = NetLimitSettings::kMaxCallArgumentLimit, Tooltip = "Most arguments one remote call may carry" )
        int32 _maxCallArguments{ 8 };
        PROPERTY( Min = 1, Max = 65536, Tooltip = "Most out-of-order destruction events a client keeps per object before it drops them and asks for a snapshot" )
        int32 _maxFutureDestructionEvents{ 256 };
    };
} // namespace sw
