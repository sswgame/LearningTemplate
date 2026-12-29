/**
 * @file OnlineProviderGroupTestAccess.h
 * @brief 테스트가 서버 조립 없이 `OnlineProviderGroup` 을 세우는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Diagnostics/Observability/MetricRegistry.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProviderGroup.h"

#if defined( SW_SHIPPING )
    #error "OnlineProviderGroupTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct OnlineProviderGroupTestAccess @brief 키트 문맥을 지역으로 세워 공개 `initialize` 를 부릅니다. */
    struct OnlineProviderGroupTestAccess
    {
        template <typename TConfig>
        static expected<void> initialize( OnlineProviderGroup<TConfig>& self, const optional<AbsolutePath>& providersFile, const optional<AbsolutePath>& trustFile, ClockReference clock,
                                          const HTTP2ConnectionDesc& http2Settings )
        {
            SubsystemCollection kits;
            MetricRegistry      metricRegistry;
            OnlineServerConfig  config;
            config._maxHTTP2ControlRepliesPerSecond = http2Settings._maxControlRepliesPerSecond;
            OnlineServerKitContext context{ kits, clock, metricRegistry };
            context._pConfig = &config;
            return self.initialize( OnlineServerKitEntry{}, context, providersFile.has_value() ? providersFile->str() : string{}, trustFile.has_value() ? trustFile->str() : string{} );
        }
    };
} // namespace sw
