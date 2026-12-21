/**
 * @file ServiceRecordReader.h
 * @brief 저장소 레코드 목록 읽기의 유일한 입구입니다. 한 쪽 읽기는 "다음 쪽이 있을 수 있다" 를, 다 읽기는 "상한에서 잘렸다" 를 결과에 반드시 싣습니다.
 * @details - `IServiceStoreConnection::listRecords` 는 보호 멤버라 이 형식만 부른다(접근 제어) — 한 쪽만 읽고 그 뒤를 조용히 버리는 모양(감사 O-18: 우편함 모두 받기 ·
 *            점검 표 · 라이브 이벤트 · 공지 · 길드 창고)을 형식으로 막는다. 결과 형식은 `[[nodiscard]]` 라 받지 않으면 컴파일 경고(오류)이다.
 *          - `readPage`: 커서로 직접 넘기는 쪽 읽기. 쪽이 가득 찼으면 `_nextCursor` 가 그 쪽의 마지막 키다(비면 끝).
 *          - `readAll`: 처음부터 끝까지 쪽으로 넘기며 읽는다. `maxTotal` 에 닿으면 `_bTruncated` 를 켠다 — 부른 쪽이 그 뜻(오류 · 이전 상태 유지 · 다음에 이어 읽기)을 정한다.
 *          - `visitAll`: 상한 없이 끝까지 쪽으로 넘기며 레코드마다 방문한다. 전체를 봐야 맞는 일(해산 · 정산 · 이전 · 삭제)은 이것을 쓴다 — 한 쪽만 읽고 나머지를 두는 모양이 결과를 틀리게 한다.
 *          언리얼 · 유니티 백엔드 SDK 의 페이지 토큰(PlayFab `ContinuationToken` · Nakama `cursor`)과 같은 계약이다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"

#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"

namespace sw
{
    /** @brief 한 쪽 읽기의 결과입니다. */
    struct [[nodiscard]] ServiceRecordPage
    {
        string             _nextCursor{}; ///< 쪽이 가득 찼으면 그 쪽의 마지막 키(다음 쪽의 커서)이다. 비면 더 없다
        ServiceStoreResult _result{ ServiceStoreResult::Unavailable };

        [[nodiscard]] bool isOk() const { return _result == ServiceStoreResult::Ok; }
        [[nodiscard]] bool hasMore() const { return _nextCursor.empty() == false; }
    };

    /**
     * @brief 한 쪽 읽기를 부른 쪽의 항목으로 푼 결과입니다. 주기 훑기(지급 알림 · 철회 대기열)는 `_nextCursor` 를 들고 다음 읽기를 그 뒤에서 잇고, 비면 처음으로 돌아간다.
     * @details 지우지 않고 남는 레코드가 앞 쪽을 채워도 뒤 레코드가 차례를 받게 하는 모양이다. 커서는 `ServiceRecordPage::_nextCursor` 그대로라 풀지 못한 레코드도 센다.
     */
    template <typename TItem>
    struct ServiceScanPage
    {
        vector<TItem> _listItem{};
        string        _nextCursor{}; ///< 쪽이 가득 찼으면 그 쪽의 마지막 키이다. 비면 끝이다

        [[nodiscard]] bool hasMore() const { return _nextCursor.empty() == false; }
    };

    /** @brief 다 읽기의 결과입니다. */
    struct [[nodiscard]] ServiceRecordRead
    {
        ServiceStoreResult _result{ ServiceStoreResult::Unavailable };
        uint8              _bTruncated{ SW_FALSE }; ///< `maxTotal` 에 닿아 뒤를 읽지 않았다

        [[nodiscard]] bool isOk() const { return _result == ServiceStoreResult::Ok; }
    };

    /**
     * @struct ServiceRecordReader
     * @brief 레코드 목록 읽기입니다. 저장소 스레드에서 부릅니다.
     */
    struct ServiceRecordReader
    {
        /** @brief @p keyPrefix 의 키를 @p cursorKey 다음부터 @p maxCount 개까지 @p outListRecord 뒤에 붙입니다(`IServiceStoreConnection::listRecords` 와 같은 뜻). */
        static ServiceRecordPage readPage( IServiceStoreConnection& connection, const hashed_string& table, string_view keyPrefix, string_view cursorKey, int32 maxCount,
                                           SortOrder order, vector<ServiceRecord>& outListRecord )
        {
            ServiceRecordPage      page;
            const size_t           sizeBefore = outListRecord.size();
            const ServiceListQuery query{ keyPrefix, cursorKey, maxCount, order };
            page._result = connection.listRecords( table, query, outListRecord );
            if ( page._result == ServiceStoreResult::Invalid && query.isWellFormed() == false )
            {
                // 저장소가 거절했다 — 부르는 쪽이 `Invalid` 만 받아도 어느 한도인지 남는다(한 번만: 클라이언트 값이 닿는 길이 로그를 채우지 않게)
                SW_LOG_ERROR_ONCE_ID( "ServiceRecordReader.QueryOutOfLimit", "Service list read was refused: count %# (limit %#), prefix %# B, cursor %# B (limit %# B)", maxCount, OnlineLimit::kMaxListPage,
                                      keyPrefix.size(), cursorKey.size(), OnlineLimit::kMaxKeySize );
            }
            const size_t readCount = outListRecord.size() - sizeBefore;
            const bool   bFullPage = maxCount > 0 && readCount == static_cast<size_t>( maxCount );
            if ( page.isOk() && bFullPage )
                page._nextCursor = outListRecord.back()._key;
            return page;
        }

        /**
         * @brief @p keyPrefix 의 키를 처음부터 끝까지 @p pageSize 씩 넘기며 레코드마다 @p visitor(`bool( const ServiceRecord& )`)를 부릅니다. 상한이 없습니다.
         * @details @p visitor 가 false 면 거기서 멈추고 Ok 다(부른 쪽이 자기 오류를 따로 들고 멈출 때도 쓴다). 읽기가 실패하면 그 결과다.
         *          읽기 집합 연결에서는 읽은 쪽마다 다음 커밋에 범위 조건이 하나씩 붙는다(`ServiceTransaction::kMaxConditionCount`) — 한 트랜잭션으로 끝낼 일은 쪽을 크게 잡고,
         *          그보다 큰 표를 지우는 일은 쪽마다 커밋한다(`ServiceCommitRunner::erasePrefix` 모양).
         */
        template <typename Visitor>
        [[nodiscard]] static ServiceStoreResult visitAll( IServiceStoreConnection& connection, const hashed_string& table, string_view keyPrefix, int32 pageSize, Visitor&& visitor )
        {
            string cursorKey;
            for ( ;; )
            {
                vector<ServiceRecord>   listRecord;
                const ServiceRecordPage page = readPage( connection, table, keyPrefix, cursorKey, pageSize, SortOrder::Ascending, listRecord );
                if ( page.isOk() == false )
                    return page._result;
                for ( const ServiceRecord& record : listRecord )
                {
                    if ( visitor( record ) == false )
                        return ServiceStoreResult::Ok;
                }
                if ( page.hasMore() == false )
                    return ServiceStoreResult::Ok;
                cursorKey = page._nextCursor;
            }
        }

        /**
         * @brief @p keyPrefix 의 키를 처음부터 @p pageSize 씩 넘기며 @p maxTotal 개까지 @p outListRecord 뒤에 붙입니다. 더 남았으면 `_bTruncated` 입니다.
         * @details 실패하면 그때까지 붙인 것은 남고 결과가 실패다 — 부른 쪽이 반쯤 읽은 목록을 쓰지 않는다.
         */
        static ServiceRecordRead readAll( IServiceStoreConnection& connection, const hashed_string& table, string_view keyPrefix, int32 pageSize, int32 maxTotal, SortOrder order,
                                          vector<ServiceRecord>& outListRecord )
        {
            ServiceRecordRead read;
            string            cursorKey;
            const size_t      sizeStart  = outListRecord.size();
            int32             totalCount = 0;
            for ( ;; )
            {
                const int32             remaining = maxTotal - totalCount;
                const int32             request   = remaining < pageSize ? remaining : pageSize;
                const ServiceRecordPage page      = readPage( connection, table, keyPrefix, cursorKey, request + ( remaining <= pageSize ? 1 : 0 ), order, outListRecord );
                read._result                      = page._result;
                if ( page.isOk() == false )
                    return read;
                const int32 pageCount = static_cast<int32>( outListRecord.size() - sizeStart ) - totalCount;
                if ( remaining <= pageSize )
                {
                    // 마지막 쪽은 하나 더 읽어 남았는지 본다 — 남았으면 그 하나를 빼고 잘림을 싣는다
                    if ( pageCount > remaining )
                    {
                        outListRecord.pop_back();
                        read._bTruncated = SW_TRUE;
                    }
                    return read;
                }
                totalCount += pageCount;
                if ( page.hasMore() == false )
                    return read;
                cursorKey = page._nextCursor;
            }
        }

        /**
         * @brief 표 전체를 읽어 레코드마다 풀고 @p isValid( `const TRecord&` ) 로 쓰기 규칙을 다시 확인해 @p outList 에 붙입니다. 상한에서 잘렸거나 풀지 못한 · 규칙을 어긴 레코드가 있으면 Invalid 입니다.
         * @details 막는 규칙(점검 표)이나 켜는 규칙(라이브 이벤트)의 레코드를 조용히 버리면 상태가 틀리므로, 부른 쪽이 이전 값을 두도록 오류로 돌려준다(감사 O-18). 풀기 실패는 표가 로그를 남긴다.
         */
        template <typename TTable, typename TRecord, typename TValid>
        [[nodiscard]] static ServiceStoreResult readAllValid( IServiceStoreConnection& connection, const TTable& table, int32 pageSize, int32 maxTotal, TValid&& isValid, vector<TRecord>& outList )
        {
            vector<ServiceRecord>   listRecord;
            const ServiceRecordRead listed = readAll( connection, table, "", pageSize, maxTotal, SortOrder::Ascending, listRecord );
            if ( listed._result != ServiceStoreResult::Ok )
                return listed._result;
            if ( listed._bTruncated == SW_TRUE )
            {
                SW_LOG_ERROR_ID( "ServiceRecordReader.TableTooLarge", "Service table '%#' has more than %# records - kept the previous state", table.getName().c_str(), maxTotal );
                return ServiceStoreResult::Invalid;
            }
            for ( const ServiceRecord& record : listRecord )
            {
                TRecord value;
                if ( table.decode( record, value ) == false )
                    return ServiceStoreResult::Invalid; // 표가 오류 로그를 남겼다
                if ( isValid( value ) == false )
                {
                    SW_LOG_ERROR_ID( "ServiceRecordReader.RecordBreaksWriteRules", "Service record '%#' in '%#' breaks the write rules", record._key, table.getName().c_str() );
                    return ServiceStoreResult::Invalid;
                }
                outList.push_back( std::move( value ) );
            }
            return ServiceStoreResult::Ok;
        }
    };
} // namespace sw
