/**
 * @file NetRequestServer.h
 * @brief 서비스 요청-응답의 서버 쪽(`NetRequestServer`)입니다. 와이어 형식과 요청 · 응답 형식은 `NetRequestClient.h` 에 있습니다.
 * @details 멱등 기억의 만료 큐(deque) · 비밀 버퍼 같은 서버 상태를 클라이언트 헤더에서 떼어, 클라이언트만 쓰는 쪽(`OnlineServiceClient.h`)이 그것을 읽지 않게 한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/OnceInit.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Container/deque.h"
#include "Core/Container/pair.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Hash/Hash.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Time/TimePoint.h"

#include "Foundation/Network/Message/NetRequestClient.h"

namespace sw
{
    /**
     * @class NetRequestServer
     * @brief 메서드마다 처리기 하나를 두고, 요청 헤더를 읽어 멱등 키를 확인한 뒤 처리기를 호출합니다.
     * @details 이미 끝난 키면 기억해 둔 응답을 돌려주고, 진행 중인 키면 그 응답을 함께 받게 한다.
     *          멱등 범위는 (주체, 메서드, 키)다. 주체는 로그인 키트가 `setPrincipal` 로 붙인다. 그래야 끊겼다가 다시 붙은 연결의 재시도가 같은 키로 잡힌다.
     *          주체가 0이면 범위는 연결이다(재접속 뒤에는 잡히지 않으므로 상태를 바꾸는 메서드는 로그인 뒤에만 연다).
     *          잠금 순서는 `_mutex` 를 푼 뒤에 엔드포인트의 연결 잠금을 잡는 것이다. `sendResponse` 는 `_writerMutex`, 엔드포인트 잠금 순서로 잡는다.
     */
    class SW_API NetRequestServer
    {
    public:
        NetRequestServer();

        void initialize( StreamMessageEndpoint* pEndpoint, const NetRequestServerDesc& settings );
        void shutdown();

        /** @brief 메서드에 처리기를 등록합니다. 이미 등록된 메서드면 오류 로그를 남기고 false 를 반환하며 앞 처리기를 그대로 둡니다(키트 둘이 같은 번호를 쓰는 조립). */
        [[nodiscard]] bool registerMethod( uint16 method, const NetRequestFunction& function );
        void               unregisterMethod( uint16 method );
        void               setPrincipal( StreamConnectionHandle handle, uint64 principalID );

        /**
         * @brief 응답합니다(어느 스레드에서나 가능). 이미 응답했으면 false 를 반환합니다.
         * @details 멱등 키가 있으면 @p retention 이 `Keep` 일 때 응답을 기억하므로, 연결이 닫혔어도 재시도가 받습니다. `Discard` 이면 키를 비워 재시도를 다시 처리합니다.
         */
        bool respond( const NetRequestToken& token, NetRequestStatus status, const uint8* pBody, int32 bodySize, NetResponseRetention retention = NetResponseRetention::Keep );
        /** @brief 클라이언트가 취소했는지 반환합니다. 오래 걸리는 처리기가 중간에 확인합니다. */
        bool isCancelled( const NetRequestToken& token ) const;

        /** @brief Request 와 Cancel 프레임이면 처리하고 true 를 반환합니다. */
        [[nodiscard]] bool handleFrame( StreamConnectionHandle handle, StreamFrameKind kind, const uint8* pBody, int32 bodySize );
        void               onConnectionClosed( StreamConnectionHandle handle );
        /** @brief 멱등 기억의 수명을 정리합니다. */
        void update();

    private:
        /** @brief 멱등 범위입니다. (주체, 메서드, 키)이며, 주체가 0이면 연결(packed)이 대신하고 `_bConnectionScope` 를 켭니다. */
        struct ScopeKey
        {
            uint64 _owner{ 0 };
            uint64 _keyHigh{ 0 };
            uint64 _keyLow{ 0 };
            uint16 _method{ 0 };
            uint8  _bConnectionScope{ SW_FALSE };

            bool operator==( const ScopeKey& other ) const;
            /** @brief 키의 해시입니다(`unordered_map` 의 기본 해시 `DefaultHash` 가 부릅니다). */
            [[nodiscard]] uint64 computeHash() const;
        };
        struct RequestKey
        {
            uint64 _handlePacked{ 0 };
            uint64 _requestID{ 0 };

            bool operator==( const RequestKey& other ) const { return _handlePacked == other._handlePacked && _requestID == other._requestID; }
            /** @brief 키의 해시입니다(`unordered_map` 의 기본 해시 `DefaultHash` 가 부릅니다). */
            [[nodiscard]] uint64 computeHash() const { return Hash::compute<HashAlgorithm::Local>( _handlePacked, _requestID ); }
        };
        struct InFlight
        {
            NetRequestToken _token{};
            ScopeKey        _scope{};
            uint8           _bIdempotent{ SW_FALSE };
            uint8           _bCancelled{ SW_FALSE };
        };
        struct IdempotencyEntry
        {
            SecretBuffer            _body{};       ///< 기억한 응답(로그인 답의 토큰이 실린다). 내보낼 때 지운다
            vector<NetRequestToken> _listWaiter{}; ///< 처리 중에 같은 키로 온 요청. 첫 응답을 함께 받는다.
            MonotonicNanoseconds    _expireTime{};
            NetRequestStatus        _status{ NetRequestStatus::Ok };
            uint8                   _bInProgress{ SW_FALSE }; ///< 처리기가 아직 응답하지 않았다.
            uint8                   _bDone{ SW_FALSE };
        };

        /** @brief 요청 프레임의 머리(id · 메서드 · 시한 · 멱등 키 · 추적 id)와 몸의 위치입니다. */
        struct RequestHeader
        {
            NetIdempotencyKey _key{};
            LogTraceID        _traceID{};
            uint64            _requestID{ 0 };
            Duration          _timeout{};
            const uint8*      _pPayload{ nullptr };
            int32             _payloadSize{ 0 };
            uint16            _method{ 0 };
        };
        /** @brief 요청 하나를 받을지 정한 결과입니다. 잠금 안에서 정하고 잠금 밖에서 따른다. */
        struct RequestAdmission
        {
            enum class Action : uint8
            {
                Dispatch = 0, ///< 처리기를 부른다
                Reply,        ///< 바로 답한다(모르는 메서드 · 과부하 · 기억한 응답)
                Wait,         ///< 처리 중인 같은 키 — 첫 응답을 같이 받는다
                Closed        ///< 꺼진 서버다(`shutdown` 뒤, `initialize` 전). 설정도 끝점도 없어 버린다
            };
            NetRequestContext  _context{};
            SecretBuffer       _replyBytes{};
            NetRequestFunction _function{};
            NetRequestStatus   _replyStatus{ NetRequestStatus::Ok };
            Action             _action{ Action::Dispatch };
        };

        /** @brief 취소 프레임: 처리 중인 그 요청에 취소 표시를 남깁니다(처리기가 `isCancelled` 로 본다). */
        void handleCancelFrame( StreamConnectionHandle handle, const uint8* pBody, int32 bodySize );
        /** @brief 요청 프레임의 머리를 읽습니다. 깨졌으면 false 이고, 그때 `_requestID` 는 읽은 만큼(못 읽었으면 0)입니다. */
        [[nodiscard]] static bool readRequestHeader( const uint8* pBody, int32 bodySize, RequestHeader& outHeader );
        /** @brief 메서드 · 처리 중 수 · 멱등 키로 요청을 받을지 정하고, 받으면 처리 중 목록에 올립니다(`_mutex` 를 잡는다). */
        RequestAdmission acceptRequest( StreamConnectionHandle handle, const RequestHeader& header );
        void             sendResponse( StreamConnectionHandle handle, uint64 requestID, NetRequestStatus status, const uint8* pBody, int32 bodySize );
        void             evictIdempotencyLocked( MonotonicNanoseconds now ) SW_REQUIRES_LOCK( _mutex );

    private:
        mutable mutex                                             _mutex;
        unordered_map<uint16, NetRequestFunction> _mapHandler     SW_GUARDED_BY( _mutex );
        unordered_map<uint32, InFlight> _mapInFlight              SW_GUARDED_BY( _mutex ); ///< 일련번호에서 처리 중인 요청으로 가는 맵.
        unordered_map<RequestKey, uint32> _mapSerialByRequest     SW_GUARDED_BY( _mutex );
        unordered_map<uint64, int32> _mapInFlightCount            SW_GUARDED_BY( _mutex ); ///< 연결에서 처리 중인 요청 수로 가는 맵.
        unordered_map<uint64, uint64> _mapPrincipal               SW_GUARDED_BY( _mutex ); ///< 연결에서 주체로 가는 맵.
        unordered_map<ScopeKey, IdempotencyEntry> _mapIdempotency SW_GUARDED_BY( _mutex );
        deque<pair<ScopeKey, MonotonicNanoseconds>> _listExpiry   SW_GUARDED_BY( _mutex ); ///< 끝난 기억의 만료 순서.
        mutex                                                     _writerMutex;
        BitWriter _writer                                         SW_GUARDED_BY( _writerMutex ); ///< 비밀 쓰개(`BitWriter::makeSecret`)다. 로그인 응답의 세션 토큰이 지나가므로 다시 쓸 때 · 사라질 때 지운다.
        OnceInit<NetRequestServerDesc> _settings                  SW_GUARDED_BY( _mutex );       ///< initialize 가 정하고 shutdown 이 놓는다. 없으면 꺼진 서버라 요청을 받지 않는다(`RequestAdmission::Action::Closed`).
        OnceInit<StreamMessageEndpoint*> _pEndpoint               SW_GUARDED_BY( _writerMutex ); ///< initialize 가 정하고 shutdown 이 놓는다. 보내기가 잠금 밖의 respond 에서 오므로 보내기와 같은 잠금 아래에서만 만진다.
        IDAllocator<uint32> _serialAllocator                      SW_GUARDED_BY( _mutex );
        int64 _idempotencyBodyBytes                               SW_GUARDED_BY( _mutex ); ///< 끝난 기억의 응답 본문 바이트 합(`_maxIdempotencyBytes` 와 견준다)
    };
} // namespace sw
