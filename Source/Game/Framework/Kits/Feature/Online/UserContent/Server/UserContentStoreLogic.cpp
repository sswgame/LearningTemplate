#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/UserContent/Server/UserContentStoreLogic.h"

#include "Game/Framework/Runtime/Online/Report/Server/ServiceReportStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

namespace sw
{
    namespace
    {
        /** @brief 콘텐츠 키 `<종류>/<올린 시각 16진>/<고유 16진>` 입니다. 키 순서가 종류 안의 시간 순서라 목록이 최근 것부터 읽는다. */
        struct UserContentKeyLayout
        {
            static constexpr const utf8* kLayout = "%s/%t/%x";
        };
        using UserContentKey = ServiceKey<UserContentKeyLayout>;

        /** @brief 계정 색인 키 `<계정 16진>/<멱등 키 위 16진>.<아래 16진>` 입니다. 재전송 확인은 키 하나로, 계정 상한 · 탈퇴 정리는 `<계정>/` 접두로 읽는다. */
        struct UserContentUploadKeyLayout
        {
            static constexpr const utf8* kLayout = "%x/%x.%x";
        };
        using UserContentUploadKey = ServiceKey<UserContentUploadKeyLayout>;

        struct UserContentStoreLogicInternal
        {
            static constexpr int32 kDeletePageSize   = 16; ///< 탈퇴 정리가 한 번에 지우는 콘텐츠 수
            static constexpr int32 kWritesPerContent = 3;  ///< 머리 · 바이트 · 계정 색인

            /** @brief 콘텐츠 키의 칸입니다. */
            struct ParsedKey
            {
                ServiceKeySegment _kind{};
                UnixMilliseconds  _created{};
                uint64            _uniqueID{ 0 };
            };

            /** @brief 요청의 종류 글이 키 칸으로 쓸 수 있으면(`[0-9a-z_-]`, 상한 안) 그 칸입니다. */
            [[nodiscard]] static optional<ServiceKeySegment> makeKind( string_view kind )
            {
                if ( kind.size() > static_cast<size_t>( UserContentProtocol::kMaxKindSize ) )
                    return nullopt;
                return ServiceKeySegment::tryMake( kind );
            }

            /**
             * @brief 클라이언트가 보낸 @p contentKey 가 이 표의 키 모양이면 칸을 꺼냅니다. 아니면 없음입니다 — 그 글은 저장소에 넘기지 않는다.
             * @details 칸으로 다시 지은 키와 글자까지 같아야 한다. 같은 수를 달리 적은 글(대문자 16진)이 다른 키로 읽히거나 쓰기 키 규칙을 어기지 않게 한다.
             */
            [[nodiscard]] static optional<ParsedKey> parseKey( string_view contentKey )
            {
                string_view kind;
                ParsedKey   parsed;
                const bool  bSizeOk = contentKey.size() <= static_cast<size_t>( UserContentProtocol::kMaxContentKeySize );
                if ( bSizeOk == false || UserContentKey::tryParse( contentKey, kind, parsed._created, parsed._uniqueID ) == false )
                    return nullopt;
                const optional<ServiceKeySegment> segment = makeKind( kind );
                if ( segment.has_value() == false )
                    return nullopt;
                parsed._kind = *segment;
                if ( UserContentKey{ parsed._kind, parsed._created, parsed._uniqueID }.view() != contentKey )
                    return nullopt;
                return parsed;
            }

            static void fillView( string_view contentKey, const ParsedKey& parsed, const UserContentRecord& record, AccountID accountID, UserContentView& outView )
            {
                outView._contentKey = string( contentKey );
                outView._authorName = record._authorName;
                outView._created    = parsed._created;
                outView._byteCount  = record._byteCount;
                outView._bMine      = record._authorID == accountID ? SW_TRUE : SW_FALSE;
            }
        };

        static_assert( UserContentStoreLogicInternal::kDeletePageSize * UserContentStoreLogicInternal::kWritesPerContent <= ServiceTransaction::kMaxWriteCount,
                       "탈퇴 정리의 한 쪽이 트랜잭션 쓰기 상한을 넘는다" );
    } // namespace

    const ServiceRecordTable<UserContentRecord>& UserContentStoreLogic::getContentTable()
    {
        static const ServiceRecordTable<UserContentRecord> s_table{ "usercontent_item" };
        return s_table;
    }

    const ServiceOpaqueTable& UserContentStoreLogic::getBytesTable()
    {
        static const ServiceOpaqueTable s_table{ "usercontent_bytes" };
        return s_table;
    }

