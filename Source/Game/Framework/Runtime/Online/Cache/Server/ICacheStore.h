/**
 * @file ICacheStore.h
 * @brief 휘발성 저장 계약을 정의합니다.
 * @details 만료가 있는 키-값, 원자 증감, 비교 후 쓰기, 정렬 집합(순위표), 발행/구독을 지원한다.
 *          요청을 맡기고(`submit`) 답을 회수한다(`pollReplies`).
 *          자체 서버가 Redis/Valkey 를 세션, 순위, 팬아웃에 쓰고 RDB 를 원본으로 두는 것과 같은 경계이다.
 *
 *          - 잃어도 되는 것만 둔다. 원본은 `ServiceStore` 이다. 캐시를 통째로 잃어도 영속 데이터는 맞아야 한다.
 *            거래의 원본은 영속 원장 트랜잭션이고, 캐시 임대는 "같은 계정의 동시 거래를 일찍 거절"하는 최적화일 뿐이다.
 *            그래서 트랜잭션과 버전이 없고, 모든 값에 만료를 줄 수 있다.
 *          - 키는 ASCII(`[0-9a-z_.:/-]`, 256 B 이하)이다. 드라이버가 배포 접두를 붙인다.
 *          - 점수는 정수(±2^53)이다. RESP 서버의 점수는 배정밀도라 그 범위 안에서만 정확하다.
 *            같은 점수는 멤버 이름의 바이트 역순으로 정렬해, 순위표의 "큰 것부터"와 같은 방향이 되게 한다.
 *          - 발행/구독은 최대 한 번 배달한다. 구독 전이나 끊긴 동안의 메시지는 없다. 놓치면 안 되는 것은 영속 저장에 두고 다시 읽어야 한다.
 *          - 답은 한 앞 안에서 맡긴 순서대로 온다. 한 앞은 서비스 스레드 하나가 맡기고 회수한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Serialization/Serializer/SecretText.h"

#include "Game/Framework/Runtime/Online/Service/OnlineLimit.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class CacheServerBus;
    class MemoryCacheDatabase;
    class ICacheStore;
    struct CacheReply;
    template <typename TRecord>
    class CacheRecordTable;

    /**
     * @class CacheValue
     * @brief 휘발 저장소에 놓이는 값 하나의 바이트입니다. 손으로 짓지 못한다 — 값 형식(`CacheRecordTable` · `CacheValue::makeID` 류)이 만들고, 비교 후 쓰기의
     *        "지금 값" 은 읽은 답(`of`)에서 그대로 가져온다(옛 빌드가 쓴 바이트도 같은 바이트로 견준다).
     * @details 서비스가 바이트를 손으로 짜고 읽으면 판 · 범위 · 깨진 값 처리가 값마다 달랐다(저장소 레코드 표 `ServiceRecordTable` 과 같은 까닭).
     */
    REFLECT( DevReflect )
    class SW_GAME_API CacheValue
    {
    public:
        REFLECT_BODY( DevReflect );
        CacheValue() = default;

        /** @brief 답이 든 값입니다(비교 후 쓰기의 기대 값으로 쓴다). */
        static CacheValue of( const CacheReply& reply );

        /** @brief id 하나의 값입니다(가변 정수). 0 은 짓지 않습니다. 부르는 쪽 id 는 0 을 내지 않습니다(단언). */
        static CacheValue makeID( uint64 id );
        /** @brief 답의 id 를 읽습니다. 없거나 깨졌거나 0 이면 false 이고 @p outID 는 그대로입니다. */
        [[nodiscard]] static bool readID( const CacheReply& reply, uint64& outID );
        /** @brief 있음 표시입니다. 값의 뜻은 없고 키가 있는지만 봅니다(조건부 쓰기 `IfAbsent` 의 자리 잡기). */
        static CacheValue makeMarker();
        /** @brief Increment 가 쓴 정수 셈을 읽습니다. 없거나 정수 글이 아니면 false 입니다. */
        [[nodiscard]] static bool readCounter( const CacheReply& reply, int64& outValue );

        bool empty() const { return _bytes.empty(); }
        bool operator==( const CacheValue& other ) const { return _bytes.isEqual( other._bytes ); }
        bool operator!=( const CacheValue& other ) const { return _bytes.isEqual( other._bytes ) == false; }

    private:
        explicit CacheValue( SecretBytes bytes )
            : _bytes{ std::move( bytes ) }
        {
        }

    private:
        friend struct CacheRequest;
        template <typename TRecord>
        friend class CacheRecordTable;

        PROPERTY( NoSave )
        SecretBytes _bytes{}; ///< 세션 자료가 실린다. 값은 복사되므로 복사본도 사라질 때 지운다. 테스트만 개발 구성 칸으로 읽는다
    };

    // 휘발성 저장 호출의 결과는 영속 저장소와 같은 `ServiceStoreResult` 다. 뜻도 같다(NotFound = 키 · 멤버 없음, Conflict = 조건 어긋남, Invalid = 키 규칙 · 상한 · 점수 범위 위반).
    // 깨진 레코드 값은 `Corrupt` 가 아니다. 레코드 표 읽기(`CacheRecordTable::decode`)가 없는 것으로 보고 false 를 돌려준다(캐시는 다시 만든다).

    /** @brief `Set` 의 조건입니다. */
    ENUM()
    enum class CacheCondition : uint8
    {
        Always = 0,
        IfAbsent,  ///< 없을 때만(임대 얻기)
        IfPresent, ///< 있을 때만
    };

    // 연산의 목록이다. 칸은 이름, 맡기기 전에 검사하는 칸(`CacheRequest::isWellFormed` — `ICacheStore.cpp` 의 `isWellFormed<칸>` 에서만 펼친다),
    // 키의 종류(값 · 정렬 집합 · 채널. 메모리 저장소가 `MemoryCacheStore.cpp` 의 `execute<종류>` 로 가른다)다.
    // 열거자(`CacheOperation`) · 요청 검사 · 키 종류 갈래가 여기서 나온다 — 연산을 더하면 여기 한 줄이고, 그 연산이 하는 일은 저장소마다의 갈래에 적는다
    // (메모리 `MemoryCacheDatabase::execute<종류>` 의 갈래 하나, RESP `RESPCacheStore::OperationOps` 의 줄 하나). 요청을 짓는 `CacheRequest::make<연산>` 도 함께 더한다.
    // clang-format off
