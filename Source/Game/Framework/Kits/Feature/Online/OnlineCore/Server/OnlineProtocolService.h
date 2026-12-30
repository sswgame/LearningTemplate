/**
 * @file OnlineProtocolService.h
 * @brief 프로토콜 표(`OnlineProtocolTable`)로 선 키트 서버의 공통 기반입니다. 메서드 번호 나누기, 본문 읽기, 멱등 키 검사, 지표, 응답 보존을 한 곳에서 맡습니다.
 * @details 키트는 `switch ( context._method )` 와 본문 읽기를 쓰지 않습니다. 표의 메서드마다 `handleCall( OnlineServerCall<MailboxClaimMethod> call, const OnlineCallContext&, const XxxRequest& )`
 *          오버로드를 두면 되고, 빠지거나 요청 타입이 틀리면 컴파일되지 않습니다. 응답은 나중에(저장소 완료에서) 같은 표지 `call` 로 합니다.
 *
 *          - 응답 타입이 표지의 메서드에서 나오므로 메서드에 맞지 않는 응답은 컴파일되지 않습니다.
 *          - 결과는 두 길입니다. 키트 업무 결과는 `respond`(응답 칸 `_result`. 끝난 결과이므로 요청 층이 기억합니다), 공통 범주는 `fail`(`OnlineError` — 재시도할 범주는 기억하지 않습니다,
 *            `OnlineServiceHost::respondError`). 어느 길인지가 보존을 정하므로 키트가 보존을 고를 일이 없습니다.
 *          - 키트 결과 열거형에는 공통 범주가 없다. 로직은 `OnlineServiceResult::fail` 로 내고 `finish` · `finishCall` 이 공통 오류로 끝낸다. 그래서 지표 · 보존이 형식에서 나온다.
 *            응답의 업무 결과에 재시도 규칙(`OnlineResultRetry`)이 있고 참이면(공통 범주가 아니면서 같은 키로 다시 할 업무 결과, 스토어 대기) 그 응답은 기억하지 않습니다.
 *          - 완료 큐로 답하는 로직(`XxxService::takeCompletions`)은 호출 번호(`call._callID`)를 요청 태그로 받고, 바인딩이 `completeCall` 로 답합니다. 표에 없는 태그(내부 작업 · 끝난 호출)는 조용히 버립니다.
 *          - 모르는 메서드와 깨진 본문의 답은 모든 키트가 `kInvalidRequest` 로 같습니다. 멱등 키가 필수인 메서드(`RequiresIdempotencyKey`)에 키가 없어도 같습니다.
 *          - 지표는 `service_requests_total{result}` 에 키트 결과와 공통 범주를 함께 셉니다(`OnlineServerCallTable::ServiceMetrics::initializeWithErrors`).
 *          - 응답은 한 번입니다. 호출은 표에 오른 뒤 `respond` · `fail` 로 빠지고, 모르는 표지는 경고 하나로 끝납니다(`ServiceServerCallTable.UnknownCall`).
 *          gRPC 비동기 서버의 메서드 표, Nakama `RegisterRpc` 의 자리입니다(기억에 의존).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Identity/IDAllocator.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/AccountPresence.h"
#include "Game/Framework/Runtime/Online/RateLimit/Server/SharedWindowCounter.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodDesc.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolRegistry.h"
#include "Game/Framework/Runtime/Online/Service/OnlineServerKitName.h"
#include "Game/Framework/Runtime/Online/Service/PendingRequestTable.h"
#include "Game/Framework/Runtime/Online/Service/Server/OnlineServiceHost.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStoreTracker.h"

#include "Foundation/Network/Request/NetRequestClient.h"
#include "Foundation/Reflection/EnumNameCache.h"

#include <initializer_list>

namespace sw
{
    class MetricCounter;
    class MetricGauge;
    class MetricHistogram;
    class MetricRegistry;

    /** @brief 응답을 기다리는 호출의 표지입니다. 메서드(이름표 @p TKey)가 타입에 있어 그 메서드의 응답만 받습니다. 값으로 복사해 저장소 작업에 넘깁니다. */
    template <typename TKey>
    struct OnlineServerCall
    {
        uint64 _callID{ 0 };
    };

    /**
     * @class OnlineServerCallTable
     * @brief 응답을 기다리는 호출(토큰, 받은 시각, 메서드 번호)의 표입니다. 응답 타입을 모르며, 타입 있는 앞은 `OnlineProtocolService` 입니다.
     * @details 호출 번호로 색인합니다(같은 프로세스 표 `OnlineLocalCallTable` 과 같은 모양). 완료는 `isOpen` + `take` 로 두 번 찾으므로 선형 표면 대기 수 P 에 O(P) 둘이다.
     *          측정: `OnlineServerCallTableTest.CompletionCostByPending` · 지표 `service_store_pending_peak`.
     *          모르는 호출 id 의 완료는 경고 하나(`ServiceServerCallTable.UnknownCall`)로 같고, 종료 때 남은 호출은 오류 하나(`ServiceServerCallTable.AbandonedCalls`)로 남깁니다.
     *          gRPC 비동기 서버의 호출 태그 표, 언리얼 HTTP 서버의 요청 핸들과 같은 자리입니다(기억에 의존).
     */
    class SW_ONLINE_CORE_SERVER_API OnlineServerCallTable final
    {
    public:
        OnlineServerCallTable();

        /** @brief 모르는 호출 id 의 완료를 경고로 남깁니다. 호출 표 앞에 자기 표를 둔 키트(GM)도 같은 경고를 씁니다. */
        void warnUnknownCall( uint64 callID ) const;

        /** @brief 지표를 등록합니다. 메서드 라벨은 @p listMethodName(표의 이름, 줄 순서), 결과 라벨은 @p TResult 의 열거자와 공통 범주입니다. */
        template <typename TResult>
        void initializeWithErrors( MetricRegistry& registry, const utf8* pServiceName, const vector<string>& listMethodName )
        {
            _serviceName = pServiceName;
            _metrics.initializeWithErrors<TResult>( registry, pServiceName, listMethodName );
        }

        uint64 open( OnlineServiceHost& host, const NetRequestToken& token, int32 methodIndex )
        {
            const uint64 callID = _callIDAllocator.allocate();
            _mapCall.emplace( callID, Call{ token, &host, callID, now(), methodIndex } );
            return callID;
        }

        /** @brief @p message 로 응답하고 @p resultIndex 로 셉니다. 기억 여부는 응답 결과의 재시도 규칙(`OnlineResultRetry`)이 정합니다(`OnlineServiceHost::respondReply`). 모르는 id 면 경고를 남기고 false 입니다. */
        template <typename TMessages, typename TMessage>
        bool respond( uint64 callID, const TMessage& message, int32 resultIndex )
        {
            Call call;
            if ( take( callID, call ) == false )
                return false;
            (void)call._pHost->template respondReply<TMessages>( call._token, message );
            _metrics.observeRequest( call._methodIndex, resultIndex, call._received );
            return true;
        }

        /**
         * @brief 이미 쓴 몸 @p body 로 응답하고 @p resultIndex 로 셉니다. 응답 전에 몸을 써 봐야 하는 조립(계정 — 못 쓰면 만든 세션을 지운다)만 씁니다. 모르는 id 면 경고를 남기고 false 입니다.
         * @param retention 키트의 재시도 판정입니다(`NetResponseRetention`).
         */
        bool respondBody( uint64 callID, const BitWriter& body, NetResponseRetention retention, int32 resultIndex )
        {
            Call call;
            if ( take( callID, call ) == false )
                return false;
            (void)call._pHost->respondOk( call._token, body, retention );
            _metrics.observeRequest( call._methodIndex, resultIndex, call._received );
            return true;
        }

        /**
         * @brief 공통 오류로 응답하고 그 범주로 셉니다. 다시 시도할 범주는 기억하지 않습니다(`OnlineServiceHost::respondError`). 모르는 id 면 경고를 남기고 false 입니다.
         * @param pDetail 공통 오류의 자세한 본문입니다(기다릴 시간, 상점 주소). 없으면 null 입니다.
         */
        bool fail( uint64 callID, uint16 errorCode, const BitWriter* pDetail = nullptr )
        {
            SW_ASSERT( errorCode != OnlineError::kRateLimited || pDetail != nullptr ); // 몸이 없으면 클라이언트 재시도가 창이 열리기 전에 온다. `failRateLimited` 를 쓴다
            Call call;
            if ( take( callID, call ) == false )
                return false;
            (void)call._pHost->respondError( call._token, errorCode, pDetail );
            _metrics.observeError( call._methodIndex, errorCode, call._received );
            return true;
        }

        /** @brief 종료 때 남은 호출을 응답 없이 버립니다. 남은 것이 있으면 오류(`ServiceServerCallTable.AbandonedCalls`)를 남깁니다. */
        void abandonAll()
        {
            if ( _mapCall.empty() )
                return;
            reportAbandoned( _mapCall.size() );
            _mapCall.clear();
        }

        /** @brief 종료 때 남은 호출을 응답 없이 조용히 버립니다. 닫히는 연결의 답은 호스트도 버리는 조립이 씁니다. */
        void clear() { _mapCall.clear(); }

        /** @brief @p callID 가 아직 응답을 기다리면 true 입니다. 로그를 남기지 않습니다. */
        [[nodiscard]] bool isOpen( uint64 callID ) const { return ContainerUtil::contains( _mapCall, callID ); }

        /** @brief 아직 응답을 기다리는 @p callID 의 메서드 번호(0부터, 표의 줄 순서)입니다. 없으면 비어 있고 로그를 남기지 않습니다. */
        [[nodiscard]] optional<int32> findMethodIndex( uint64 callID ) const
        {
            const auto found = _mapCall.find( callID );
            if ( found == _mapCall.end() )
                return nullopt;
            return found->second._methodIndex;
        }

        /** @brief 기다리는 호출 수를 지표 `service_store_pending` 에 씁니다. 서비스가 틱마다 부릅니다. */
        void publishPendingCount() { _metrics.setPendingCallCount( static_cast<int32>( _mapCall.size() ) ); }

        int32 getCount() const { return static_cast<int32>( _mapCall.size() ); }
        bool  isEmpty() const { return _mapCall.empty(); }
        /** @brief 기다리는 호출이 상한 @p maxPendingCount 를 넘었으면 true 입니다. 방금 연 호출도 셉니다. */
        [[nodiscard]] bool isOverLimit( int32 maxPendingCount ) const { return getCount() > maxPendingCount; }

    private:
        /**
         * @class ServiceMetrics @brief 서비스 하나의 지표 그룹입니다. 메서드와 결과는 0 부터의 번호로 부릅니다.
         * @details 메서드와 결과 이름은 서비스가 등록 때 넘기는 닫힌 집합이다(라벨에 계정 id 나 추적 id 를 넣지 않는다). 레지스트리(`Engine/Diagnostics/Observability/MetricRegistry`)는
         *          서버 조립이 늘 넘긴다(없으면 세지 않는 길은 두지 않는다). 지연은 응답 시점에 측정한다 — 서버 호출 표(`OnlineServerCallTable`)가 받은 시각을 들고 응답할 때 `observeRequest` 를 부른다.
         */
        class SW_ONLINE_CORE_SERVER_API ServiceMetrics
        {
        public:
            ServiceMetrics();

            /**
             * @brief 등록합니다. 메서드 라벨은 @p listMethodName(`OnlineProtocolTable::makeListMethodName`), 결과 라벨은 @p TResult 의 열거자 이름(`ENUM()`)을
             *        snake_case 로 바꾼 것입니다(`NotSignedIn` → `not_signed_in`). 번호는 각각 0 부터 순서대로이고, 결과 라벨 뒤에 공통 범주(`OnlineError`, `error_` 접두)를 더합니다.
             * @details 프로토콜 표로 선 키트(`OnlineServerCallTable`)가 쓰며 공통 범주는 `observeError` 로 셉니다. 시리즈 수는 메서드 × 결과 + 메서드 + 1 이라 서비스당 수십 개다.
             */
            template <typename TResult>
            void initializeWithErrors( MetricRegistry& registry, const utf8* pServiceName, const vector<string>& listMethodName )
            {
                vector<string> listResultName;
                for ( const TResult value : EnumRange<TResult>{} )
                {
                    listResultName.push_back( EnumNameCache::getEnumName( value ) );
                }
                initializeWithNames( registry, pServiceName, listMethodName, listResultName );
            }

            /** @brief 끝난 요청 하나를 셉니다. 요청 수에 더하고 @p received(`MonotonicClock`)부터 지금까지를 지연 히스토그램에 넣습니다. 범위 밖 번호는 무시합니다. */
            void observeRequest( int32 methodIndex, int32 resultIndex, MonotonicNanoseconds received );
            /** @brief 공통 범주 @p errorCode 로 끝난 요청 하나를 셉니다. 표에 없는 코드는 `internal` 로 셉니다. */
            void observeError( int32 methodIndex, uint16 errorCode, MonotonicNanoseconds received );
            /** @brief 기다리는 호출 수를 씁니다. 실행 중 최대치도 `service_store_pending_peak` 에 남깁니다 — 호출 표의 저장 모양(선형 · 색인)을 고를 근거가 이 값이다. */
            void setPendingCallCount( int32 pendingCount );

        private:
            /** @brief 이름을 snake_case 라벨로 바꾸고 @p listResultName 뒤에 공통 범주 라벨을 더해 등록합니다. */
            void initializeWithNames( MetricRegistry& registry, const utf8* pServiceName, const vector<string>& listMethodName, const vector<string>& listResultName );

        private:
            vector<MetricCounter*>   _listRequestCounter; ///< 메서드 × 결과
            vector<MetricHistogram*> _listLatency;        ///< 메서드
            MetricGauge*             _pPending;
            MetricGauge*             _pPendingPeak;
            int32                    _pendingPeakCount;
            int32                    _methodCount;
            int32                    _resultCount;
            int32                    _errorResultBase; ///< 공통 범주 라벨의 첫 결과 번호. 등록 전이면 음수이고 `observeError` 는 지연만 잰다
        };

        struct Call
        {
            NetRequestToken      _token{};
            OnlineServiceHost*   _pHost{ nullptr };
            uint64               _callID{ 0 };
            MonotonicNanoseconds _received{};
            int32                _methodIndex{ 0 };
        };

        [[nodiscard]] bool take( uint64 callID, Call& outCall )
        {
            const auto callIt = _mapCall.find( callID );
            if ( callIt == _mapCall.end() )
            {
                warnUnknownCall( callID );
                return false;
            }
            outCall = callIt->second;
            _mapCall.erase( callIt );
            return true;
        }

        void                        reportAbandoned( size_t callCount ) const;
        static MonotonicNanoseconds now();

    private:
        ServiceMetrics              _metrics;
        string                      _serviceName;
        IDAllocator<uint64>         _callIDAllocator;
        unordered_map<uint64, Call> _mapCall;
    };

    /** @brief 서비스 @p TService 에 `fillReply( TReply&, TCompletion& )` 가 있는지입니다. 클래스 밖에 두어 파생이 완성된 뒤(호출 자리)에 평가된다. */
    struct OnlineFillReplyTraits
    {
        template <typename TService, typename TReply, typename TCompletion, typename = void>
        struct HasFillReply : std::false_type
        {
        };

        template <typename TService, typename TReply, typename TCompletion>
        struct HasFillReply<TService, TReply, TCompletion, std::void_t<decltype( std::declval<TService&>().fillReply( std::declval<TReply&>(), std::declval<TCompletion&>() ) )>>
            : std::true_type
        {
        };
    };

    /**
     * @class OnlineLocalCallTable
     * @brief 호스트 없이 같은 프로세스에서 온 호출(서버 코드 · 테스트)의 표입니다. 응답은 델리게이트로 한 번 갑니다. 저장소 작업을 공유하는 키트(경제 · GM)가 씁니다.
     * @details 번호는 호스트 호출과 겹치지 않게 맨 위 비트를 켭니다. 그래서 완료는 번호만 보고 길을 가릅니다. 지표에 들지 않습니다. 응답 안에서 다시 올려도 됩니다.
     */
    template <typename TReply>
    class OnlineLocalCallTable
    {
    public:
        using ReplyDelegate = Delegate<void( const TReply& )>;

        static constexpr uint64 kLocalBit = 1ull << 63;

        [[nodiscard]] static bool isLocal( uint64 callID ) { return ( callID & kLocalBit ) != 0; }

        uint64 open( const ReplyDelegate& onReply )
        {
            const uint64 callID = kLocalBit | ++_lastID;
            (void)_calls.track( callID, 0, [onReply]( const TReply& reply )
            {
                if ( onReply.isBound() )
                    onReply( reply );
            } ); // 번호는 방금 냈다
            return callID;
        }

        /** @brief 호출을 표에서 빼고 @p reply 로 응답합니다. 모르는 번호면 false 입니다. */
        bool finish( uint64 callID, const TReply& reply ) { return _calls.answer( callID, reply ); }

        void  clear() { _calls.discardAll(); }
        int32 getCount() const { return _calls.getOpenCount(); }
        bool  isEmpty() const { return _calls.isIdle(); }

    private:
        PendingRequestTable<uint64, TReply> _calls{};
        uint64                              _lastID{ 0 };
    };

    /**
     * @class OnlineProtocolService
     * @brief 프로토콜 표로 선 키트 서버의 공통 기반입니다. 호스트 콜백은 `IOnlineServerService` 그대로이고, 요청 받기만 이 기반이 닫습니다.
     * @tparam TService 파생 서비스. 표의 메서드마다 `handleCall` 오버로드를 가집니다
     * @tparam TProtocol 표 `Table`, 메시지 목록 `MessageTypes`, 결과 열거형 `ResultName`, 등록 항목 `kOnlineEntry` 를 가진 키트 프로토콜 구조체
     */
    template <typename TService, typename TProtocol>
    class OnlineProtocolService : public IOnlineServerService
    {
        friend TService; // 파생 서비스만 이 기반을 세운다(다른 형식이 `TService` 자리에 제 이름 대신 남의 이름을 적으면 컴파일 오류다)
        OnlineProtocolService() = default;

    public:
        /** @brief 이름표 @p TKey 메서드의 줄(`OnlineMethodDesc`)입니다. */
        template <typename TKey>
        using MethodOf = typename TProtocol::Table::template MethodOf<TKey>;

        // IOnlineServerService
        const OnlineProtocolEntry& getProtocol() const final { return TProtocol::kOnlineEntry; }
        bool                       isAnonymousMethod( uint16 method ) const final { return TProtocol::Table::isAnonymous( method ); }
        void                       onServiceRequest( OnlineServiceHost& host, const OnlineCallContext& context, BitReader& body ) final
        {
            RequestVisitor visitor{ *this, host, context, body };
            if ( TProtocol::Table::visitMethod( context._method, visitor ) == false )
                (void)host.respondError( context._token, OnlineError::kInvalidRequest ); // 메서드 라벨이 없어 지표에 들지 않는다
        }
        /** @brief 호스트가 내려갑니다. `attachHostOnce` 로 붙은 호스트와 버스 구독을 놓습니다. 파생이 더 할 일이 있으면 재정의하고 `detachHost` 를 부른다. */
        void onHostShutdown( OnlineServiceHost& /*host*/ ) override
        {
            detachHost();
        }

        /** @brief 열린 호출이 없고 저장소에 맡긴 일도 없으면 true 입니다. 종료 대기(`flushUntilIdle`)가 이것을 본다. */
        bool isIdle() const { return _calls.isEmpty() && _store.isIdle(); }
        /**
         * @brief 종료 드레인이 기다리는 일 수입니다 — 열린 호출 + 저장소에 맡긴 일(`IOnlineServerKit::getOpenJobCount`).
         * @details 저장소 왕복 중인 요청은 둘로 센다. 드레인은 0 이 되는지만 보고, 수는 로그에만 나온다.
         */
        int32 getOpenJobCount() const { return _calls.getCount() + _store.getOpenCount(); }

        /** @brief 공통 범주 @p errorCode 로 끝냅니다. 저장소 완료가 부릅니다. */
        template <typename TKey>
        bool fail( OnlineServerCall<TKey> call, uint16 errorCode )
        {
            return _calls.fail( call._callID, errorCode );
        }

    protected:
        /**
         * @brief 요청마다 본문을 읽기 전에 불립니다. `kOk` 가 아닌 값을 돌려주면 그 공통 오류로 끝납니다(원격 기능 플래그 등). 기본은 모두 받습니다.
         */
        virtual uint16 validateRequest( OnlineServiceHost& /*host*/, const OnlineCallContext& /*context*/ )
        {
            return OnlineError::kOk;
        }

        /** @brief 요청을 받을지 정합니다. 받지 않는 동안(로직을 잇기 전 · 내린 뒤) 모든 요청이 `kUnavailable` 로 끝납니다. 처음에는 받지 않고 파생의 `initialize` 가 켭니다. */
        void setReady( bool bReady ) { _bReady = bReady ? SW_TRUE : SW_FALSE; }

        /**
         * @brief 첫 서비스 틱에 호스트를 붙입니다. 이미 붙었으면 아무 일도 없이 false 입니다.
         * @details 서버가 여럿이면(버스가 있으면) @p listTopic 의 버스 주제를 듣는다. 구독은 호스트가 내려갈 때(`onHostShutdown`) 또는 `detachHost` 가 푼다.
         */
        bool attachHostOnce( OnlineServiceHost& host, std::initializer_list<string_view> listTopic = {} )
        {
            if ( _pAttachedHost != nullptr )
                return false;
            _pAttachedHost = &host;
            if ( host.getServerBus() == nullptr )
                return true; // 서버가 한 대면 들을 버스가 없다
            for ( const string_view topic : listTopic )
            {
                _listBusSubscription.push_back( host.subscribeServerBus( topic, this ) );
            }
            return true;
        }
        /** @brief 붙은 호스트를 놓고 버스 구독을 풉니다. 파생의 `shutdown` 이 부르고, 호스트가 내려갈 때 기본 `onHostShutdown` 이 부릅니다. */
        void detachHost()
        {
            _listBusSubscription.clear();
            _pAttachedHost = nullptr;
        }
        /** @brief `attachHostOnce` 로 붙은 호스트입니다. 붙기 전과 놓은 뒤는 null 입니다. */
        OnlineServiceHost* getAttachedHost() const { return _pAttachedHost; }

        /** @brief 이름표 @p TKey 알림을 이 서버에 접속한 계정 @p accountID 에 보냅니다. 접속해 있지 않거나 본문을 쓰지 못하면 false 입니다. */
        template <typename TKey>
        static bool sendLocalPush( OnlineServiceHost& host, AccountID accountID, const typename TProtocol::Table::template PushOf<TKey>::Body& body )
        {
            BitWriter writer;
            return TProtocol::MessageTypes::write( writer, body ) && host.sendPush( accountID, TProtocol::Table::template getPushTypeOf<TKey>(), writer );
        }

        /**
         * @brief 이름표 @p TKey 알림을 계정 @p accountID 에 보냅니다. 이 서버에 접속해 있지 않으면 @p pPresence 가 그 계정의 서버로 넘깁니다(서버 여럿일 때, 없으면 null).
         * @details 본문을 쓰지 못하면(범위 밖 값 — `write` 가 로그를 남긴다) 보내지 않는다. 그 알림은 클라이언트의 다음 조회가 대신한다.
         */
        template <typename TKey>
        void sendPushOrRelay( OnlineServiceHost& host, AccountPresence* pPresence, AccountID accountID, const typename TProtocol::Table::template PushOf<TKey>::Body& body )
        {
            BitWriter writer;
            if ( TProtocol::MessageTypes::write( writer, body ) == false )
                return;
            if ( host.sendPush( accountID, TProtocol::Table::template getPushTypeOf<TKey>(), writer ) == false && pPresence != nullptr )
                (void)pPresence->template sendRemotePush<typename TProtocol::Table, TKey>( accountID, body );
        }

        /**
         * @brief 호출 표의 지표를 등록하고 요청을 받을지(@p bReady, `setReady`)를 정합니다. 파생의 `initialize` 가 끝에서 한 번 부릅니다.
         * @details 지표 등록과 받기 켜기는 늘 한 쌍이라 따로 두지 않는다. @p pServiceName 은 `OnlineServerKitName` 의 키트 이름이고 지표 라벨이 된다. @p bReady 는 로직 · 저장소를 이었는지입니다.
         */
        void initializeCalls( MetricRegistry& registry, const utf8* pServiceName, bool bReady )
        {
            _calls.template initializeWithErrors<typename TProtocol::ResultName>( registry, pServiceName, TProtocol::Table::makeListMethodName() );
            setReady( bReady );
            if constexpr ( TProtocol::Table::kHasRelayedPush )
                OnlinePushRelayEntry::requireRange( TProtocol::Table::kRangeBase );
        }

        /** @brief 호출을 받기 전에 세는 서버 전체 창(`recordCallWindow`)의 캐시를 붙입니다. 호스트가 선 뒤에 부릅니다. 붙이지 않으면 창으로 거르는 호출이 모두 `kUnavailable` 입니다(fail-closed). */
        void attachCallWindow( CacheStoreRouter& router ) { _callWindow.initialize( router ); }
        /**
         * @brief 호출 @p callID 를 창 키 @p key 로 하나 세고 판정을 @p decide( const SharedWindowDecision& ) 로 넘깁니다. @p decide 가 그 호출을 잇거나 끝냅니다.
         * @details 답을 기다리는 호출은 이 기반이 기억하고, 종료가 `detachCallWindow` 로 끝낸다. 그 뒤에는 @p decide 를 부르지 않는다.
         */
        template <typename TDecide>
        void recordCallWindow( uint64 callID, string_view key, const SharedWindowLimit& limit, TDecide&& decide )
        {
            _uniqueWindowCall.insert( callID ); // 답이 `record` 안에서 올 수 있어 먼저 넣는다
            _callWindow.record( key, limit, [this, callID, decide = std::forward<TDecide>( decide )]( const SharedWindowDecision& decision ) mutable
            {
                _uniqueWindowCall.erase( callID );
                decide( decision );
            } );
        }
        /**
         * @brief 창을 떼고, 셈의 답을 기다리던 호출마다 @p fail( 호출 번호 ) 을 부릅니다. 파생의 `shutdown` 이 저장소를 기다리기 전에 부릅니다.
         * @details 셈의 답은 라우터의 `poll` 만 가져오므로 기다리지 않는다. 창을 떼면 답이 오지 않으니 여기서 끝내지 않으면 종료 대기가 시한까지 선다.
         */
        template <typename TFail>
        void detachCallWindow( TFail&& fail )
        {
            _callWindow.shutdown();
            const unordered_set<uint64> uniqueWaiting = std::move( _uniqueWindowCall ); // 답 델리게이트가 새 요청을 내도 도는 집합이 바뀌지 않게 옮긴다
            _uniqueWindowCall.clear();
            for ( const uint64 callID : uniqueWaiting )
            {
                fail( callID );
            }
        }

        /** @brief 키트 응답 @p reply 로 끝냅니다. 저장소 완료가 부릅니다. */
        template <typename TKey>
        bool respond( OnlineServerCall<TKey> call, const typename MethodOf<TKey>::Reply& reply )
        {
            return completeCall( call._callID, reply );
        }

        /** @brief 호출 번호 @p callID 를 공통 범주 @p errorCode 로 끝냅니다. 완료 큐처럼 메서드를 모르는 자리가 씁니다. 표에 없는 번호는 조용히 false 입니다. */
        bool failCall( uint64 callID, uint16 errorCode )
        {
            if ( _calls.isOpen( callID ) == false )
                return false;
            return _calls.fail( callID, errorCode );
        }

        /**
         * @brief 호출 번호 @p callID 를 `kRateLimited` 로 끝내며 몸에 기다릴 시간 @p retryAfter 를 싣습니다. 표에 없는 번호는 조용히 false 입니다.
         * @details 몸 없는 `kRateLimited` 는 클라이언트의 재시도가 창이 열리기 전에 다시 옵니다. 창으로 거절하는 키트는 `failCall` 이 아니라 이것을 씁니다.
         */
        bool failRateLimited( uint64 callID, Duration retryAfter )
        {
            if ( _calls.isOpen( callID ) == false )
                return false;
            BitWriter detail;
            OnlineError::writeRetryAfter( detail, retryAfter );
            return _calls.fail( callID, OnlineError::kRateLimited, &detail );
        }

        /**
         * @brief 호출 번호 @p callID 를 저장 함수의 결과 @p outcome 으로 끝냅니다. 공통 범주면 `failCall`, 아니면 @p reply 입니다. 완료 큐로 답하는 키트가 씁니다.
         * @details 키트 결과 열거형에 공통 범주를 두지 않는다 — 실패는 이 길로만 나가므로 보존 · 지표가 형식에서 나온다.
         */
        template <typename TResult, typename TReply>
        bool finishCall( uint64 callID, const OnlineServiceResult<TResult>& result, const TReply& reply )
        {
            return result.isFailed() ? failCall( callID, result._errorCode ) : completeCall( callID, reply );
        }

        /**
         * @brief 로직의 완료 @p completion 으로 호출 @p callID 를 끝냅니다. 응답 타입은 그 호출의 메서드(표지)에서 나옵니다.
         * @details 완료가 메서드를 모르는 로직(친구 · 길드처럼 완료 형식 하나로 답하는 키트)이 씁니다. 파생은 응답 타입마다 공개 `fillReply( XxxReply&, TCompletion& )` 를 두고,
         *          완료의 `_result` 는 `OnlineServiceResult` 이어야 합니다(공통 범주면 `failCall`). 그 메서드의 응답 타입에 맞는 `fillReply` 가 없으면 조립 실수이므로
         *          어서션을 내고 `kInternal` 로 끝냅니다. 표에 없는 번호(내부 작업 · 끝난 호출)는 조용히 false 입니다.
         */
        template <typename TCompletion>
        bool completeByMethod( uint64 callID, TCompletion& completion )
        {
            const optional<int32> foundMethod = _calls.findMethodIndex( callID );
            if ( foundMethod.has_value() == false )
                return false;
            const int32 methodIndex = *foundMethod;
            if ( completion._result.isFailed() )
                return failCall( callID, completion._result._errorCode );
            CompletionVisitor<TCompletion> visitor{ *this, completion, callID, SW_FALSE };
            (void)TProtocol::Table::visitMethod( TProtocol::Table::toMethodID( methodIndex ), visitor );
            return visitor._bDone == SW_TRUE;
        }

        /**
         * @brief 로직이 쌓은 완료를 @p inoutListScratch 로 꺼내 호출마다 `completeByMethod` 로 끝냅니다. 완료는 요청 태그(`_requestTag`)와 `_result` 를 가져야 하고, 로직은 `takeCompletions( vector<TCompletion>& )` 를 냅니다.
         * @details 요청 태그가 0 이거나 연결이 그사이 닫혔으면 버립니다(`completeByMethod` 가 조용히 false). 목록은 틱 사이에 용량을 쓰도록 호출하는 쪽이 든다.
         */
        template <typename TLogic, typename TCompletion>
        void completeAllByMethod( TLogic& logic, vector<TCompletion>& inoutListScratch )
        {
            inoutListScratch.clear();
            logic.takeCompletions( inoutListScratch );
            for ( TCompletion& completion : inoutListScratch )
            {
                (void)completeByMethod( completion._requestTag, completion );
            }
        }

        /** @brief 저장 함수의 결과로 끝냅니다. 공통 범주면 `fail`, 아니면 `respond` 입니다. */
        template <typename TKey, typename TResult>
        bool finish( OnlineServerCall<TKey> call, const OnlineServiceResult<TResult>& result, const typename MethodOf<TKey>::Reply& reply )
        {
            return result.isFailed() ? fail( call, result._errorCode ) : respond( call, reply );
        }

    private:
        struct RequestVisitor
        {
            OnlineProtocolService&   _service;
            OnlineServiceHost&       _host;
            const OnlineCallContext& _context;
            BitReader&               _body;

            template <typename TKey>
            void visit()
            {
                _service.template receive<TKey>( _host, _context, _body );
            }
        };

        template <typename TCompletion>
        struct CompletionVisitor
        {
            OnlineProtocolService& _service;
            TCompletion&           _completion;
            uint64                 _callID;
            uint8                  _bDone : 1; ///< 응답했다

            template <typename TKey>
            void visit()
            {
                using Reply = typename MethodOf<TKey>::Reply;
                // 파생에 이 응답의 `fillReply` 가 있는지는 여기(파생이 완성된 뒤)에서 본다 — 클래스 본문 안의 특성은 미완성 파생을 들여다봤다
                if constexpr ( OnlineFillReplyTraits::HasFillReply<TService, Reply, TCompletion>::value )
                {
                    Reply reply{};
                    static_cast<TService&>( _service ).fillReply( reply, _completion );
                    _bDone = _service.completeCall( _callID, reply ) ? SW_TRUE : SW_FALSE;
                }
                else
                {
                    SW_ASSERT( false ); // 이 완료 형식으로 답할 수 없는 메서드이다(조립 실수)
                    _bDone = _service.failCall( _callID, OnlineError::kInternal ) ? SW_TRUE : SW_FALSE;
                }
            }
        };

        template <typename TKey>
        void receive( OnlineServiceHost& host, const OnlineCallContext& context, BitReader& body )
        {
            const OnlineServerCall<TKey> call{ _calls.open( host, context._token, TProtocol::Table::template getIndexOf<TKey>() ) };
            if ( _bReady == SW_FALSE )
            {
                (void)fail( call, OnlineError::kUnavailable );
                return;
            }
            if ( _calls.isOverLimit( host.getMaxPendingCallsPerService() ) )
            {
                (void)fail( call, OnlineError::kBusy ); // 저장소 대기열의 상한이다(감사 O-3) — 저장소에 맡기지 않고 클라이언트가 같은 키로 다시 한다
                return;
            }
            const uint16 checkError = validateRequest( host, context );
            if ( checkError != OnlineError::kOk )
            {
                (void)fail( call, checkError );
                return;
            }
            typename MethodOf<TKey>::Request request{};
            const bool                       bBodyRead = TProtocol::MessageTypes::read( body, request ) == LayoutReadResult::Ok;
            const bool                       bKeyOk    = MethodOf<TKey>::kRequiresIdempotencyKey == false || context._idempotencyKey.isValid();
            if ( bBodyRead == false || bKeyOk == false )
            {
                (void)fail( call, OnlineError::kInvalidRequest );
                return;
            }
            static_cast<TService*>( this )->handleCall( call, context, request );
        }

        /** @brief 지표의 결과 번호입니다. 결과 칸이 없는 응답은 끝났으면 언제나 `Ok`(0)입니다. */
        template <typename TReply>
        static int32 getResultIndex( [[maybe_unused]] const TReply& reply )
        {
            if constexpr ( OnlineReplyHasResult<TReply>::value )
                return static_cast<int32>( reply._result );
            else
                return 0;
        }

        /**
         * @brief 호출 번호 @p callID 를 키트 응답 @p reply 로 끝냅니다. 로직의 완료 큐처럼 메서드를 모르는 자리가 씁니다(메서드마다 응답 형식이 같은 키트).
         * @details 표에 없는 번호(내부 작업의 태그, 이미 끝난 호출)는 조용히 false 입니다.
         */
        template <typename TReply>
        bool completeCall( uint64 callID, const TReply& reply )
        {
            if ( _calls.isOpen( callID ) == false )
                return false;
            return _calls.template respond<typename TProtocol::MessageTypes>( callID, reply, getResultIndex( reply ) );
        }

    protected:
        OnlineServerCallTable _calls{};
        ServiceStoreTracker   _store{}; ///< 저장소에 맡긴 일의 앞이다. 파생의 `initialize` 가 `linkStore` 로 잇고, 종료가 `flushUntilIdle` 로 기다린다

    private:
        OnlineServiceHost*    _pAttachedHost{ nullptr }; ///< `attachHostOnce` 가 잇고 `detachHost` 가 놓는다
        vector<Subscription>  _listBusSubscription{};    ///< `attachHostOnce` 가 건 버스 구독. 호스트가 내려가면 푼다
        SharedWindowCounter   _callWindow{};             ///< 호출을 받기 전에 세는 서버 전체 창이다(`attachCallWindow` 가 붙이고 `detachCallWindow` 가 뗀다)
        unordered_set<uint64> _uniqueWindowCall{};       ///< 창 셈의 답을 기다리는 호출 번호이다
        uint8                 _bReady{ SW_FALSE };
    };
} // namespace sw
