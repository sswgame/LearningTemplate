#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ServiceMetrics.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/IClock.h"

#include "Engine/Diagnostics/Observability/MetricRegistry.h"

#include "Game/Framework/Runtime/Online/Service/OnlineMethodDesc.h"

namespace sw
{
    namespace
    {
        struct ServiceMetricsInternal
        {
            /**
             * @brief 서비스가 낼 수 있는 공통 범주입니다. 라벨은 `OnlineError::getName` 의 snake_case 에 `error_` 를 붙인 것이다(키트 결과 라벨과 겹치지 않게).
             *        맨 끝은 표에 없는 코드가 드는 자리입니다.
             */
            static constexpr uint16 kErrorCodes[] = {
                OnlineError::kUnauthenticated,
                OnlineError::kForbidden,
                OnlineError::kRateLimited,
                OnlineError::kInvalidRequest,
                OnlineError::kUnavailable,
                OnlineError::kBusy,
                OnlineError::kUpdateRequired,
                OnlineError::kNotFound,
                OnlineError::kConflict,
                OnlineError::kFeatureDisabled,
                OnlineError::kInsufficientFunds,
                OnlineError::kCapExceeded,
                OnlineError::kInternal,
            };
        };
    } // namespace

    ServiceMetrics::ServiceMetrics()
        : _requestCounters{}
        , _latencies{}
        , _pPending{ nullptr }
        , _pPendingPeak{ nullptr }
        , _pendingPeakCount{ 0 }
        , _methodCount{ 0 }
        , _resultCount{ 0 }
        , _errorResultBase{ constant::invalid_index::kInt32 }
    {
    }

    void ServiceMetrics::observeError( int32 methodIndex, uint16 errorCode, MonotonicNanoseconds received )
    {
        const int32 labelCount = static_cast<int32>( SW_COUNT_OF( ServiceMetricsInternal::kErrorCodes ) );
        int32       labelIndex = labelCount - 1; // 표에 없는 코드는 `error_internal` 이다
        for ( int32 index = 0; index < labelCount; ++index )
        {
            if ( ServiceMetricsInternal::kErrorCodes[index] == errorCode )
            {
                labelIndex = index;
                break;
            }
        }
        observeRequest( methodIndex, _errorResultBase >= 0 ? _errorResultBase + labelIndex : constant::invalid_index::kInt32, received );
    }

    void ServiceMetrics::initializeWithNames( MetricRegistry& registry, const utf8* pServiceName, const vector<string>& methodNames, const vector<string>& resultNames )
    {
        vector<string> resultLabels;
        for ( const string& resultName : resultNames )
        {
            resultLabels.push_back( StringUtil::toSnakeCase( resultName, false ) );
        }
        _errorResultBase = static_cast<int32>( resultLabels.size() );
        for ( const uint16 errorCode : ServiceMetricsInternal::kErrorCodes )
        {
            StringBuilder<constant::buffer::kMax64> labelBuilder;
            labelBuilder.appendFormat( "error_%#", StringUtil::toSnakeCase( OnlineError::getName( errorCode ), false ) );
            resultLabels.push_back( labelBuilder.toString() );
        }
        _requestCounters.clear();
        _latencies.clear();
        _pendingPeakCount            = 0;
        _methodCount                 = static_cast<int32>( methodNames.size() );
        _resultCount                 = static_cast<int32>( resultLabels.size() );
        const vector<float64> bounds = MetricRegistry::makeLatencyBounds();
        vector<MetricLabel>   labels( 1 );
        labels[0]     = MetricLabel{ "service", pServiceName };
        _pPending     = registry.registerGauge( "service_store_pending", "Store works submitted and not yet completed", labels );
        _pPendingPeak = registry.registerGauge( "service_store_pending_peak", "Most store works pending at once since start", labels );
        for ( const string& methodName : methodNames )
        {
            labels.resize( 2 );
            labels[1] = MetricLabel{ "method", StringUtil::toSnakeCase( methodName, false ) };
            _latencies.push_back( registry.registerHistogram( "service_request_seconds", "Service request latency from receive to reply", bounds, labels ) );
            labels.resize( 3 );
            for ( const string& resultLabel : resultLabels )
            {
                labels[2] = MetricLabel{ "result", resultLabel };
                _requestCounters.push_back( registry.registerCounter( "service_requests_total", "Service requests by method and result", labels ) );
            }
        }
    }

    void ServiceMetrics::observeRequest( int32 methodIndex, int32 resultIndex, MonotonicNanoseconds received )
    {
        if ( methodIndex < 0 || methodIndex >= _methodCount )
            return;
        if ( 0 <= resultIndex && resultIndex < _resultCount )
        {
            MetricCounter* pCounter = _requestCounters[MathUtil::multiplySize( methodIndex, _resultCount ) + static_cast<size_t>( resultIndex )];
            if ( pCounter != nullptr )
                pCounter->add();
        }
        MetricHistogram* pLatency = _latencies[static_cast<size_t>( methodIndex )];
        if ( pLatency != nullptr ) // 지연 지표는 실제 처리 시간을 잰다(가짜 시각으로 재면 뜻이 없다, 프로파일러와 같은 자리)
            pLatency->observe( ( SystemMonotonicClock{}.now() - received ).toSeconds() );
    }

    void ServiceMetrics::setPendingCallCount( int32 pendingCount )
    {
        if ( _pPending != nullptr )
            _pPending->set( static_cast<float64>( pendingCount ) );
        if ( pendingCount <= _pendingPeakCount )
            return;
        _pendingPeakCount = pendingCount;
        if ( _pPendingPeak != nullptr )
            _pPendingPeak->set( static_cast<float64>( pendingCount ) );
    }
} // namespace sw
