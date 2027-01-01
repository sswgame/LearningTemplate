/**
 * @file OnlineProtocolClient.h
 * @brief 프로토콜 표(`OnlineProtocolTable`)로 선 키트 클라이언트의 공통 기반입니다. `call<MailboxClaimMethod>( request, onReply )` 하나가 키트마다 손으로 쓰던 요청 함수를 대신합니다.
 * @details - 요청 타입과 응답 타입이 표의 메서드 줄에서 나오므로 메서드에 맞지 않는 요청은 컴파일되지 않습니다.
 *          - 결과는 두 층입니다. 공통 범주(전송 · 인증 · 과부하 · 일시 장애 · 버전)는 `_errorCode`(`OnlineError`), 키트 업무 결과는 응답의 `_result`(도메인 값만)입니다.
 *            공통 범주면 응답은 기본값이고 그 자세한 몸은 `_errorDetail` 입니다. 재시도 여부는 `isRetryable` 이 범주에서 끌어내므로 키트가 고를 일이 없습니다.
 *          - 세션 요청(`kAnonymous` 가 아닌 메서드)은 재접속 보류(`OnlineServiceClient::holdSessionRequests`)에 걸립니다.
 *          - 멱등 키가 필수인 메서드(`RequiresIdempotencyKey`)는 키를 넘기지 않으면 새로 만듭니다. 재시도할 때는 결과의 `_idempotencyKey` 를 다시 넘깁니다.
 *          - 캐시를 고치는 키트는 `onCallSucceeded( NetMessageKey<MailboxClaimMethod>, request, reply )` 를 메서드마다 오버로드합니다. 콜백보다 먼저 불립니다. 오버로드가 없는 메서드는 기본 템플릿이 받습니다
 *            (파생은 `using Base::onCallSucceeded;` 를 적습니다). 알림은 `onPush( NetMessageKey<MailboxNewMailPush>, body )` 오버로드이며, 표에 적은 알림마다 필수라 빠지면 컴파일되지 않습니다.
 *          - 콜백은 요청마다 정확히 한 번 불립니다. 보내지 못한 요청(연결 전, 범위 밖 값, 멈춘 클라이언트)은 `call` 안에서 바로, 나머지는 `OnlineServiceClient::update` 를 부르는 스레드에서 불립니다.
 *          gRPC 생성 stub, 언리얼 Online Services 의 `TOnlineAsyncOpHandle<FOp>` 에 해당합니다(기억에 의존).
 */
#pragma once
#include "Core/Base/AsyncLoadState.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_map.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Identity/IDAllocator.h"
#include "Core/Serialization/BitWriter.h"

#include "Game/Framework/Runtime/Online/Service/OnlineMethodDesc.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolRegistry.h"
#include "Game/Framework/Runtime/Online/Service/OnlineServiceClient.h"

#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Request/NetRequestClient.h"

#include <tuple>

namespace sw
{
    /** @brief 응답 @p TReply(메서드 줄의 응답 타입)를 받는 델리게이트입니다. 다른 응답의 메서드에 넘기면 컴파일되지 않습니다. */
    template <typename TReply>
    using OnlineReplyDelegate = Delegate<void( const OnlineResult<TReply>& )>;

    /**
     * @class OnlinePagedReply
     * @brief 여러 쪽으로 오는 응답을 끝 쪽까지 모읍니다. 키트 클라이언트는 다 모은 뒤에만 캐시를 바꿉니다(앞 쪽만 넣으면 뒤 쪽의 항목이 사라진 것으로 보인다).
     * @details 첫 쪽(요청 커서가 빔)은 새로 모으기 시작한다. 이어지는 쪽은 요청 커서가 모은 것의 다음 커서와 같을 때만 붙이고, 아니면 늦은 쪽이다
     *          (함께 청한 다른 응답이 먼저 다 모였거나, 계정이 바뀌었거나, 첫 쪽부터 다시 받았다). 다음 커서가 비면 다 모은 것이다.
     * @tparam TReply `getPageCursor()`(다음 쪽 커서, 비면 끝 쪽)와 `appendPage( page )`(목록을 붙이고 커서를 옮긴다)를 가진 응답
     */
    template <typename TReply>
    class OnlinePagedReply
    {
    public:
        using Cursor = std::decay_t<decltype( std::declval<const TReply&>().getPageCursor() )>;

        OnlinePagedReply()
            : _reply{}
        {
        }

        /** @brief 커서 @p afterCursor 로 청해 받은 쪽 @p reply 를 넣습니다. 늦은 쪽이면 버리고 false 입니다. */
        [[nodiscard]] bool add( const Cursor& afterCursor, const TReply& reply )
        {
            if ( afterCursor == Cursor{} )
                _reply = reply;
            else if ( afterCursor == _reply.getPageCursor() )
                _reply.appendPage( reply );
            else
                return false;
            return true;
        }

        /** @brief 다음 쪽을 기다리는 중이면 true 입니다. */
        bool isCollecting() const { return _reply.getPageCursor() != Cursor{}; }
        /** @brief 다음 쪽 요청에 실을 커서입니다. */
        const Cursor& getNextCursor() const { return _reply.getPageCursor(); }