    const ServiceRecordTable<UserContentUploadRecord>& UserContentStoreLogic::getUploadTable()
    {
        static const ServiceRecordTable<UserContentUploadRecord> s_table{ "usercontent_upload" };
        return s_table;
    }

    UserContentServiceResult UserContentStoreLogic::upload( IServiceStoreConnection& connection, const UserContentUploadRequest& request, const UserContentCallInput& input,
                                                            UserContentUploadReply& outReply )
    {
        using Internal = UserContentStoreLogicInternal;

        outReply                                   = UserContentUploadReply{};
        const optional<ServiceKeySegment> kind     = Internal::makeKind( request._kind );
        const bool                        bKeyOk   = input._keyHigh != 0 || input._keyLow != 0;
        const bool                        bSizeOk  = request._bytes.empty() == false && request._bytes.size() <= static_cast<size_t>( UserContentProtocol::kMaxContentBytes );
        const bool                        bBodyOk  = kind.has_value() && bSizeOk;
        const bool                        bInputOk = bKeyOk && input._accountID != kInvalidAccountID && input._maxContentPerAccount > 0;
        if ( bBodyOk == false || bInputOk == false )
            return UserContentServiceResult::fail( OnlineError::kInvalidRequest );

        const string uploadKey   = UserContentUploadKey{ input._accountID, input._keyHigh, input._keyLow }.str();
        const string ownedPrefix = UserContentUploadKey::makePrefix( input._accountID );
        const string contentKey  = UserContentKey{ *kind, input._now, input._uniqueID }.str();
        const int32  maxOwned    = input._maxContentPerAccount;
        return ServiceCommitRunner::run<UserContentServiceResult>( connection, "UserContent.Upload", [&]( ServiceCommitAttempt& attempt ) -> optional<UserContentServiceResult>
        {
            UserContentUploadRecord  uploaded;
            const ServiceStoreResult replay = getUploadTable().read( attempt, uploadKey, uploaded );
            if ( replay == ServiceStoreResult::Ok )
            {
                outReply._contentKey = uploaded._contentKey; // 같은 멱등 키의 재전송이다. 다시 쓰지 않고 상한도 세지 않는다
                return UserContentServiceResult{ UserContentResult::Ok };
            }
            if ( replay != ServiceStoreResult::NotFound )
                return UserContentServiceResult::fail( OnlineError::kUnavailable );

            // 이 읽기가 시도의 커밋 조건이라 그사이 같은 계정의 다른 올리기가 끼면 충돌로 다시 센다
            vector<ServiceRecord>   listOwned;
            const ServiceRecordRead owned = ServiceRecordReader::readAll( attempt, getUploadTable(), ownedPrefix, maxOwned, maxOwned, SortOrder::Ascending, listOwned );
            if ( owned.isOk() == false )
                return UserContentServiceResult::fail( OnlineError::kUnavailable );
            if ( static_cast<int32>( listOwned.size() ) >= maxOwned )
                return UserContentResult::QuotaReached;

            UserContentRecord record;
            record._authorName    = input._authorName;
            record._authorID      = input._accountID;
            record._uploadKeyHigh = input._keyHigh;
            record._uploadKeyLow  = input._keyLow;
            record._byteCount     = static_cast<int32>( request._bytes.size() );
            UserContentUploadRecord index;
            index._contentKey = contentKey;
            ServiceTransaction transaction;
            transaction.put( getContentTable(), contentKey, record, ServiceRecord::kAbsentVersion );
            transaction.put( getBytesTable(), contentKey, SecretBytes( request._bytes.data(), request._bytes.size() ), ServiceRecord::kAbsentVersion );
            transaction.put( getUploadTable(), uploadKey, index, ServiceRecord::kAbsentVersion );
            const optional<UserContentServiceResult> committed = attempt.commitAnswer( transaction, UserContentServiceResult{ UserContentResult::Ok } );
            if ( committed.has_value() && *committed == UserContentResult::Ok )
                outReply._contentKey = contentKey;
            return committed;
        } );
    }