#define SW_CACHE_OPERATION_LIST( X )                                                                                                                    \
    X( Get,             KeyOnly,     Value   )                                                                                                          \
    X( Set,             TTL,         Value   ) /* _value, _ttl(0 이면 만료 없음), _condition */                                                         \
    X( Erase,           KeyOnly,     Value   )                                                                                                          \
    X( CompareAndSet,   TTL,         Value   ) /* 지금 값이 _expected 일 때만 _value 로(임대 연장), 만료는 _ttl 로 */                                   \
    X( CompareAndErase, KeyOnly,     Value   ) /* 지금 값이 _expected 일 때만 지운다(임대 해제. 다른 쪽의 임대를 지우지 않는다) */                      \
    X( Increment,       TTL,         Value   ) /* _delta 를 더하고 새 값(_integer). 새로 생긴 키면 _ttl 을 설정한다(고정 창 카운터) */                  \
    X( DecrementClamped, Count,      Value   ) /* 있는 셈에서 _delta(양수)를 빼되 0 아래로 내리지 않고 새 값(_integer). 없는 키는 만들지 않는다(NotFound) */ \
    X( Expire,         KeyOnly,     Value   ) /* 만료를 _ttl 로 다시(0 이하면 바로 지운다) */                                                          \
    X( ScoreSet,        MemberScore, Score   ) /* 정렬 집합 _key 의 _member 점수를 _score 로 */                                                         \
    X( ScoreAdd,        MemberScore, Score   ) /* _member 점수에 _score 를 더하고 새 점수(_integer · _score) */                                         \
    X( ScoreRemove,     Member,      Score   )                                                                                                          \
    X( ScoreRank,       Member,      Score   ) /* 큰 것부터 0 기준 순위(_integer)와 점수(_score). 없으면 NotFound */                                    \
    X( ScoreRange,      Range,       Score   ) /* 큰 것부터 [_offset, _offset + _count) 의 멤버 · 점수(_listMember) */                                  \
    X( Publish,         KeyOnly,     Publish ) /* 채널 _key 에 _value 를 발행한다. 받은 구독자 수(_integer, 서버 전체)를 돌려준다 */
    // clang-format on

