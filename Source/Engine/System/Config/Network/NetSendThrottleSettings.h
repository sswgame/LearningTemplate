/**
 * @file NetSendThrottleSettings.h
 * @brief 연결 송신 속도 조절(`NetSendThrottle`, AIMD)의 설정 모양입니다. 값은 엔진 설정(`Config/Engine/EngineConfig.json` 의 `_netSendThrottle`)에 있습니다.
 * @details `NetEndpoint` 를 세우는 쪽(게임 세션 · 넷 시뮬레이션 하니스 · 부하 봇)이 읽어 둔 엔진 설정의 `_netSendThrottle` 을 `applyEngineConfigTo` 로
 *          `NetEndpointDesc::_maxBytesPerSecond` 와 `_sendThrottle` 에 옮긴다.
 *          상태 하나의 크기 상한(`_maxObjectStateBytes`)과 나눠 보내는 상태 전체의 상한(`_maxSplitStateBytes`)은 복제 키트가 `NetStateDelta::getMaxStateBytes` · `getMaxSplitStateBytes` 로 읽는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Time/Duration.h"

#include "Foundation/Network/Connection/NetSendThrottle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
    struct NetEndpointDesc;

    /**
     * @struct NetSendThrottleSettings
     * @brief 송신 속도의 상한 · 하한과 AIMD 계수, 상태 하나의 크기 상한입니다(모든 칸이 필수). 속도의 검사는 `NetSendThrottle::validate` 가 한다.
     */
    REFLECT()
    struct SW_API NetSendThrottleSettings
    {
        REFLECT_BODY();

        static constexpr int32 kMinObjectStateLimit = 1024;             ///< `_maxObjectStateBytes` 의 하한. 비신뢰 메시지 하나의 크기라, 거기 실린 상태는 늘 상한 안이다
        static constexpr int32 kMaxObjectStateLimit = 60 * 1024;        ///< `_maxObjectStateBytes` 의 상한. 신뢰 메시지 하나(64 KB)에 머리와 함께 든다. 와이어의 개수 칸 폭도 이것이 정한다
        static constexpr int32 kMinSplitStateLimit  = 64 * 1024;        ///< `_maxSplitStateBytes` 의 하한. 조각 하나(`kMaxObjectStateLimit`)보다 커야 나눠 보내는 길이 통째보다 좁지 않다
        static constexpr int32 kMaxSplitStateLimit  = 64 * 1024 * 1024; ///< `_maxSplitStateBytes` 의 상한. 상태 하나가 비트 스트림 하나(`ReadLimits::kMaxBitStreamByteCount`) 안에 든다
        static_assert( kMinSplitStateLimit > kMaxObjectStateLimit, "a split state must never be limited below one piece" );

        PROPERTY( Required, Tooltip = "Per-connection send rate ceiling in bytes per second (Unreal NetSpeed)" )
        int32 _maxBytesPerSecond{ 0 };
        PROPERTY( Required, Tooltip = "Send rate floor in bytes per second - reliable traffic keeps moving at this rate under loss (one packet or more, ceiling or less)" )
        int32 _minBytesPerSecond{ 0 };
        PROPERTY( Required, Tooltip = "Bytes per second added per adjustment without congestion (additive increase, > 0)" )
        int32 _increaseBytesPerSecond{ 0 };
        PROPERTY( Required, Tooltip = "Rate multiplier per congested adjustment (multiplicative decrease, in (0, 1))" )
        float64 _decreaseFactor{ 0.0 };
        PROPERTY( Required, Tooltip = "Packet loss ratio above which the link counts as congested, in (0, 1)" )
        float64 _lossThreshold{ 0.0 };
        PROPERTY( Required, Tooltip = "RTT above the smallest seen RTT by more than this many seconds counts as congestion (queueing delay, > 0)", Units = s )
        Duration _maxQueueDelay{};
        PROPERTY( Required, Tooltip = "Seconds between adjustments (> 0, connection stats refresh every 0.25 s)", Units = s )
        Duration _adjustInterval{};
        PROPERTY( Required, Min = NetSendThrottleSettings::kMinObjectStateLimit, Max = NetSendThrottleSettings::kMaxObjectStateLimit, Tooltip = "Largest state of one replicated object in bytes, also the piece size of a rollback match state. Senders refuse and receivers reject larger ones - server and clients must ship the same value" )
        int32 _maxObjectStateBytes{ 0 };
        PROPERTY( Required, Min = NetSendThrottleSettings::kMinSplitStateLimit, Max = NetSendThrottleSettings::kMaxSplitStateLimit, Tooltip = "Largest state sent in pieces in bytes (match state, seat record, destruction snapshot, housing plot, rollback state). Only guards receiver memory against a broken size - raise it when content outgrows it. Server and clients must ship the same value" )
        int32 _maxSplitStateBytes{ 0 };

        /** @brief @p inoutSettings 의 송신 상한과 계수를 이 값으로 채웁니다. 값은 엔진 설정을 읽을 때 검사했다(`EngineConfig::validate`). */
        void applyTo( NetEndpointDesc& inoutSettings ) const;

        /** @brief 읽어 둔 엔진 설정의 `_netSendThrottle` 을 @p inoutSettings 에 옮깁니다. 게임 세션 · 넷 시뮬레이션 하니스 · 부하 봇이 같은 길로 부른다(엔진 서브시스템 창구는 엔진 안쪽 전용이다). */
        static void applyEngineConfigTo( NetEndpointDesc& inoutSettings );

        /** @brief 상한 · 계수의 규칙을 봅니다(`NetSendThrottle::validate` — `EngineConfig::validate` 가 부른다). */
        void validate( ValidationContext& context ) const;

    private:
        /** @brief Core 계수로 옮깁니다(상한은 `_maxBytesPerSecond` 로 따로 쓴다). */
        NetSendThrottleDesc makeThrottleConfig() const
        {
            NetSendThrottleDesc config;
            config._minBytesPerSecond      = _minBytesPerSecond;
            config._increaseBytesPerSecond = _increaseBytesPerSecond;
            config._decreaseFactor         = _decreaseFactor;
            config._lossThreshold          = _lossThreshold;
            config._maxQueueDelay          = _maxQueueDelay;
            config._adjustInterval         = _adjustInterval;
            return config;
        }
    };
} // namespace sw
