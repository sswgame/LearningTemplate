#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/UserContent/Server/UserContentStoreLogic.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"

#include "Game/Framework/Runtime/Online/Report/Server/ServiceReportStore.h"
#include "Game/Framework/Runtime/Online/Sanction/Server/ServiceSanctionStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"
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

        /** @brief 신고한 표식 키 `<신고한 계정 16진>/<콘텐츠 키>` 입니다. 탈퇴 정리는 `<계정>/` 접두로 읽는다. */
        struct UserContentReportedKeyLayout
        {
            static constexpr const utf8* kLayout = "%x/%p";
        };
        using UserContentReportedKey = ServiceKey<UserContentReportedKeyLayout>;

        struct UserContentStoreLogicInternal
        {
            static constexpr int32 kDeletePageSize   = 16; ///< 탈퇴 정리가 한 번에 지우는 콘텐츠 수
            static constexpr int32 kWritesPerContent = 3;  ///< 머리 · 바이트 · 계정 색인
            static constexpr int32 kMaxListPageRead  = 4;  ///< 목록 하나가 숨긴 콘텐츠를 건너뛰며 읽는 쪽 수

            /** @brief 콘텐츠 키의 칸입니다. */
            struct ParsedKey
            {
                ServiceKeySegment _type{};
                UnixMilliseconds  _created{};
                uint64            _uniqueID{ 0 };
            };

            /** @brief 요청의 종류 글이 키 칸으로 쓸 수 있으면(`[0-9a-z_-]`, 상한 안) 그 칸입니다. */
            [[nodiscard]] static optional<ServiceKeySegment> makeType( string_view type )
            {
                if ( type.size() > static_cast<size_t>( UserContentProtocol::kMaxTypeSize ) )
                    return nullopt;
                return ServiceKeySegment::tryMake( type );
            }

            /**
             * @brief 클라이언트가 보낸 @p contentKey 가 이 표의 키 모양이면 칸을 꺼냅니다. 아니면 없음입니다 — 그 글은 저장소에 넘기지 않는다.
             * @details 칸으로 다시 지은 키와 글자까지 같아야 한다. 같은 수를 달리 적은 글(대문자 16진)이 다른 키로 읽히거나 쓰기 키 규칙을 어기지 않게 한다.
             */
            [[nodiscard]] static optional<ParsedKey> parseKey( string_view contentKey )
            {
                string_view type;
                ParsedKey   parsed;
                const bool  bSizeOk = contentKey.size() <= static_cast<size_t>( UserContentProtocol::kMaxContentKeySize );
                if ( bSizeOk == false || UserContentKey::tryParse( contentKey, type, parsed._created, parsed._uniqueID ) == false )
                    return nullopt;
                const optional<ServiceKeySegment> segment = makeType( type );
                if ( segment.has_value() == false )
                    return nullopt;
                parsed._type = *segment;
                if ( UserContentKey{ parsed._type, parsed._created, parsed._uniqueID }.view() != contentKey )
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

            /** @brief 올린 계정 @p authorID 의 콘텐츠를 요청한 계정에게 숨기는지입니다. 자기 것은 숨기지 않는다. 제재를 읽지 못하면 그 결과이고, 부른 쪽이 거절한다. */
            [[nodiscard]] static ServiceStoreResult readHidden( IServiceStoreConnection& connection, AccountID authorID, const UserContentCallInput& input, bool& outbHidden )
            {
                outbHidden = false;
                if ( authorID == input._accountID || input._listHiddenAuthor.empty() )
                    return ServiceStoreResult::Ok;
                ServiceSanctionState     state;
                const ServiceStoreResult result = ServiceSanctionStore::readState( connection, authorID, state );
                if ( result != ServiceStoreResult::Ok )
                    return result;
                for ( const ServiceSanctionType type : input._listHiddenAuthor )
                {
                    outbHidden = outbHidden || ServiceSanctionStore::isActive( state, type, input._now );
                }
                return ServiceStoreResult::Ok;
            }

            /** @brief 콘텐츠 하나의 줄 셋을 지우는 쓰기를 붙입니다. */
            static void stageRemove( string_view contentKey, const UserContentRecord& record, ServiceTransaction& inoutTransaction )
            {
                inoutTransaction.erase( UserContentStoreLogic::getContentTable(), contentKey );
                inoutTransaction.erase( UserContentStoreLogic::getBytesTable(), contentKey );
                inoutTransaction.erase( UserContentStoreLogic::getUploadTable(), UserContentUploadKey{ record._authorID, record._uploadKeyHigh, record._uploadKeyLow }.view() );
            }

            /** @brief @p accountID 가 올린 콘텐츠를 쪽마다 커밋하며 모두 지웁니다. */
            [[nodiscard]] static ServiceStoreResult removeOwnedContent( IServiceStoreConnection& connection, AccountID accountID )
            {
                const ServiceRecordTable<UserContentUploadRecord>& uploadTable = UserContentStoreLogic::getUploadTable();
                const string                                       ownedPrefix = UserContentUploadKey::makePrefix( accountID );
                while ( true )
                {
                    vector<ServiceRecord>    listRecord;
                    const ServiceStoreResult listed =
                        ServiceRecordReader::readPage( connection, uploadTable, ownedPrefix, "", kDeletePageSize, SortOrder::Ascending, listRecord )._result;
                    if ( listed != ServiceStoreResult::Ok || listRecord.empty() )
                        return listed;
                    ServiceTransaction transaction;
                    for ( const ServiceRecord& stored : listRecord )
                    {
                        UserContentUploadRecord uploaded;
                        if ( uploadTable.decode( stored, uploaded ) == false )
                            return ServiceStoreResult::Corrupt; // 가리키던 콘텐츠를 모른 채 색인만 지우면 주인 없는 콘텐츠가 남는다
                        transaction.erase( uploadTable, stored._key, stored._version );
                        transaction.erase( UserContentStoreLogic::getContentTable(), uploaded._contentKey );
                        transaction.erase( UserContentStoreLogic::getBytesTable(), uploaded._contentKey );
                    }
                    const ServiceStoreResult committed = ServiceCommitRunner::commitOnce( connection, transaction );
                    if ( committed != ServiceStoreResult::Ok )
                        return committed;
                }
            }

            /** @brief 신고한 시각을 읽습니다. 값이 깨졌으면 false 입니다. */
            static bool readReportedTime( const ServiceRecord& record, UnixMilliseconds& outTime )
            {
                UserContentReportedRecord reported;
                if ( UserContentStoreLogic::getReportedTable().decode( record, reported ) == false )
                    return false;
                outTime = reported._created;
                return true;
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

    const ServiceRecordTable<UserContentReportedRecord>& UserContentStoreLogic::getReportedTable()
    {
        static const ServiceRecordTable<UserContentReportedRecord> s_table{ "usercontent_reported" };
        return s_table;
    }

    const ServiceIndexTable& UserContentStoreLogic::getReportedExpiryTable()
    {
        static const ServiceIndexTable s_table{ "usercontent_reported_expiry" };
        return s_table;
    }

    UserContentServiceResult UserContentStoreLogic::upload( IServiceStoreConnection& connection, const UserContentUploadRequest& request, const UserContentCallInput& input,
                                                            UserContentUploadReply& outReply )
    {
        using Internal = UserContentStoreLogicInternal;

        outReply                                   = UserContentUploadReply{};
        const optional<ServiceKeySegment> type     = Internal::makeType( request._type );
        const bool                        bKeyOk   = input._keyHigh != 0 || input._keyLow != 0;
        const bool                        bSizeOk  = request._bytes.empty() == false && request._bytes.size() <= static_cast<size_t>( UserContentProtocol::kMaxContentBytes );
        const bool                        bBodyOk  = type.has_value() && bSizeOk;
        const bool                        bInputOk = bKeyOk && input._accountID != kInvalidAccountID && input._maxContentPerAccount > 0;
        if ( bBodyOk == false || bInputOk == false )
            return UserContentServiceResult::fail( OnlineError::kInvalidRequest );

        const string uploadKey   = UserContentUploadKey{ input._accountID, input._keyHigh, input._keyLow }.str();
        const string ownedPrefix = UserContentUploadKey::makePrefix( input._accountID );
        const string contentKey  = UserContentKey{ *type, input._now, input._uniqueID }.str();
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
            vector<ServiceRecord>           listOwned;
            const ServiceRecordReader::Read owned = ServiceRecordReader::readAll( attempt, getUploadTable(), ownedPrefix, maxOwned, maxOwned, SortOrder::Ascending, listOwned );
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

    UserContentServiceResult UserContentStoreLogic::findUploaded( IServiceStoreConnection& connection, const UserContentCallInput& input, UserContentUploadReply& outReply )
    {
        outReply = UserContentUploadReply{};
        UserContentUploadRecord  uploaded;
        const ServiceStoreResult found = getUploadTable().read( connection, UserContentUploadKey{ input._accountID, input._keyHigh, input._keyLow }.view(), uploaded );
        if ( found == ServiceStoreResult::NotFound )
            return UserContentServiceResult::fail( OnlineError::kNotFound );
        if ( found != ServiceStoreResult::Ok )
            return UserContentServiceResult::fail( OnlineError::kUnavailable );
        outReply._contentKey = uploaded._contentKey;
        return UserContentResult::Ok;
    }

    UserContentServiceResult UserContentStoreLogic::list( IServiceStoreConnection& connection, const UserContentListRequest& request, const UserContentCallInput& input,
                                                          UserContentListReply& outReply )
    {
        using Internal = UserContentStoreLogicInternal;

        outReply                                   = UserContentListReply{};
        const optional<ServiceKeySegment> type     = Internal::makeType( request._type );
        const bool                        bCountOk = 1 <= request._maxCount && request._maxCount <= UserContentProtocol::kMaxListCount;
        if ( type.has_value() == false || bCountOk == false )
            return UserContentServiceResult::fail( OnlineError::kInvalidRequest );
        if ( request._cursor.empty() == false )
        {
            // 커서는 앞 응답이 준 같은 종류의 키다. 다른 모양의 글을 저장소 목록 읽기에 넘기지 않는다
            const optional<Internal::ParsedKey> cursor = Internal::parseKey( request._cursor );
            if ( cursor.has_value() == false || cursor->_type.view() != type->view() )
                return UserContentServiceResult::fail( OnlineError::kInvalidRequest );
        }
        // 쪽이 통째로 숨긴 콘텐츠면 다음 쪽으로 넘어간다. 상한까지 모두 숨긴 것이면 빈 목록과 커서를 주고 클라이언트가 이어 읽는다.
        // shortcut: 올린 계정마다 제재 레코드를 하나씩 읽는다(쪽마다 많아야 `kMaxListCount`), 목록 호출이 저장소 부하로 보이면 제재 버스를 듣는 캐시(`ServiceSanctionBus`)로 올린다
        const string                   typePrefix = UserContentKey::makePrefix( *type );
        unordered_map<AccountID, bool> mapHidden;
        outReply._nextCursor = request._cursor;
        for ( int32 pageIndex = 0; pageIndex < Internal::kMaxListPageRead; ++pageIndex )
        {
            const string            cursor = outReply._nextCursor;
            vector<ServiceRecord>   listRecord;
            const ServiceRecordPage page = ServiceRecordReader::readPage( connection, getContentTable(), typePrefix, cursor, request._maxCount, SortOrder::Descending, listRecord );
            if ( page.isOk() == false )
                return UserContentServiceResult::fail( OnlineError::kUnavailable );
            for ( const ServiceRecord& stored : listRecord )
            {
                const optional<Internal::ParsedKey> parsed = Internal::parseKey( stored._key );
                UserContentRecord                   record;
                if ( parsed.has_value() == false || getContentTable().decode( stored, record ) == false )
                    return UserContentServiceResult::fail( OnlineError::kUnavailable ); // 깨진 머리를 건너뛰어 목록을 줄이지 않는다
                auto hiddenIt = mapHidden.find( record._authorID );
                if ( hiddenIt == mapHidden.end() )
                {
                    bool bHidden = false;
                    if ( Internal::readHidden( connection, record._authorID, input, bHidden ) != ServiceStoreResult::Ok )
                        return UserContentServiceResult::fail( OnlineError::kUnavailable );
                    hiddenIt = mapHidden.emplace( record._authorID, bHidden ).first;
                }
                if ( hiddenIt->second == false )
                    Internal::fillView( stored._key, *parsed, record, input._accountID, outReply._listContent.emplace_back() );
            }
            outReply._nextCursor = page._nextCursor;
            if ( outReply._listContent.empty() == false || outReply._nextCursor.empty() )
                break;
        }
        return UserContentResult::Ok;
    }

    UserContentServiceResult UserContentStoreLogic::download( IServiceStoreConnection& connection, string_view contentKey, const UserContentCallInput& input, UserContentDownloadReply& outReply )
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
        bool       bHidden   = false;
        const bool bReadable = readHead == ServiceStoreResult::Ok && Internal::readHidden( connection, record._authorID, input, bHidden ) == ServiceStoreResult::Ok;
        if ( bReadable == false )
            return UserContentServiceResult::fail( OnlineError::kUnavailable );
        if ( bHidden )
            return UserContentServiceResult::fail( OnlineError::kNotFound );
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
        Internal::fillView( contentKey, *parsed, record, input._accountID, outReply._view );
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
        // shortcut: 신고한 표식은 TTL(`_reportedTTL`)이 지나면 사라져 그 뒤의 재신고는 새 신고가 된다, 신고 하나가 그보다 오래 열려 있는 운영이면 표식을 신고가 닫힐 때까지 남긴다
        const string reportedKey = UserContentReportedKey{ input._accountID, request._contentKey }.str();
        return ServiceCommitRunner::run<UserContentServiceResult>( connection, "UserContent.Report", [&]( ServiceCommitAttempt& attempt ) -> optional<UserContentServiceResult>
        {
            // 콘텐츠보다 먼저 읽는다. 신고가 받아들여진 뒤 콘텐츠가 내려갔어도 재전송의 답이 같다
            UserContentReportedRecord reported;
            const ServiceStoreResult  readReported = getReportedTable().read( attempt, reportedKey, reported );
            if ( readReported == ServiceStoreResult::Ok )
                return UserContentServiceResult{ UserContentResult::Ok };
            if ( readReported != ServiceStoreResult::NotFound )
                return UserContentServiceResult::fail( OnlineError::kUnavailable );

            UserContentRecord        record;
            const ServiceStoreResult readHead = getContentTable().read( attempt, request._contentKey, record );
            if ( readHead == ServiceStoreResult::NotFound )
                return UserContentServiceResult::fail( OnlineError::kNotFound );
            bool       bHidden   = false;
            const bool bReadable = readHead == ServiceStoreResult::Ok && Internal::readHidden( attempt, record._authorID, input, bHidden ) == ServiceStoreResult::Ok;
            if ( bReadable == false )
                return UserContentServiceResult::fail( OnlineError::kUnavailable );
            if ( bHidden )
                return UserContentServiceResult::fail( OnlineError::kNotFound ); // 숨긴 콘텐츠는 없는 것과 같은 답이다
            if ( record._authorID == input._accountID )
                return UserContentResult::OwnContent;

            // 문맥 줄 하나: 올린 계정과 콘텐츠 키. GM 도구는 이 키로 콘텐츠를 가린다
            ServiceReport report;
            report._category        = ServiceReportConstant::kUserContentCategory;
            report._context         = string( parsed->_type.view() );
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
            reported._created = input._now;
            transaction.put( getReportedTable(), reportedKey, reported, ServiceRecord::kAbsentVersion );
            transaction.put( getReportedExpiryTable(), ServiceTTLRule::makeTTLIndexKey( input._now, reportedKey ), ServiceRecord::kAnyVersion );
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
            Internal::stageRemove( contentKey, record, transaction );
            return attempt.commitAnswer( transaction, UserContentServiceResult{ UserContentResult::Ok } );
        } );
    }

    ServiceStoreResult UserContentStoreLogic::stageTakeDown( IServiceStoreConnection& connection, string_view contentKey, ServiceTransaction& inoutTransaction, AccountID& outAuthorID )
    {
        using Internal = UserContentStoreLogicInternal;

        outAuthorID = kInvalidAccountID;
        if ( Internal::parseKey( contentKey ).has_value() == false )
            return ServiceStoreResult::Invalid;
        UserContentRecord        record;
        const ServiceStoreResult readHead = getContentTable().read( connection, contentKey, record );
        if ( readHead != ServiceStoreResult::Ok )
            return readHead;
        Internal::stageRemove( contentKey, record, inoutTransaction );
        outAuthorID = record._authorID;
        return ServiceStoreResult::Ok;
    }

    ServiceTTLRule UserContentStoreLogic::makeReportedTTLRule( Duration expireAfter )
    {
        ServiceTTLRule rule;
        rule._table         = getReportedTable();
        rule._ttlIndexTable = getReportedExpiryTable();
        rule._expireAfter   = expireAfter;
        rule._pfnReadTime   = &UserContentStoreLogicInternal::readReportedTime; // 지운 뒤 다시 신고한 표식은 새 시각이라 낡은 색인 줄만 지운다
        return rule;
    }

    ServiceStoreResult UserContentStoreLogic::deleteAccount( IServiceStoreConnection& connection, AccountID accountID, UnixMilliseconds /*now*/ )
    {
        const ServiceStoreResult owned = UserContentStoreLogicInternal::removeOwnedContent( connection, accountID );
        if ( owned != ServiceStoreResult::Ok )
            return owned;
        return ServiceCommitRunner::erasePrefix( connection, getReportedTable(), UserContentReportedKey::makePrefix( accountID ),
                                                 []( const ServiceRecord& stored, ServiceTransaction& inoutTransaction )
        {
            UnixMilliseconds reported{};
            if ( UserContentStoreLogicInternal::readReportedTime( stored, reported ) ) // 시각을 못 읽은 표식의 색인 줄은 쓸기가 표식 없음을 보고 지운다
                inoutTransaction.erase( getReportedExpiryTable(), ServiceTTLRule::makeTTLIndexKey( reported, stored._key ) );
        } );
    }
} // namespace sw
