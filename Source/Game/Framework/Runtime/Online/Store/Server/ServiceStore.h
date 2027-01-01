/**
 * @file ServiceStore.h
 * @brief 서비스(계정, 경제, 거래)의 저장 계약을 정의합니다.
 * @details (테이블, 키)로 레코드(바이트와 버전)를 찾고, 조건부 쓰기를 트랜잭션으로 묶고, 키 범위를 읽는다.
 *          이 모든 것을 저장소 스레드에서 도는 "작업"으로 요청하는 비동기 인터페이스도 여기서 정의한다.
 *
 *          - 버전(`ServiceRecord::_version`)은 저장소 전체에서 커밋마다 오르는 수이다. 지웠다 다시 만든 키도 옛 버전을 다시 받지 않으므로 ABA 가 없다. 빈틈은 있어도 된다.
 *          - 쓰기는 모두 트랜잭션이다. 쓰기마다 기대 버전을 준다. `kAnyVersion` 은 조건 없음이고, `kAbsentVersion` 은 "없어야 한다"이다.
 *            하나라도 어긋나면 아무것도 쓰지 않고 `Conflict` 를 반환한다. `requireVersion` 은 쓰지 않고 버전만 본다. 읽은 값이 그새 바뀌지 않았는지 확인할 때 쓴다.
 *            `requireRange` 는 목록 읽기 하나가 지금도 같은 결과(키 · 버전 순서열)인지 본다 — 그사이 범위에 든 레코드(팬텀)를 막는다. 저장소는 같은 트랜잭션 안에서 다시 읽어 견준다.
 *          - `Unavailable` 은 "적용됐는지 모른다"를 포함한다. 돈이나 아이템이 움직이는 커밋은 같은 트랜잭션에 멱등 기록(`ServiceIdempotency`)을 넣어 결과를 가려야 한다.
 *          - 키는 ASCII(`[0-9a-z_./-]`, 256 B 이하)이고 순서는 바이트 사전순이다. 숫자는 `ServiceKeyUtil::appendHex64`(고정 16자)로 써야 순서가 맞는다.
 *            테이블 이름은 `hashed_string` 이라 대소문자를 가리지 않으므로 소문자로만 쓴다.
 *          - 비동기: 서비스는 저장 왕복 하나를 `ServiceStoreJob` 로 묶어 `submit` 한다.
 *            `run` 은 저장소 스레드에서 돌고(동기 연결 API), `complete` 는 맡긴 스레드가 `pollCompletions` 를 부를 때 돈다.
 *            게임 스레드와 네트워크 스레드는 DB 를 기다리지 않는다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Log/LogRecord.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Clock.h"
#include "Core/Time/Deadline.h"

#include "Engine/Data/Serialization/Serializer/SecretText.h"

#include "Game/Framework/Runtime/Online/Service/OnlineLimit.h"
#include "Game/Framework/Runtime/Online/Service/OnlineServerKitName.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class IServiceStoreConnection;
    class ServiceIndexTable;
    class ServiceLinkTable;
    class ServiceOpaqueTable;
    class ServiceReadSetConnection;
    template <typename TRecord>
    class ServiceRecordTable;

    /** @brief 저장소 호출의 결과입니다. */
    ENUM()
    enum class ServiceStoreResult : uint8
    {
        Ok = 0,
        NotFound,    ///< 읽기에서 키가 없다
        Conflict,    ///< 커밋에서 기대 버전이 어긋났다(아무것도 쓰지 않았다). SQL 의 직렬화 실패도 이것이다(다시 읽고 다시 하면 된다 — `ServiceCommitRunner::run`)
        Unavailable, ///< 저장소에 닿지 못했다. 커밋이라면 적용됐는지 모른다
        Invalid,     ///< 빈 테이블이나 키, 키 규칙이나 상한 위반, 한 트랜잭션에 같은 키 둘, 표 형식으로 쓰지 못한 값
        Corrupt,     ///< 읽은 값이 표 형식으로 읽히지 않는다(`ServiceRecordTable::read` 가 오류 로그를 남겼다). 없는 것과 다르다 — 부르는 쪽은 요청을 실패로 돌려준다
    };

    /** @brief `ServiceStoreResult` 의 판정입니다. */
    struct ServiceStoreResultInfo
    {
        /** @brief 읽기가 답을 받았으면 true 입니다. 없는 키(`NotFound`)도 답이고, 그 밖(장애 · 손상)은 요청을 실패로 돌려준다. */
        [[nodiscard]] static constexpr bool isReadAnswered( ServiceStoreResult result ) { return result == ServiceStoreResult::Ok || result == ServiceStoreResult::NotFound; }
    };

    /**
     * @brief 레코드 하나입니다. 값 바이트는 표 형식(`ServiceRecordTable` 등)과 저장소 구현(`IServiceStoreConnection` 의 파생)만 만진다.
     * @details 서비스가 바이트를 손으로 짜고 읽으면 칸 배치 · 판 · 손상 처리가 레코드마다 달라졌다(판 공유 · 판 없음 · 모르는 칸 소실 · 깨진 값을 없음으로 읽기).
     */
    struct ServiceRecord
    {
        static constexpr uint64 kAnyVersion    = ~0ull; ///< 쓰기 조건 없음
        static constexpr uint64 kAbsentVersion = 0;     ///< "없어야 한다" 조건이다. 읽은 버전이 이 값이면 레코드가 없다는 뜻이다

        string _key{}; ///< `listRecords` 만 채운다
        uint64 _version{ kAbsentVersion };

    private:
        template <typename TRecord>
        friend class ServiceRecordTable;
        friend class ServiceLinkTable;
        friend class ServiceOpaqueTable;
        friend class IServiceStoreConnection;

        SecretBytes _bytes{}; ///< 계정 레코드의 비밀번호 해시 · 세션 토큰 요약이 실린다. 복사본도 사라질 때 지운다
    };

    /** @brief 목록 읽기 하나의 질의 값입니다(`IServiceStoreConnection::listRecords`). 문자열은 보기라 부르는 동안만 유효하다. */
    struct ServiceListQuery
    {
        string_view _keyPrefix{};
        string_view _cursorKey{};   ///< 비어 있지 않으면 이 키 다음부터(오름차순) 또는 이전부터(내림차순) 읽는다. 이 키 자체는 뺀다
        int32       _maxCount{ 0 }; ///< 1 이상 `OnlineLimit::kMaxListPage` 이하
        SortOrder   _order{ SortOrder::Ascending };

        /**
         * @brief 읽을 수 있는 질의인지입니다. 개수는 1 이상 `OnlineLimit::kMaxListPage` 이하이고, 접두어 · 커서는 키 길이 상한 안이다(키 규칙은 지나지 않는다 — 빈 접두어는 표 전체).
         * @details 읽기(메모리 · SQL `listRecords`)와 범위 조건(`ServiceTransaction::isWellFormed` 의 RequireRange)이 같은 판정을 쓴다.
         */
        [[nodiscard]] bool isWellFormed() const
        {
            const size_t maxSize      = static_cast<size_t>( OnlineLimit::kMaxKeySize );
            const bool   bCountInside = 1 <= _maxCount && _maxCount <= OnlineLimit::kMaxListPage;
            const bool   bSizeInside  = _keyPrefix.size() <= maxSize && _cursorKey.size() <= maxSize;
            return bCountInside && bSizeInside;
        }
    };

    /** @brief 트랜잭션의 쓰기 하나입니다. 조건일 수도 있습니다. */
    REFLECT( DevReflect )
    struct ServiceWrite
    {
        REFLECT_BODY( DevReflect );
        ENUM()
        enum class Type : uint8
        {
            Put = 0,
            Erase,
            Require,      ///< 쓰지 않고 판만 본다
            RequireRange, ///< 쓰지 않고 목록 읽기 하나(`_key` 가 접두어, `_range`)가 지금도 같은 결과인지 본다 — 범위의 판이다
        };

        /** @brief 범위 조건(`Type::RequireRange`)의 목록 읽기 인자와 그때 본 결과의 지문입니다. */
        struct Range
        {
            string    _cursorKey{};
            uint64    _digest{ 0 }; ///< `ServiceTransaction::computeRangeDigest` — 읽은 레코드의 키 · 버전 순서열
            int32     _maxCount{ 0 };
            SortOrder _order{ SortOrder::Ascending };

            /** @brief 같은 인자(커서 · 개수 · 방향)의 읽기인지입니다. 지문은 견주지 않는다. */
            bool isSameQuery( const Range& other ) const { return _cursorKey == other._cursorKey && _maxCount == other._maxCount && _order == other._order; }
        };

        string        _key{};
        hashed_string _table{};
        Range         _range{};
        uint64        _expectedVersion{ ServiceRecord::kAnyVersion };
        Type          _type{ Type::Put };

    private:
        friend class ServiceTransaction;
        friend class IServiceStoreConnection;

        PROPERTY( NoSave )
        SecretBytes _bytes{}; ///< `ServiceRecord::_bytes` 와 같다. 테스트만 개발 구성 칸으로 읽는다
    };

    /**
     * @class ServiceTransaction
     * @brief 한 번에 적용할 쓰기와 조건의 그룹(트랜잭션)입니다.
     */
    class SW_GAME_API ServiceTransaction
    {
    public:
        /** @brief 한 트랜잭션의 쓰기(put · erase) 상한입니다. 버전 조건(`requireVersion`)은 세지 않는다 — 읽기 집합 연결(`ServiceReadSetConnection`)이 읽은 만큼 덧붙이므로, 함께 세면 쓰기를 상한까지 짠 일(정산 페이지 · 죽은 신청 지우기)이 커밋에서 Invalid 였다. */
        static constexpr int32 kMaxWriteCount = 64;
        /** @brief 한 트랜잭션의 버전 조건 상한입니다(부르는 쪽이 건 것 + 읽기 집합이 덧붙인 것). */
        static constexpr int32 kMaxConditionCount = 256;

        ServiceTransaction();

        /** @brief 레코드 하나를 씁니다. 값이 표 형식으로 쓰이지 않으면(선언 범위 밖) 오류를 남기고 이 트랜잭션의 커밋이 `Invalid` 다. */
        template <typename TRecord>
        void put( const ServiceRecordTable<TRecord>& table, string_view key, const typename ServiceRecordTable<TRecord>::Record& record,
                  uint64 expectedVersion = ServiceRecord::kAnyVersion );
        /** @brief `put` 과 같되 값이 표 형식으로 쓰이지 않으면 아무것도 붙이지 않고 false 입니다(오류 로그는 표가 남긴다). 그 값만 빼고 나머지를 쓰는 일괄 쓰기가 씁니다. */
        template <typename TRecord>
        [[nodiscard]] bool tryPut( const ServiceRecordTable<TRecord>& table, string_view key, const typename ServiceRecordTable<TRecord>::Record& record,
                                   uint64 expectedVersion = ServiceRecord::kAnyVersion );
        /** @brief 값 없는 색인 줄 하나를 씁니다(키가 곧 내용이다). */
        void put( const ServiceIndexTable& table, string_view key, uint64 expectedVersion = ServiceRecord::kAnyVersion );
        /** @brief 다른 레코드의 id 하나를 가리키는 연결을 씁니다. id 0 은 쓰지 않는다(오류 로그 · `Invalid`). */
        void put( const ServiceLinkTable& table, string_view key, uint64 linkedID, uint64 expectedVersion = ServiceRecord::kAnyVersion );
        /** @brief 이 서버가 뜻을 읽지 않는 바이트(봉인된 비밀 · 저장해 둔 응답)를 씁니다. */
        void put( const ServiceOpaqueTable& table, string_view key, SecretBytes bytes, uint64 expectedVersion = ServiceRecord::kAnyVersion );
        void erase( const hashed_string& table, string_view key, uint64 expectedVersion = ServiceRecord::kAnyVersion );
        void requireVersion( const hashed_string& table, string_view key, uint64 expectedVersion );
        /**
         * @brief 목록 읽기 하나(인자 그대로)가 커밋 때도 지문 @p digest 의 결과(키 · 버전 순서열)를 내야 한다는 조건입니다. 그사이 범위에 레코드가 들거나 빠지거나 바뀌면 Conflict 다.
         * @details 저장소는 같은 트랜잭션 안에서 범위를 다시 읽어 견준다(이 트랜잭션의 쓰기 전에). 버전 조건 상한(`kMaxConditionCount`)에 든다.
         */
        void requireRange( const hashed_string& table, const ServiceListQuery& query, uint64 digest );
        /** @brief 이 트랜잭션을 커밋하지 못하게 합니다(`Invalid`). 넣으려던 값이 규칙을 어겨 일부만 쓰면 안 될 때 — 빈 키 같은 가짜 쓰기로 대신하지 않는다. */
        void markMalformed() { _bMalformed = SW_TRUE; }
        /** @brief 쓰기 하나를 그대로 덧붙입니다(조건을 고친 사본을 다시 짤 때 — 읽기 집합 연결 · 운영 쓰기). 값으로 받아 사본을 옮겨 넣는다(값 바이트 복사 · 지우기가 한 번 더 들지 않는다). */
        void addWrite( ServiceWrite write ) { _listWrite.push_back( std::move( write ) ); }
        /** @brief 다른 트랜잭션의 쓰기를 모두 덧붙입니다. 그 트랜잭션이 커밋하지 못하는 것이었으면(`markMalformed`) 이것도 그렇다 — 쓰지 못한 값을 빈 값으로 옮기지 않는다. */
        void append( const ServiceTransaction& source )
        {
            _listWrite.insert( _listWrite.end(), source._listWrite.begin(), source._listWrite.end() );
            if ( source._bMalformed == SW_TRUE )
                _bMalformed = SW_TRUE;
        }
        /** @brief `append` 의 임시 트랜잭션판입니다. 쓰기(값 바이트 포함)를 복사하지 않고 옮긴다 — 모아 만든 `pending` 을 본 트랜잭션에 붙일 때. */
        // NOLINTNEXTLINE(cppcoreguidelines-rvalue-reference-param-not-moved): 쓰기를 이동 반복자로 옮기고 `clear` 로 비운다 — `std::move( source )` 가 없을 뿐 옮겨 받는다
        void append( ServiceTransaction&& source )
        {
            _listWrite.insert( _listWrite.end(), std::make_move_iterator( source._listWrite.begin() ), std::make_move_iterator( source._listWrite.end() ) );
            if ( source._bMalformed == SW_TRUE )
                _bMalformed = SW_TRUE;
            source.clear();
        }
        /** @brief 표 형식으로 쓰지 못한 값이 있었는지입니다(`markMalformed`). 사본을 다시 짜는 쪽이 본다. */
        bool isMalformed() const { return _bMalformed == SW_TRUE; }
        void clear()
        {
            _listWrite.clear();
            _bMalformed = SW_FALSE;
        }

        bool                        isEmpty() const { return _listWrite.empty(); }
        const vector<ServiceWrite>& getWrites() const { return _listWrite; }
        /** @brief 트랜잭션이 올바른지 검사합니다. 비었거나, 상한을 넘거나, 같은 키가 둘이거나, 키 규칙을 어기면 false 입니다. 구현이 커밋 전에 부르며 결과는 `Invalid` 입니다. */
        bool isWellFormed() const;

        /** @brief 키가 키 규칙(`[0-9a-z_./-]`, 1..256 B)을 지키면 true 입니다. */
        static bool isValidKey( string_view key );
        /** @brief 목록 읽기 결과 @p listRecord 의 @p first 번부터 끝까지의 지문(개수 · 키 · 버전)입니다. 범위 조건을 거는 쪽과 견주는 저장소가 같은 함수를 쓴다. */
        static uint64 computeRangeDigest( const vector<ServiceRecord>& listRecord, size_t first );

    private:
        void putBytes( const hashed_string& table, string_view key, SecretBytes bytes, uint64 expectedVersion );

    private:
        vector<ServiceWrite> _listWrite;
        uint8                _bMalformed{ SW_FALSE }; ///< 표 형식으로 쓰지 못한 값이 있었다 — 커밋은 `Invalid` 다
    };

    /** @class ServiceIndexTable @brief 값 없는 줄의 표입니다(키가 곧 내용이다). */
    class SW_GAME_API ServiceIndexTable
    {
    public:
        /** @brief 표가 없음입니다(규칙의 고르는 칸 — `ServiceTTLRule::_ttlIndexTable`). */
        ServiceIndexTable() = default;
        explicit ServiceIndexTable( const utf8* pName )
            : _name{ pName }
        {
        }

        const hashed_string& getName() const { return _name; }
                             operator const hashed_string&() const { return _name; } // NOLINT(misc-explicit-constructor): 표를 이름 자리에 그대로 넘기는 암묵 변환이 이 형식의 쓰임이다
        bool                 empty() const { return _name.empty(); }

    private:
        hashed_string _name{};
    };

    /** @class ServiceLinkTable @brief 다른 레코드의 id 하나를 가리키는 표입니다(가변 정수). 서비스 id(계정 · 세션 · 거래 · 길드)는 0 을 내지 않는다 — 0 은 깨진 값이다. */
    class SW_GAME_API ServiceLinkTable
    {
    public:
        explicit ServiceLinkTable( const utf8* pName )
            : _name{ pName }
        {
        }

        const hashed_string& getName() const { return _name; }
                             operator const hashed_string&() const { return _name; } // NOLINT(misc-explicit-constructor): 표를 이름 자리에 그대로 넘기는 암묵 변환이 이 형식의 쓰임이다

        /**
         * @brief 받은 레코드의 id 를 읽습니다. 깨졌거나 0 이면 오류 로그를 남기고 false 이며 @p outID 는 그대로입니다.
         * @details 깨진 연결을 "연결 없음" 으로 보면 세션 폐기 · 중복 로그인 검사가 살아 있는 세션을 놓친 채 성공한다 — 부르는 쪽은 요청을 실패로 돌려준다.
         */
        [[nodiscard]] bool decode( string_view key, const ServiceRecord& record, uint64& outID ) const;
        /** @brief 연결 하나를 읽습니다. 있으면 Ok 와 id, 없으면 NotFound, 깨졌으면 Corrupt 입니다. */
        [[nodiscard]] ServiceStoreResult read( IServiceStoreConnection& connection, string_view key, uint64& outID, uint64* pOutVersion = nullptr ) const;
        /** @brief id 를 바이트로 씁니다(`ServiceTransaction::put` 이 부른다). 0 이면 오류 로그와 false 입니다. */
        [[nodiscard]] bool encode( string_view key, uint64 id, SecretBytes& outBytes ) const;

    private:
        hashed_string _name;
    };

    /** @class ServiceOpaqueTable @brief 이 서버가 뜻을 읽지 않는 바이트의 표입니다(봉인된 비밀 · 저장해 둔 응답). 바이트를 해석하는 코드는 다른 표 형식을 쓴다. */
    class SW_GAME_API ServiceOpaqueTable
    {
    public:
        explicit ServiceOpaqueTable( const utf8* pName )
            : _name{ pName }
        {
        }

        const hashed_string& getName() const { return _name; }
                             operator const hashed_string&() const { return _name; } // NOLINT(misc-explicit-constructor): 표를 이름 자리에 그대로 넘기는 암묵 변환이 이 형식의 쓰임이다

        /** @brief 받은 레코드의 바이트입니다. */
        static const SecretBytes& getBytes( const ServiceRecord& record ) { return record._bytes; }
        /** @brief 받은 레코드의 바이트를 옮겨 갑니다(레코드는 빈다). */
        static SecretBytes takeBytes( ServiceRecord& record ) { return std::move( record._bytes ); }

    private:
        hashed_string _name;
    };

    /** @brief 커밋 결과를 담는 구조체입니다. */
    struct ServiceCommitResult
    {
        uint64 _commitVersion{ 0 };                              ///< Ok 일 때 이 커밋이 쓴 레코드들의 새 버전
        int32  _conflictIndex{ constant::InvalidIndex::kInt32 }; ///< Conflict 일 때 어긋난 쓰기 번호(`getWrites` 순서). 알 수 없으면 -1 이다(SQL 직렬화 실패)
    };

    /**
     * @class IServiceStoreConnection
     * @brief 저장소 스레드에서 `ServiceStoreJob::run` 이 받는 동기 연결입니다.
     * @details 그 호출 동안만 유효하므로 보관하면 안 된다.
     */
    class SW_GAME_API IServiceStoreConnection
    {
    public:
        IServiceStoreConnection()          = default;
        virtual ~IServiceStoreConnection() = default;

        IServiceStoreConnection( const IServiceStoreConnection& )            = delete;
        IServiceStoreConnection& operator=( const IServiceStoreConnection& ) = delete;

        /** @brief 레코드 하나를 읽습니다. 없으면 NotFound 를 반환하고, @p outRecord 는 비며 버전은 `kAbsentVersion` 입니다. */
        [[nodiscard]] virtual ServiceStoreResult readRecord( const hashed_string& table, string_view key, ServiceRecord& outRecord ) = 0;
        /**
         * @brief 지금까지의 읽기를 다음 커밋의 조건에서 뺍니다(읽기 집합 연결). 스스로 닫히는 일(백필 쪽)이 앞뒤에 부른다 — 커밋 없이 돌아온 일의 읽기가 다른 일의 조건이 되지 않는다.
         */
        virtual void discardReadSet() {}

    protected:
        // 레코드 값 바이트는 저장소 구현(이 형식의 파생)만 옮긴다 — 서비스 코드는 표 형식으로만 읽고 쓴다
        static SecretBytes&       accessBytes( ServiceRecord& record ) { return record._bytes; }
        static const SecretBytes& accessBytes( const ServiceWrite& write ) { return write._bytes; }

        // 커밋은 `ServiceCommitRunner` 만 부른다 — 서비스가 손 루프로 충돌을 다시 하면 상한 · 다 썼을 때의 답 · 로그가 자리마다 달라진다(`ServiceCommitRunner.h`).
        friend struct ServiceCommitRunner;

        /** @brief 트랜잭션을 모두 적용하거나 아무것도 적용하지 않습니다. */
        [[nodiscard]] virtual ServiceStoreResult commit( const ServiceTransaction& transaction, ServiceCommitResult* pOutInfo ) = 0;

        // 목록 읽기는 `ServiceRecordReader` 만 부른다 — 결과에 다음 쪽 · 잘림을 싣지 않는 한 쪽 읽기를 서비스 코드가 직접 부르지 못하게 한다(감사 O-18). 구현(메모리 · SQL)은 겹쳐 쓴다.
        friend struct ServiceRecordReader;

        /**
         * @brief @p keyPrefix 로 시작하는 키를 키 순서로 @p outListRecord 뒤에 붙입니다. 키, 바이트, 버전을 담습니다.
         * @param query 접두어 · 커서 · 개수 · 순서
         */
        [[nodiscard]] virtual ServiceStoreResult listRecords( const hashed_string& table, const ServiceListQuery& query, vector<ServiceRecord>& outListRecord ) = 0;
    };

    template <typename TRecord>
    struct ServiceRecordCodec; ///< `ServiceRecordCodec.h` 가 정의한다 — 레코드를 쓰고 읽는 TU 만 무거운 코덱을 읽는다

    /**
     * @class ServiceRecordTable
     * @brief 레코드 형식 @p TRecord 하나를 싣는 표입니다. 레코드 형식은 `REFLECT` 이고 `ServiceRecordUnknownFields _unknownProperties{};` 를 든다(`ServiceRecordUtil::readDurable`).
     */
    template <typename TRecord>
    class ServiceRecordTable
    {
    public:
        using Record = TRecord;

        explicit ServiceRecordTable( const utf8* pName )
            : _name{ pName }
        {
        }

        const hashed_string& getName() const { return _name; }
        /** @brief 표 이름이 필요한 곳(지우기 · 조건 · 목록 읽기 · TTL 규칙)에 그대로 넘긴다. 값은 이 이름으로 읽고 쓸 수 없다(바이트가 비공개다). */
        operator const hashed_string&() const { return _name; } // NOLINT(misc-explicit-constructor): 표를 이름 자리에 그대로 넘기는 암묵 변환이 이 형식의 쓰임이다

        /** @brief 목록 읽기 등으로 받은 레코드의 값을 읽습니다. 못 읽으면 오류 로그를 남기고 false 이며 @p outRecord 는 그대로입니다. */
        [[nodiscard]] bool decode( string_view key, const ServiceRecord& record, TRecord& outRecord ) const { return ServiceRecordCodec<TRecord>::decode( key, record._bytes.reveal(), outRecord ); }
        /** @brief 목록 읽기로 받은 레코드(키가 채워져 있다)의 값을 읽습니다. */
        [[nodiscard]] bool decode( const ServiceRecord& record, TRecord& outRecord ) const { return decode( record._key, record, outRecord ); }

        /**
         * @brief 레코드 하나를 읽습니다. 있으면 Ok 와 값 · 버전, 없으면 NotFound(@p outRecord 는 그대로, 버전은 `kAbsentVersion`), 값이 깨졌으면 Corrupt 입니다. 그 밖은 저장소 결과입니다.
         * @param pOutVersion 있으면 읽은 버전(없으면 `kAbsentVersion`)을 담는다 — 같은 버전 조건으로 다시 쓸 때.
         */
        [[nodiscard]] ServiceStoreResult read( IServiceStoreConnection& connection, string_view key, TRecord& outRecord, uint64* pOutVersion = nullptr ) const
        {
            ServiceRecord            record;
            const ServiceStoreResult result = connection.readRecord( _name, key, record );
            if ( pOutVersion != nullptr )
                *pOutVersion = record._version;
            if ( result != ServiceStoreResult::Ok )
                return result;
            return decode( key, record, outRecord ) ? ServiceStoreResult::Ok : ServiceStoreResult::Corrupt;
        }

        /** @brief 값을 바이트로 씁니다(`ServiceTransaction::put` 이 부른다). 못 쓰면 오류 로그를 남기고 false 입니다. */
        [[nodiscard]] bool encode( const TRecord& record, SecretBytes& outBytes ) const { return ServiceRecordCodec<TRecord>::encode( record, outBytes ); }

    private:
        hashed_string _name;
    };

    template <typename TRecord>
    void ServiceTransaction::put( const ServiceRecordTable<TRecord>& table, string_view key, const typename ServiceRecordTable<TRecord>::Record& record, uint64 expectedVersion )
    {
        SecretBytes bytes;
        if ( table.encode( record, bytes ) == false )
            _bMalformed = SW_TRUE; // 쓰지 못한 값을 빈 값으로 싣지 않는다 — 커밋이 Invalid 다
        putBytes( table.getName(), key, std::move( bytes ), expectedVersion );
    }

    template <typename TRecord>
    bool ServiceTransaction::tryPut( const ServiceRecordTable<TRecord>& table, string_view key, const typename ServiceRecordTable<TRecord>::Record& record, uint64 expectedVersion )
    {
        SecretBytes bytes;
        if ( table.encode( record, bytes ) == false )
            return false;
        putBytes( table.getName(), key, std::move( bytes ), expectedVersion );
        return true;
    }

    /**
     * @struct ServiceStoreCompletion
     * @brief 서비스의 저장소 완료 함수(`complete` 가 부르는 `apply*` · `complete*`)가 일의 결과와 함께 받는 끝 상태입니다.
     * @details 저장소 실패를 로그로 내는 완료 함수는 이것을 받아 `isCancelled` 가 false 일 때만 경고 · 오류를 낸다. 종료 때문에 취소된 일은 고장이 아니기 때문이다.
     *          `bool` 둘(`bReadOk`, `bCancelled`)이 나란히 오면 뒤바뀌어도 컴파일되므로 이름 있는 형식으로 받는다.
     *          이 형식을 받는 함수(와 `ServiceStoreJob` 의 `complete`)는 로그를 내면서 `isCancelled` 를 한 번도 묻지 않으면 안 된다.
     */
    struct ServiceStoreCompletion
    {
        bool _bCancelled{ false };

        bool isCancelled() const { return _bCancelled; }
    };

    /**
     * @struct ServiceStoreCommitStats
     * @brief 저장소 앞 하나가 받은 일들의 커밋 수와 그 가운데 버전 충돌(`Conflict`) 수입니다. 충돌은 서비스가 다시 읽고 다시 하므로 충돌 / 커밋이 재시도율이다.
     * @details 일의 입구(`ServiceStoreJob::execute`)가 거는 읽기 집합 포장만 센다 — 저장 함수 안에서 겹쳐 둔 포장은 세지 않아 한 커밋을 두 번 세지 않는다.
     *          저장소 스레드 여럿(SQL 풀)이 함께 올리므로 원자 값이다. 부하 봇이 끝에 읽어 보고서에 낸다(감사 O-12). 엔진 비교: PostgreSQL `pg_stat_database.xact_rollback` 과 같은 자리의 수.
     */
    struct ServiceStoreCommitStats
    {
        atomic<int64> _commitCount{ 0 };   ///< 커밋 시도 수
        atomic<int64> _conflictCount{ 0 }; ///< 그 가운데 `Conflict` 로 끝난 수
    };

    /**
     * @struct ServiceStoreCommitContext
     * @brief 저장소 앞이 일마다 `ServiceStoreJob::execute` 에 넘기는 것입니다. 커밋이 지킬 상한(입력)과 커밋 수(출력)이고, 메모리 · SQL 구현이 같은 검사를 지난다.
     */
    struct ServiceStoreCommitContext
    {
        /** @brief 레코드 하나의 상한. 서버 조립이 `OnlineLimitSettings::_maxRecordBytes` 를 넣고, 넣기 전에는 형식의 끝이다 */
        atomic<int32>           _maxRecordBytes{ OnlineLimit::kMaxRecordSize };
        ServiceStoreCommitStats _stats{};
    };

    /**
     * @brief 일의 종류입니다. 저장소 구현이 `run` 에 넘길 연결을 이것으로 고른다.
     * @details 스냅샷 읽기는 일 하나의 모든 읽기가 한 시점의 상태를 본다 — 테이블 전체를 여러 쪽으로 훑는 검사(원장 감사)가 그사이 끼는 다른 서버의 커밋 때문에
     *          앞쪽(분개)과 뒤쪽(잔액)을 다른 시점으로 읽어 거짓 불균형을 보지 않게 한다. PostgreSQL `REPEATABLE READ READ ONLY` 트랜잭션, SQLite WAL 의 읽기 트랜잭션,
     *          메모리 저장소는 한 잠금 구간에서 뜬 사본이다. 스냅샷 읽기의 커밋은 `Invalid` 다(읽기 전용). 언리얼 · 유니티 · Godot 엔 서버 저장소가 없고, Nakama 의 저장소 읽기도 DB 격리를 그대로 쓴다.
     */
    ENUM()
    enum class ServiceStoreJobMode : uint8
    {
        ReadWrite = 0, ///< 읽고 커밋한다 — 읽기는 호출마다 그때의 상태다(조건은 커밋이 본다)
        SnapshotRead,  ///< 읽기만 한다 — 모든 읽기가 일이 시작한 시점의 상태다
    };

    /**
     * @class ServiceStoreJob
     * @brief 저장 왕복 하나입니다.
     * @details 입력은 맡기기 전에 이 객체에 복사해 둔다.
     *          `run` 은 저장소 스레드에서 정확히 한 번 불린다. 저장소를 종료하는 중이면 모든 호출이 Unavailable 인 연결로 불린다.
     *          그 뒤 `complete` 가 맡긴 쪽의 `pollCompletions` 에서 정확히 한 번 불린다.
     *          `run` 은 서비스 멤버를 만지지 않고, `complete` 는 저장소를 부르지 않는다. 필요하면 새 일을 맡긴다.
     *          저장소는 `submit` 을 부른 스레드의 로그 컨텍스트(요청 추적 id 와 주체)를 저장해 두었다가 `run` 과 `complete` 동안 다시 설정한다.
     *          그래서 저장소 스레드의 로그 줄에도 같은 요청 꼬리표가 붙는다.
     */
    REFLECT( DevReflect )
    class SW_GAME_API ServiceStoreJob
    {
    public:
        REFLECT_BODY( DevReflect );
        ServiceStoreJob() = default;
        explicit ServiceStoreJob( ServiceStoreJobMode mode )
            : _mode{ mode }
        {
        }
        virtual ~ServiceStoreJob() = default;

        ServiceStoreJob( const ServiceStoreJob& )            = delete;
        ServiceStoreJob& operator=( const ServiceStoreJob& ) = delete;

        /**
         * @brief 저장소 구현이 부르는 입구입니다. 연결을 읽기 집합 연결(`ServiceReadSetConnection`)로 감싸 `run` 에 넘기고, 그 커밋은 @p inoutContext(저장소 앞의 것)의 상한을 지나 거기에 셉니다.
         * @details 일은 감싸지 않은 연결을 받을 길이 없다 — 판단에 쓴 읽기는 모두 다음 커밋의 버전 조건이 된다(손으로 `requireVersion` 을 빠뜨리는 모양을 막는다, 감사 "다음 할 일" 5 번).
         *          연결은 커밋마다 읽은 것을 비우므로 재시도는 판단에 쓸 레코드를 시도 안에서 다시 읽는다.
         */
        void         execute( IServiceStoreConnection& connection, ServiceStoreCommitContext& inoutContext );
        virtual void complete() = 0;

        /** @brief 맡긴 스레드의 로그 문맥입니다. 저장소 구현이 `submit` 에서 잡습니다. */
        void              setLogContext( const LogContext& context ) { _logContext = context; }
        const LogContext& getLogContext() const { return _logContext; }

        /**
         * @brief 저장소가 종료 중이라 이 일을 실행하지 않고 닫힌 연결로 끝냈음을 표시합니다(저장소 구현이 `run` 앞에서 부릅니다).
         * @details 닫힌 연결의 결과(Unavailable)는 쓰지 않았다는 사실 그대로지만, 진짜 저장소 고장과 같은 값이라 `complete` 가 둘을 가르지 못했다.
         *          종료 때문에 취소된 일은 오류가 아니므로 `complete` 가 `isCancelled` 로 가르고 경고를 남기지 않는다. 결과 열거를 늘리면 76 개 파일의 호출처가
         *          저마다 다시 판단해야 해서, 취소를 결과 값이 아니라 일의 상태로 둔다.
         */
        void markCancelled() { _bCancelled = true; }
        /** @brief 스냅샷 읽기 일인지입니다. 저장소 구현은 그렇다면 한 시점의 읽기 전용 연결로 `execute` 한다(`ServiceStoreJobMode`). */
        bool isSnapshotRead() const { return _mode == ServiceStoreJobMode::SnapshotRead; }

    protected:
        /** @brief 서비스의 완료 함수에 넘기는 끝 상태입니다. `complete` 에서 부릅니다. */
        ServiceStoreCompletion getCompletion() const { return ServiceStoreCompletion{ _bCancelled }; }
        /** @brief 종료 중이라 취소됐는지입니다. `complete` 에서 읽습니다(저장소 스레드의 표시는 완료 큐의 락을 거쳐 보인다). */
        FUNCTION( TestCallable )
        bool isCancelled() const { return _bCancelled; }

    private:
        /** @brief 저장소 스레드에서 정확히 한 번 불립니다(`execute` 만 부른다). */
        virtual void run( ServiceReadSetConnection& connection ) = 0;

    private:
        LogContext          _logContext{};
        ServiceStoreJobMode _mode{ ServiceStoreJobMode::ReadWrite };
        bool                _bCancelled{ false }; ///< NOLINT(sw-bool-flag): 집합체다(중괄호 · 지정 초기화로 만든다) — C++17 비트필드는 기본값을 둘 수 없어 `T x;` 가 값을 남기지 않는다
    };

    /**
     * @class ServiceStore
     * @brief 저장소의 앞(front)입니다. 일을 맡고(`submit`, 아무 스레드) 끝난 일을 거둡니다(`pollCompletions`, 맡긴 서비스 스레드 하나).
     * @details 서버 프로세스 하나에 앞 하나가 있다. 프로세스 둘이 같은 DB 를 쓰면 앞이 둘이다.
     *          구현으로 `MemoryServiceStore`(테스트와 개발)와 SQL 구현(Game_Server_SQLStore)이 있다.
     */
    class ServiceStore
    {
    public:
        static constexpr const utf8* kProviderKit = OnlineServerKitName::kBase; ///< 런타임의 공통 기반이 키트 범위에 건다. 게임 모듈 묶음(`ServerKitDependencies`)의 의존 이름이 여기서 나온다

        ServiceStore()          = default;
        virtual ~ServiceStore() = default;

        ServiceStore( const ServiceStore& )            = delete;
        ServiceStore& operator=( const ServiceStore& ) = delete;

        virtual void submit( unique_ptr<ServiceStoreJob> job ) = 0;
        /** @brief 끝난 일의 `complete` 를 이 스레드에서 부르고, 부른 수를 반환합니다. */
        virtual int32 pollCompletions() = 0;
        /** @brief 받았지만 아직 회수하지 않은 작업의 수를 반환합니다. */
        virtual int32 getPendingCount() const = 0;
        /** @brief 끝난 일이 생기거나(또는 남은 일이 없거나) @p deadline 이 지날 때까지 기다린 뒤 `pollCompletions` 합니다. `submit` 안에서 바로 실행하는 구현은 기다릴 것이 없다. */
        virtual int32 waitCompletions( const Deadline& /*deadline*/ )
        {
            return pollCompletions();
        }
        /** @brief 받은 일(완료가 맡긴 새 일까지)을 모두 실행하고 거둡니다 — 멈추기 전에 부른다. @p deadline 까지 남은 일이 있으면 false 입니다. */
        [[nodiscard]] bool drain( const Deadline& deadline )
        {
            while ( getPendingCount() > 0 )
            {
                if ( deadline.isExpired() )
                    return false;
                (void)waitCompletions( deadline );
            }
            return true;
        }
        /** @brief 새 일을 받지 않고, 돌지 못한 일은 닫힌 연결로 돌려 완료 큐에 넣습니다(그 쓰기는 사라진다 — 먼저 `drain` 한다). 그 뒤 `pollCompletions` 한 번으로 모두 거둘 수 있습니다. */
        virtual void shutdown() = 0;
        /** @brief 멈추기 전에 남은 일을 기다리는 최대 시간입니다 — 저장소에 닿지 못하는 종료가 끝없이 서지 않게 한다. */
        static constexpr Duration kStopDrain = Duration::fromSeconds( 10 );
        /** @brief 서비스 종료 대기(`flushUntilIdle`)의 시간 제한입니다. 넘기면 남은 작업은 호출부가 실패로 정리한다. */
        static constexpr Duration kShutdownWait = Duration::fromSeconds( 5 );
        /**
         * @brief @p isIdle() 이 true 가 되거나, 더 끝날 일이 없거나, 시간 제한(`kShutdownWait`)이 지날 때까지 완료를 거둡니다. 서비스 종료가 부릅니다.
         * @details 걸음마다 @p onPoll() 을 먼저 부른다. @p onPoll 은 저장소 밖 원천(영수증 검증 결과, 넘긴 키트의 완료)에 쌓인 것을 기다리지 않고 거둔 뒤 그 수를 돌려준다(그런 원천이 없으면 0).
         *          그 원천은 이 스레드에서만 채워져야 한다. 저장소 완료가 쌓거나(넘긴 키트), 호출부가 이 대기 전에 끊어 남은 것을 결과로 쌓아 둔다(영수증 레지스트리 `shutdown`).
         *          그래서 깨울 사건은 저장소 완료 하나다. 거둔 것이 없고 저장소에 남은 일도 없는데 한가하지 않으면 그 일을 끝낼 것이 없으므로 기다리지 않고 돌아온다.
         *          남은 작업의 정리와 오류 로그는 호출부가 한다(시간 제한을 넘긴 경우와 같다).
         */
        template <typename TIsIdle, typename TPoll>
        void flushUntilIdle( TIsIdle&& isIdle, TPoll&& onPoll )
        {
            // 저장소 스레드의 실제 완료를 기다린다. 가짜 시각(ManualClock)으로 재면 걸린 일이 끝나지 않을 때 영영 돈다.
            const Deadline deadline = Deadline::after( ClockReference::realTime(), kShutdownWait );
            while ( isIdle() == false && deadline.isExpired() == false )
            {
                const int32 polledCount = onPoll();
                if ( polledCount > 0 )
                    continue;
                if ( getPendingCount() == 0 )
                    return;
                (void)waitCompletions( deadline );
            }
        }

        /** @brief 이 앞이 받은 일들의 커밋 · 충돌 수입니다(아무 스레드에서 읽는다). */
        const ServiceStoreCommitStats& getCommitStats() const { return _commitContext._stats; }

        /** @brief 레코드 하나의 상한을 정합니다(조립이 서버 설정 `_limit._maxRecordBytes` 를 넣는다). 넘는 값이 든 커밋은 `Invalid` 입니다. */
        void  setMaxRecordBytes( int32 maxRecordBytes ) { _commitContext._maxRecordBytes.store( maxRecordBytes, std::memory_order_relaxed ); }
        int32 getMaxRecordBytes() const { return _commitContext._maxRecordBytes.load( std::memory_order_relaxed ); }

    protected:
        ServiceStoreCommitContext _commitContext{}; ///< 구현이 일마다 `execute` 에 넘긴다
    };
} // namespace sw