        /** @brief 모은 응답을 꺼내고 비웁니다. */
        TReply take()
        {
            TReply reply = std::move( _reply );
            reset();
            return reply;
        }
        /** @brief 모으던 것을 버립니다. */
        void reset() { _reply = TReply{}; }
        /** @brief 이어지는 쪽의 답을 받아, 모으는 중에 실패했으면 버리고 true 입니다(성공한 쪽은 `add` 가 이미 넣었다). */
        [[nodiscard]] bool discardOnFailure( const OnlineResult<TReply>& result )
        {
            if ( result.isOk() || isCollecting() == false )
                return false;
            reset();
            return true;
        }

    private:
        TReply _reply;
    };

    /**
     * @class OnlineProtocolClient
     * @brief 프로토콜 표로 선 키트 클라이언트의 공통 기반입니다.
     * @tparam TClient 파생 클라이언트(응답 · 알림 훅을 정적으로 부른다)
     * @tparam TProtocol 표 `Table`, 메시지 목록 `MessageTypes`, 등록 항목 `kOnlineEntry` 를 가진 키트 프로토콜 구조체
     */
    template <typename TClient, typename TProtocol>
    class OnlineProtocolClient : public OnlineClientService
    {
        friend TClient; // 파생 클라이언트만 이 기반을 세운다(다른 형식이 `TClient` 자리에 제 이름 대신 남의 이름을 적으면 컴파일 오류다)
        OnlineProtocolClient()
            : _tables{}
            , _pClient{ nullptr }
            , _requestIDAllocator{}
        {
        }

    public:
        /** @brief 이름표 @p TKey 메서드의 줄(`OnlineMethodDesc`)입니다. */
        template <typename TKey>
        using MethodOf = typename TProtocol::Table::template MethodOf<TKey>;

        /** @brief @p pClient 는 빌려 씁니다. `registerClientService( this )` 는 호출하는 쪽이 부릅니다(`OnlineSessionSubsystem` 이 맡습니다). */
        void initialize( OnlineServiceClient* pClient ) { _pClient = pClient; }

        /**
         * @brief @p request 를 보내고 요청 번호를 반환합니다.
         * @param key 재시도면 앞 결과의 `_idempotencyKey` 입니다. 비어 있고 메서드가 키를 요구하면 새로 만듭니다.
         */
        template <typename TKey>
        uint64 call( const typename MethodOf<TKey>::Request& request, const OnlineReplyDelegate<typename MethodOf<TKey>::Reply>& onReply, const NetIdempotencyKey& key = NetIdempotencyKey{} )
        {
            const NetIdempotencyKey usedKey = MethodOf<TKey>::kRequiresIdempotencyKey && key.isValid() == false ? NetIdempotencyKey::create() : key;
            const uint64            callID  = _requestIDAllocator.allocate();
            if ( _pClient == nullptr )
                return failCall<TKey>( callID, onReply, usedKey, OnlineError::kUnavailable );
            BitWriter body = BitWriter::makeSecret(); // 요청에 비밀번호 · 티켓이 실린다
            if ( TProtocol::MessageTypes::write( body, request ) == false )
                return failCall<TKey>( callID, onReply, usedKey, OnlineError::kInvalidRequest ); // 범위 밖 값 — 서버가 같은 본문을 거절한 것과 같은 결과다
            // 표에 먼저 넣는다 — `sendRequest` 가 그 자리에서 실패(멈춤 · 끊김)를 알려도 응답이 이 호출을 찾는다
            getTable<TKey>().emplace( callID, PendingCall<TKey>{ onReply, request, usedKey } );
            OnlineServiceClient::RequestParams params;
            params._idempotencyKey = usedKey;
            params._type           = MethodOf<TKey>::kAnonymous ? OnlineRequestType::Anonymous : OnlineRequestType::Session; // 세션 요청은 재접속 보류에 걸린다
            (void)_pClient->sendRequest( TProtocol::Table::template getIDOf<TKey>(), body, params,
                                         SW_DELEGATE_LAMBDA( OnlineServiceClient::ResponseDelegate, [this, callID]( const OnlineServiceClient::Response& response )
            { onResponse<TKey>( callID, response ); } ) );
            return callID;
        }

        /** @brief 본문이 없는 요청입니다. */
        template <typename TKey>
        uint64 call( const OnlineReplyDelegate<typename MethodOf<TKey>::Reply>& onReply, const NetIdempotencyKey& key = NetIdempotencyKey{} )
        {
            return call<TKey>( typename MethodOf<TKey>::Request{}, onReply, key );
        }

        // OnlineClientService
        const OnlineProtocolEntry& getProtocol() const final { return TProtocol::kOnlineEntry; }
        void                       onServicePush( uint16 type, BitReader& body ) final
        {
            PushVisitor visitor{ *static_cast<TClient*>( this ), body };
            (void)TProtocol::Table::visitPush( type, visitor );
        }