#define SW_CACHE_OPERATION_ENUMERATOR( id, carried, keyType ) id,
    /** @brief 연산 종류입니다(`SW_CACHE_OPERATION_LIST`). */
    ENUM()
    enum class CacheOperation : uint8
    {
        SW_CACHE_OPERATION_LIST( SW_CACHE_OPERATION_ENUMERATOR )
        Count,
    };
#undef SW_CACHE_OPERATION_ENUMERATOR

    /** @brief 요청 하나입니다. `make*` 로 만듭니다. */
    REFLECT( DevReflect )
    struct SW_GAME_API CacheRequest
    {
        REFLECT_BODY( DevReflect );
        string         _key{};
        string         _member{};
        Duration       _ttl{};
        int64          _delta{ 0 };
        int64          _score{ 0 };
        int32          _offset{ 0 };
        int32          _count{ 0 };
        CacheCondition _condition{ CacheCondition::Always };
        CacheOperation _operation{ CacheOperation::Get };

        static CacheRequest makeGet( string_view key );
        static CacheRequest makeSet( string_view key, CacheValue value, Duration ttl, CacheCondition condition = CacheCondition::Always );
        static CacheRequest makeErase( string_view key );
        static CacheRequest makeCompareAndSet( string_view key, CacheValue expected, CacheValue value, Duration ttl );
        static CacheRequest makeCompareAndErase( string_view key, CacheValue expected );
        static CacheRequest makeIncrement( string_view key, int64 delta, Duration ttlWhenCreated );
        /**
         * @brief 있는 셈에서 @p count(양수)를 빼되 0 아래로 내리지 않습니다. 없는 키는 만들지 않고(NotFound) 만료도 그대로입니다.
         * @details `makeIncrement` 에 음수를 주면 없는 키가 음수로 생겨 뒤에 더한 몫을 삼킨다(좌석 예약 셈, 감사 6D-3). RESP 앞은 WATCH 로 견줘 쓰므로
         *          그 사이 다른 곳이 셈을 바꾸면 Conflict 다 — 부른 쪽이 다시 맡긴다.
         */
        static CacheRequest makeDecrementClamped( string_view key, int64 count );
        static CacheRequest makeExpire( string_view key, Duration ttl );
        static CacheRequest makeScoreSet( string_view key, string_view member, int64 score );
        static CacheRequest makeScoreAdd( string_view key, string_view member, int64 delta );
        static CacheRequest makeScoreRemove( string_view key, string_view member );
        static CacheRequest makeScoreRank( string_view key, string_view member );
        static CacheRequest makeScoreRange( string_view key, int32 offset, int32 count );

        /** @brief 키 규칙, 크기, 점수 범위를 검사합니다. 구현이 맡기기 전에 부르며, 어긋나면 Invalid 답을 냅니다. */
        bool isWellFormed() const;
        /** @brief 키가 키 규칙(`[0-9a-z_.:/-]`, 1..256 B)을 지키면 true 입니다. */
        static bool isValidKey( string_view key );

    private:
        friend class ICacheStore;
        friend class MemoryCacheDatabase; // 메모리 저장소의 표 — 앞(`MemoryCacheStore`)이 아닌 별 형식이다
        friend class CacheServerBus;      // 버스 봉투(판 · 보낸 서버 · 순번 + 버스 메시지)를 발행한다 — 버스 메시지는 `ServerBusTopic` 이 형식으로 짓는다

        static CacheRequest makePublish( string_view channel, vector<uint8> messageBytes );

        PROPERTY( NoSave )
        SecretBytes _value{}; ///< `CacheValue::_bytes` 와 같다. 테스트만 개발 구성 칸으로 쓴다
        SecretBytes _expected{};
    };

    /** @brief 답 하나입니다. */
    REFLECT( DevReflect )
    struct CacheReply
    {
        REFLECT_BODY( DevReflect );
        /** @brief 정렬 집합의 멤버 하나입니다. */
        struct ScoredMember
        {
            string _member{};
            int64  _score{ 0 };
        };

        vector<ScoredMember> _listMember{};
        uint64               _requestID{ 0 };
        int64                _integer{ 0 };
        int64                _score{ 0 };
        ServiceStoreResult   _result{ ServiceStoreResult::Ok };
        CacheOperation       _operation{ CacheOperation::Get };

        /** @brief 앞에 닿지 못한 답입니다(라우터가 내려갔거나 맡기지 못했다). */
        static CacheReply makeUnavailable()
        {
            CacheReply reply;
            reply._result = ServiceStoreResult::Unavailable;
            return reply;
        }

    private:
        friend class CacheValue;
        friend class ICacheStore;
        friend class MemoryCacheDatabase; // 메모리 저장소의 표 — 앞(`MemoryCacheStore`)이 아닌 별 형식이다
        template <typename TRecord>
        friend class CacheRecordTable;

        PROPERTY( NoSave )
        SecretBuffer _value{}; ///< Get 의 값(세션 자료가 실린다). 값 형식이 읽는다. 복사가 막혀 답은 옮기기만 한다. 테스트만 개발 구성 칸으로 읽고 쓴다
    };

    /** @brief 구독한 채널에 온 메시지입니다. */
    REFLECT( DevReflect )
    struct CacheMessage
    {
        REFLECT_BODY( DevReflect );
        string _channel{};

    private:
        friend class ICacheStore;
        friend class MemoryCacheDatabase; // 메모리 저장소의 표 — 앞(`MemoryCacheStore`)이 아닌 별 형식이다
        friend class CacheServerBus;

        PROPERTY( NoSave )
        SecretBuffer _bytes{}; ///< 버스 메시지가 실린다. 답과 같이 옮기기만 한다. 테스트만 개발 구성 칸으로 읽는다
    };

    /**
     * @class ICacheStore
     * @brief 휘발성 저장의 앞입니다. 서비스 스레드 하나가 맡기고 거둡니다.
     * @details 구현은 `MemoryCacheStore`(서버 한 대와 테스트)와 RESP 구현(Game_Server_CacheStore)이 있다.
     *          서비스는 `pollReplies` 나 `pollMessages` 를 직접 부르지 않고 `host.getCacheRouter()` 를 쓴다.
     *          직접 부르면 앞 전체의 답을 꺼내므로, 소비자가 둘이면 서로의 답을 가져간다.
     */
    class SW_GAME_API ICacheStore
    {
    public:
        static constexpr int64 kMaxAbsScore = 1ll << 53;

        ICacheStore()          = default;
        virtual ~ICacheStore() = default;

        ICacheStore( const ICacheStore& )            = delete;
        ICacheStore& operator=( const ICacheStore& ) = delete;

        /** @brief 요청을 맡기고 요청 id 를 반환합니다. id 는 1 부터 시작하며 답의 `_requestID` 와 같습니다. */
        virtual uint64 submit( const CacheRequest& request ) = 0;
        /** @brief 끝난 답을 @p outListReply 뒤에 붙이고, 붙인 수를 반환합니다. */
        virtual int32 pollReplies( vector<CacheReply>& outListReply ) = 0;

        virtual void  subscribe( string_view channel )                     = 0;
        virtual void  unsubscribe( string_view channel )                   = 0;
        virtual int32 pollMessages( vector<CacheMessage>& outListMessage ) = 0;

        /** @brief 요청을 받았지만 아직 회수하지 않은 답의 수를 반환합니다. */
        virtual int32 getPendingCount() const = 0;
        /** @brief 남은 요청은 Unavailable 로 답하고 구독을 풉니다. 그 뒤에 맡긴 요청도 Unavailable 입니다. */
        virtual void shutdown() = 0;

    protected:
        // 값 바이트는 저장소 구현(이 형식의 파생)만 옮긴다 — 서비스 코드는 값 형식으로만 짓고 읽는다
        static const SecretBytes& accessValue( const CacheRequest& request ) { return request._value; }
        static const SecretBytes& accessExpected( const CacheRequest& request ) { return request._expected; }
        static SecretBuffer&      accessValue( CacheReply& reply ) { return reply._value; }
        static SecretBuffer&      accessBytes( CacheMessage& message ) { return message._bytes; }
    };
} // namespace sw
