#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/IClock.h"

#include "Engine/Diagnostics/Observability/MetricRegistry.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProtocolService.h"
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
            static constexpr uint16 kArrErrorCode[] = {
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

    OnlineServerCallTable::ServiceMetrics::ServiceMetrics()
        : _listRequestCounter{}
        , _listLatency{}
        , _pPending{ nullptr }
        , _pPendingPeak{ nullptr }
        , _pendingPeakCount{ 0 }
        , _methodCount{ 0 }
        , _resultCount{ 0 }
        , _errorResultBase{ constant::invalid_index::kInt32 }
    {
    }

    void OnlineServerCallTable::ServiceMetrics::observeError( int32 methodIndex, uint16 errorCode, MonotonicNanoseconds received )
    {
        const int32 labelCount = static_cast<int32>( SW_COUNT_OF( ServiceMetricsInternal::kArrErrorCode ) );
        int32       labelIndex = labelCount - 1; // 표에 없는 코드는 `error_internal` 이다
        for ( int32 index = 0; index < labelCount; ++index )
        {
            if ( ServiceMetricsInternal::kArrErrorCode[index] == errorCode )
            {
                labelIndex = index;
                break;
            }
        }
        observeRequest( methodIndex, _errorResultBase >= 0 ? _errorResultBase + labelIndex : constant::invalid_index::kInt32, received );
    }

    void OnlineServerCallTable::ServiceMetrics::initializeWithNames( MetricRegistry& registry, const utf8* pServiceName, const vector<string>& listMethodName, const vector<string>& listResultName )
    {
        vector<string> listResultLabel;
        for ( const string& resultName : listResultName )
        {
            listResultLabel.push_back( StringUtil::toSnakeCase( resultName, false ) );
        }
        _errorResultBase = static_cast<int32>( listResultLabel.size() );
        for ( const uint16 errorCode : ServiceMetricsInternal::kArrErrorCode )
        {
            StringBuilder<constant::buffer::kMax64> labelBuilder;
            labelBuilder.appendFormat( "error_%#", StringUtil::toSnakeCase( OnlineError::getName( errorCode ), false ) );
            listResultLabel.push_back( labelBuilder.toString() );
        }
        _listRequestCounter.clear();
        _listLatency.clear();
        _pendingPeakCount                       = 0;
        _methodCount                            = static_cast<int32>( listMethodName.size() );
        _resultCount                            = static_cast<int32>( listResultLabel.size() );
        const vector<float64>         listBound = MetricRegistry::makeLatencyBounds();
        vector<MetricRegistry::Label> listLabel( 1 );
        listLabel[0]  = MetricRegistry::Label{ "service", pServiceName };
        _pPending     = registry.registerGauge( "service_store_pending", "Store works submitted and not yet completed", listLabel );
        _pPendingPeak = registry.registerGauge( "service_store_pending_peak", "Most store works pending at once since start", listLabel );
        for ( const string& methodName : listMethodName )
        {
            listLabel.resize( 2 );
            listLabel[1] = MetricRegistry::Label{ "method", StringUtil::toSnakeCase( methodName, false ) };
            _listLatency.push_back( registry.registerHistogram( "service_request_seconds", "Service request latency from receive to reply", listBound, listLabel ) );
            listLabel.resize( 3 );
            for ( const string& resultLabel : listResultLabel )
            {
                listLabel[2] = MetricRegistry::Label{ "result", resultLabel };
                _listRequestCounter.push_back( registry.registerCounter( "service_requests_total", "Service requests by method and result", listLabel ) );
            }
        }
    }

    void OnlineServerCallTable::ServiceMetrics::observeRequest( int32 methodIndex, int32 resultIndex, MonotonicNanoseconds received )
    {
        if ( methodIndex < 0 || methodIndex >= _methodCount )
            return;
        if ( 0 <= resultIndex && resultIndex < _resultCount )
        {
            MetricCounter* pCounter = _listRequestCounter[MathUtil::multiplySize( methodIndex, _resultCount ) + static_cast<size_t>( resultIndex )];
            if ( pCounter != nullptr )
                pCounter->add();
        }
        MetricHistogram* pLatency = _listLatency[static_cast<size_t>( methodIndex )];
        if ( pLatency != nullptr ) // 지연 지표는 실제 처리 시간을 잰다(가짜 시각으로 재면 뜻이 없다, 프로파일러와 같은 자리)
            pLatency->observe( ( SystemMonotonicClock{}.now() - received ).toSeconds() );
    }

    void OnlineServerCallTable::ServiceMetrics::setPendingCallCount( int32 pendingCount )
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