    protected:
        /**
         * @brief 보내지 않고 바로 끝내는 응답(파생이 쌓는 답)의 번호입니다. `call` 이 돌려주는 번호와 같은 순서에서 나와 겹치지 않습니다.
         * @details 호출 번호는 서비스 클라이언트의 요청 번호와 따로 센다 — 서비스 클라이언트가 없을 때(`initialize` 전)도 번호를 줘야 한다.
         */
        uint64 allocateRequestID() { return _requestIDAllocator.allocate(); }
        /** @brief `initialize` 로 받은 서비스 클라이언트입니다. 전에는 nullptr 입니다. */
        OnlineServiceClient* getServiceClient() const { return _pClient; }

        /** @brief 성공 응답(`OnlineResult::isOk`)마다 콜백 전에 불립니다. 캐시를 고치는 메서드만 파생이 오버로드합니다. */
        template <typename TKey>
        void onCallSucceeded( NetMessageKey<TKey>, const typename MethodOf<TKey>::Request& /*request*/, const typename MethodOf<TKey>::Reply& /*reply*/ )
        {
        }

    private:
        /** @brief 응답을 기다리는 호출 하나입니다. 응답이 올 때 캐시 훅이 요청을 보도록 요청을 함께 둡니다. */
        template <typename TKey>
        struct PendingCall
        {
            OnlineReplyDelegate<typename MethodOf<TKey>::Reply>   _onReply{};
            SW_NO_UNIQUE_ADDRESS typename MethodOf<TKey>::Request _request{};
            NetIdempotencyKey                                     _key{};
        };

        /** @brief 호출 번호 → 기다리는 호출입니다. 서비스 클라이언트는 요청마다 콜백을 정확히 한 번 부르므로(끊김 · 시한도 실패 응답이다) 응답으로만 빈다. */
        template <typename TKey>
        using PendingTable = unordered_map<uint64, PendingCall<TKey>>;
        using TableTuple   = typename TProtocol::Table::template MethodTuple<PendingTable>;

        struct PushVisitor
        {
            TClient&   _client;
            BitReader& _body;

            template <typename TKey>
            void visit()
            {
                typename TProtocol::Table::template PushOf<TKey>::Body body{};
                if ( TProtocol::MessageTypes::read( _body, body ) == LayoutReadResult::Ok )
                    _client.onPush( NetMessageKey<TKey>{}, body );
            }
        };

        template <typename TKey>
        PendingTable<TKey>& getTable()
        {
            return std::get<PendingTable<TKey>>( _tables );
        }

        /** @brief 보내지 않은 호출(서비스 클라이언트 없음 · 쓰지 못한 본문)을 @p errorCode 로 바로 콜백합니다. */
        template <typename TKey>
        uint64 failCall( uint64 callID, const OnlineReplyDelegate<typename MethodOf<TKey>::Reply>& onReply, const NetIdempotencyKey& key, uint16 errorCode )
        {
            OnlineResult<typename MethodOf<TKey>::Reply> result;
            result._requestID      = callID;
            result._method         = TProtocol::Table::template getIDOf<TKey>();
            result._idempotencyKey = key;
            result._errorCode      = errorCode;
            if ( onReply.isBound() )
                onReply( result );
            return callID;
        }

        template <typename TKey>
        void onResponse( uint64 callID, const OnlineServiceClient::Response& response )
        {
            using Reply                   = typename MethodOf<TKey>::Reply;
            PendingTable<TKey>& table     = getTable<TKey>();
            const auto          pendingIt = table.find( callID );
            if ( pendingIt == table.end() )
                return;
            PendingCall<TKey> pending = std::move( pendingIt->second );
            table.erase( pendingIt );
            OnlineResult<Reply> result;
            result._requestID       = callID;
            result._method          = TProtocol::Table::template getIDOf<TKey>();
            result._idempotencyKey  = pending._key;
            result._errorCode       = response._errorCode;
            result._bConnectionLost = response._status == NetRequestStatus::ConnectionLost ? SW_TRUE : SW_FALSE;
            if ( response.isOk() == false && response._bodySize > 0 )
                result._errorDetail.assign( response._pBody, response._pBody + response._bodySize ); // 공통 오류의 자세한 몸(기다릴 시간, 상점 주소)
            if ( response.isOk() )
            {
                BitReader body( response._pBody, response._bodySize );
                if ( TProtocol::MessageTypes::read( body, result._reply ) != LayoutReadResult::Ok )
                {
                    result._reply     = Reply{};
                    result._errorCode = OnlineError::kUnavailable; // 같은 스키마 해시인데 못 읽었다. 키트 결과로 꾸미지 않고 일시 장애로 알린다
                }
            }
            if ( result.isOk() )
                static_cast<TClient*>( this )->onCallSucceeded( NetMessageKey<TKey>{}, pending._request, result._reply );
            if ( pending._onReply.isBound() )
                pending._onReply( result );
        }

    private:
        TableTuple           _tables;
        OnlineServiceClient* _pClient;
        IDAllocator<uint64>  _requestIDAllocator;
    };
} // namespace sw