    UserContentServiceResult UserContentStoreLogic::list( IServiceStoreConnection& connection, AccountID accountID, const UserContentListRequest& request, UserContentListReply& outReply )
    {
        using Internal = UserContentStoreLogicInternal;

        outReply                                   = UserContentListReply{};
        const optional<ServiceKeySegment> kind     = Internal::makeKind( request._kind );
        const bool                        bCountOk = 1 <= request._maxCount && request._maxCount <= UserContentProtocol::kMaxListCount;
        if ( kind.has_value() == false || bCountOk == false )
            return UserContentServiceResult::fail( OnlineError::kInvalidRequest );
        if ( request._cursor.empty() == false )
        {
            // 커서는 앞 응답이 준 같은 종류의 키다. 다른 모양의 글을 저장소 목록 읽기에 넘기지 않는다
            const optional<Internal::ParsedKey> cursor = Internal::parseKey( request._cursor );
            if ( cursor.has_value() == false || cursor->_kind.view() != kind->view() )
                return UserContentServiceResult::fail( OnlineError::kInvalidRequest );
        }
        vector<ServiceRecord>   listRecord;
        const ServiceRecordPage page =
            ServiceRecordReader::readPage( connection, getContentTable(), UserContentKey::makePrefix( *kind ), request._cursor, request._maxCount, SortOrder::Descending, listRecord );
        if ( page.isOk() == false )
            return UserContentServiceResult::fail( OnlineError::kUnavailable );
        outReply._listContent.reserve( listRecord.size() );
        for ( const ServiceRecord& stored : listRecord )
        {
            const optional<Internal::ParsedKey> parsed = Internal::parseKey( stored._key );
            UserContentRecord                   record;
            if ( parsed.has_value() == false || getContentTable().decode( stored, record ) == false )
                return UserContentServiceResult::fail( OnlineError::kUnavailable ); // 깨진 머리를 건너뛰어 목록을 줄이지 않는다
            Internal::fillView( stored._key, *parsed, record, accountID, outReply._listContent.emplace_back() );
        }
        outReply._nextCursor = page._nextCursor;
        return UserContentResult::Ok;
    }

    UserContentServiceResult UserContentStoreLogic::download( IServiceStoreConnection& connection, AccountID accountID, string_view contentKey, UserContentDownloadReply& outReply )
    {
        using Internal = UserContentStoreLogicInternal;

        outReply                                   = UserContentDownloadReply{};
        const optional<Internal::ParsedKey> parsed = Internal::parseKey( contentKey );
        if ( parsed.has_value() == false )
            return UserContentServiceResult::fail( OnlineError::kInvalidRequest );
        UserContentRecord        record;
        const ServiceStoreResult readHead = getContentTable().read( connection, contentKey, record );
        if ( readHead == ServiceStoreResult::NotFound )
            return UserContentServiceResult::fail( OnlineError::kNotFound );
        if ( readHead != ServiceStoreResult::Ok )
            return UserContentServiceResult::fail( OnlineError::kUnavailable );
        ServiceRecord            stored;
        const ServiceStoreResult readBytes = connection.readRecord( getBytesTable().getName(), contentKey, stored );
        if ( readBytes == ServiceStoreResult::NotFound )
            return UserContentServiceResult::fail( OnlineError::kNotFound ); // 머리를 읽은 뒤 지워졌다
        if ( readBytes != ServiceStoreResult::Ok )
            return UserContentServiceResult::fail( OnlineError::kUnavailable );
        outReply._bytes = ServiceOpaqueTable::getBytes( stored ).reveal();
        if ( outReply._bytes.size() != static_cast<size_t>( record._byteCount ) )
        {
            outReply = UserContentDownloadReply{};
            return UserContentServiceResult::fail( OnlineError::kUnavailable ); // 머리와 바이트가 어긋났다(그사이 지우고 다시 쓴 줄을 섞어 읽었다)
        }
        Internal::fillView( contentKey, *parsed, record, accountID, outReply._view );
        return UserContentResult::Ok;
    }

