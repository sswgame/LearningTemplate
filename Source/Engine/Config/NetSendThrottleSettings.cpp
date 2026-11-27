#include "pch.h"

#include "Engine/Config/NetSendThrottleSettings.h"

#include "Core/Log/Logger.h"
#include "Core/Network/Connection/NetEndpoint.h"

#include "Engine/Config/ConfigSubsystem.h"
#include "Engine/Reflection/ReflectionValidation.h"
#include "Engine/Reflection/TypeInfo.h"

namespace sw
{
    bool NetSendThrottleSettings::loadInto( NetEndpointConfig& inoutSettings )
    {
        const expected<NetSendThrottleSettings> settings = ConfigSubsystem::readConfig( kConfigFile );
        if ( settings.has_value() == false )
        {
            SW_LOG_ERROR_ID( "NetSendThrottleSettings.ConfigInvalid", "%# (%#) - the net endpoint stays closed", settings.error().message(), settings.error().detail() );
            return false;
        }
        inoutSettings._maxBytesPerSecond = settings->_maxBytesPerSecond;
        inoutSettings._sendThrottle      = settings->makeThrottleConfig();
        return true;
    }

    void NetSendThrottleSettings::validate( ValidationContext& context ) const
    {
        // 검사 몸통은 Core(NetSendThrottle)에 있어 Engine 의 ValidationContext 를 못 본다 — 그 오류 값을 여기서 문맥으로 옮긴다.
        if ( const expected<void> valid = NetSendThrottle::validate( makeThrottleConfig(), _maxBytesPerSecond ); valid.has_value() == false )
            context.addError( "NetSendThrottleSettings.Invalid", "%# (%#)", valid.error().message(), valid.error().detail() );
    }
} // namespace sw
