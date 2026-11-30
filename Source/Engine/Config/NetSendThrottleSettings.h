/**
 * @file NetSendThrottleSettings.h
 * @brief 연결 송신 속도 조절(`NetSendThrottle`, AIMD)의 설정 모양입니다. 값은 엔진 설정(`Config/Engine/EngineConfig.json` 의 `_netSendThrottle`)에 있습니다.
 * @details `NetEndpoint` 를 세우는 쪽이 `applyTo` 로 `NetEndpointConfig::_maxBytesPerSecond` 와 `_sendThrottle` 에 옮긴다. 게임 세션은 읽어 둔 엔진 설정에서,
 *          엔진 설정 서비스가 없는 개발 도구(넷 시뮬레이션 하네스 · 부하 봇)는 `loadFromEngineConfigFile` 로 디스크의 바탕 층에서 받는다.
 */
#pragma once
#include "Core/Foundation/Duration.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Network/Connection/NetSendThrottle.h"

#include "Engine/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
    struct NetEndpointConfig;

    /**
     * @struct NetSendThrottleSettings
     * @brief 송신 속도의 상한 · 하한과 AIMD 계수입니다(모든 칸이 필수). 검사는 `NetSendThrottle::validate` 가 한다.
     */
    REFLECT()
    struct SW_API NetSendThrottleSettings
    {
        REFLECT_BODY();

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
        PROPERTY( Required, Tooltip = "RTT above the smallest seen RTT by more than this many seconds counts as congestion (queueing delay, > 0)" )
        Duration _maxQueueDelaySeconds{};
        PROPERTY( Required, Tooltip = "Seconds between adjustments (> 0, connection stats refresh every 0.25 s)" )
        Duration _adjustIntervalSeconds{};

        /** @brief @p inoutSettings 의 송신 상한과 계수를 이 값으로 채웁니다. 값은 엔진 설정을 읽을 때 검사했다(`EngineConfig::validate`). */
        void applyTo( NetEndpointConfig& inoutSettings ) const;

        /**
         * @brief 디스크의 엔진 설정 바탕 층(`Config/Engine/EngineConfig.json`)을 엄격하게 읽어 @p inoutSettings 를 채웁니다. 플랫폼 · 품질 단계 층은 붙이지 않는다.
         * @details 엔진 설정 서비스가 없는 데스크톱 개발 도구(넷 시뮬레이션 하네스 · 부하 봇)의 길이다. 게임 세션은 읽어 둔 엔진 설정의 `_netSendThrottle` 을 쓴다.
         * @return 없거나 틀리면 오류 로그와 false 이고 @p inoutSettings 는 그대로입니다. 부르는 쪽은 열지 않는다.
         */
        [[nodiscard]] static bool loadFromEngineConfigFile( NetEndpointConfig& inoutSettings );

        /** @brief 상한 · 계수의 규칙을 봅니다(`NetSendThrottle::validate` — `EngineConfig::validate` 가 부른다). */
        void validate( ValidationContext& context ) const;

        /** @brief Core 계수로 옮깁니다(상한은 `_maxBytesPerSecond` 로 따로 쓴다). */
        NetSendThrottleConfig makeThrottleConfig() const
        {
            NetSendThrottleConfig config;
            config._minBytesPerSecond      = _minBytesPerSecond;
            config._increaseBytesPerSecond = _increaseBytesPerSecond;
            config._decreaseFactor         = _decreaseFactor;
            config._lossThreshold          = _lossThreshold;
            config._maxQueueDelaySeconds   = _maxQueueDelaySeconds.toSeconds();
            config._adjustIntervalSeconds  = _adjustIntervalSeconds.toSeconds();
            return config;
        }
    };
} // namespace sw