    UserContentServiceResult UserContentStoreLogic::report( IServiceStoreConnection& connection, const UserContentReportRequest& request, const UserContentCallInput& input )
    {
        using Internal = UserContentStoreLogicInternal;

        const optional<Internal::ParsedKey> parsed    = Internal::parseKey( request._contentKey );
        const bool                          bReasonOk = ServiceReportStore::isValidCode( request._reason, UserContentProtocol::kMaxReasonSize );
        const bool                          bBodyOk   = parsed.has_value() && bReasonOk;
        if ( bBodyOk == false || input._accountID == kInvalidAccountID )
            return UserContentServiceResult::fail( OnlineError::kInvalidRequest );
        return ServiceCommitRunner::run<UserContentServiceResult>( connection, "UserContent.Report", [&]( ServiceCommitAttempt& attempt ) -> optional<UserContentServiceResult>
        {
            UserContentRecord        record;
            const ServiceStoreResult readHead = getContentTable().read( attempt, request._contentKey, record );
            if ( readHead == ServiceStoreResult::NotFound )
                return UserContentServiceResult::fail( OnlineError::kNotFound );
            if ( readHead != ServiceStoreResult::Ok )
                return UserContentServiceResult::fail( OnlineError::kUnavailable );
            if ( record._authorID == input._accountID )
                return UserContentResult::OwnContent;

            // 문맥 줄 하나: 올린 계정과 콘텐츠 키. GM 도구는 이 키로 콘텐츠를 가린다
            ServiceReport report;
            report._category        = kReportCategory;
            report._context         = string( parsed->_kind.view() );
            report._reason          = request._reason;
            report._reporterID      = input._accountID;
            report._targetID        = record._authorID;
            report._created         = input._now;
            ServiceReportLine& line = report._listLine.emplace_back();
            line._senderName        = record._authorName;
            line._text              = request._contentKey;
            line._senderID          = record._authorID;
            line._sent              = parsed->_created;
            ServiceTransaction transaction;
            if ( ServiceReportStore::stageOpen( transaction, report, input._uniqueID ) == false )
                return UserContentServiceResult::fail( OnlineError::kInvalidRequest );
            return attempt.commitAnswer( transaction, UserContentServiceResult{ UserContentResult::Ok } );
        } );
    }

    UserContentServiceResult UserContentStoreLogic::deleteContent( IServiceStoreConnection& connection, AccountID accountID, string_view contentKey )
    {
        using Internal = UserContentStoreLogicInternal;

        if ( Internal::parseKey( contentKey ).has_value() == false || accountID == kInvalidAccountID )
            return UserContentServiceResult::fail( OnlineError::kInvalidRequest );
        return ServiceCommitRunner::run<UserContentServiceResult>( connection, "UserContent.Delete", [&]( ServiceCommitAttempt& attempt ) -> optional<UserContentServiceResult>
        {
            UserContentRecord        record;
            const ServiceStoreResult readHead = getContentTable().read( attempt, contentKey, record );
            if ( readHead != ServiceStoreResult::Ok && readHead != ServiceStoreResult::NotFound )
                return UserContentServiceResult::fail( OnlineError::kUnavailable );
            const bool bOwned = readHead == ServiceStoreResult::Ok && record._authorID == accountID;
            if ( bOwned == false )
                return UserContentServiceResult::fail( OnlineError::kNotFound ); // 남의 것은 있는지도 알리지 않는다
            ServiceTransaction transaction;
            transaction.erase( getContentTable(), contentKey );
            transaction.erase( getBytesTable(), contentKey );
            transaction.erase( getUploadTable(), UserContentUploadKey{ record._authorID, record._uploadKeyHigh, record._uploadKeyLow }.view() );
            return attempt.commitAnswer( transaction, UserContentServiceResult{ UserContentResult::Ok } );
        } );
    }

    ServiceStoreResult UserContentStoreLogic::deleteAccount( IServiceStoreConnection& connection, AccountID accountID, UnixMilliseconds /*now*/ )
    {
        using Internal = UserContentStoreLogicInternal;

        const string ownedPrefix = UserContentUploadKey::makePrefix( accountID );
        while ( true )
        {
            vector<ServiceRecord>    listRecord;
            const ServiceStoreResult listed =
                ServiceRecordReader::readPage( connection, getUploadTable(), ownedPrefix, "", Internal::kDeletePageSize, SortOrder::Ascending, listRecord )._result;
            if ( listed != ServiceStoreResult::Ok || listRecord.empty() )
                return listed;
            ServiceTransaction transaction;
            for ( const ServiceRecord& stored : listRecord )
            {
                UserContentUploadRecord uploaded;
                if ( getUploadTable().decode( stored, uploaded ) == false )
                    return ServiceStoreResult::Corrupt; // 가리키던 콘텐츠를 모른 채 색인만 지우면 주인 없는 콘텐츠가 남는다
                transaction.erase( getUploadTable(), stored._key, stored._version );
                transaction.erase( getContentTable(), uploaded._contentKey );
                transaction.erase( getBytesTable(), uploaded._contentKey );
            }
            const ServiceStoreResult committed = ServiceCommitRunner::commitOnce( connection, transaction );
            if ( committed != ServiceStoreResult::Ok )
                return committed;
        }
    }
} // namespace sw
