/**
 * @file UserContentStoreLogic.h
 * @brief 사용자 제작 콘텐츠 공유의 저장 부분입니다. 올리기 · 목록 · 받기 · 신고 · 지우기 · 탈퇴 정리를 처리하는 저장소 스레드의 동기 함수입니다.
 * @details - 콘텐츠 하나는 줄 셋이다: 머리(`usercontent_item`, 키 `<종류>/<올린 시각 16진>/<고유 16진>`), 바이트(`usercontent_bytes`, 같은 키),
 *            계정 색인(`usercontent_upload`, 키 `<계정 16진>/<멱등 키 위 16진>.<아래 16진>` → 콘텐츠 키). 셋을 한 트랜잭션으로 쓰고 지운다.
 *            바이트를 머리와 나눈 까닭은 목록이 쪽마다 바이트(콘텐츠마다 수십 KB)를 읽지 않게 하려는 것이다.
 *          - 올리기는 계정 색인으로 같은 멱등 키의 재전송을 가리고(앞의 키를 돌려준다), 같은 접두(`<계정>/`)의 줄 수로 계정 상한을 센다. 색인 읽기가 그 시도의 커밋 조건이라
 *            두 기기가 동시에 올려도 상한을 넘지 않는다.
 *          - 서버는 바이트의 뜻을 읽지 않는다(`ServiceOpaqueTable`). 크기만 보고, 내용 검사는 받은 클라이언트가 그 종류의 읽기로 한다.
 *          - 지우기는 올린 계정만 한다. 남의 것은 있는지도 알리지 않는다(`kNotFound`).
 *          - 신고는 기반의 신고 큐(`ServiceReportStore`, 종류 `usercontent`)에 열린 신고로 쌓는다. 문맥 줄 하나에 콘텐츠 키와 올린 계정을 남겨 GM 도구가 읽는다.
 *          - 보존: 콘텐츠는 올린 계정이 지우거나 탈퇴할 때까지 남는다(계정 상한이 양을 묶는다). 탈퇴 정리(`deleteAccount`)가 그 계정의 줄 셋을 모두 지운다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/UserContent/Runtime/UserContentProtocol.h"
#include "Game/Framework/Runtime/Online/Identity/AccountIdentity.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/ServiceRecordUnknownFields.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 올린 콘텐츠 하나의 머리(`usercontent_item`)입니다. 올린 시각은 키에 있다. */
    REFLECT()
    struct UserContentRecord
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = OnlineLimit::kMaxDisplayNameSize )
        string _authorName{}; ///< 올린 때의 표시 이름(목록 · 신고 문맥에 싣는다)
        PROPERTY()
        AccountID _authorID{ kInvalidAccountID };
        PROPERTY()
        uint64 _uploadKeyHigh{ 0 }; ///< 올린 요청의 멱등 키 — 계정 색인(`usercontent_upload`)의 키 칸이라 지울 때 그 줄을 찾는다
        PROPERTY()
        uint64 _uploadKeyLow{ 0 };
        PROPERTY( Min = 0, Max = UserContentProtocol::kMaxContentBytes )
        int32 _byteCount{ 0 };

        ServiceRecordUnknownFields _unknownProperties{};
    };

    /** @brief 계정 색인(`usercontent_upload`) 한 줄의 값입니다. 재전송 가리기 · 계정 상한 세기 · 탈퇴 정리가 `<계정>/` 접두로 읽습니다. */
    REFLECT()
    struct UserContentUploadRecord
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = UserContentProtocol::kMaxContentKeySize )
        string _contentKey{};

        ServiceRecordUnknownFields _unknownProperties{};
    };

    /** @brief 올리기 · 신고의 서버 입력입니다. 요청 본문에 없는 값(계정 · 표시 이름 · 시각 · 멱등 키 · 난수 · 상한)은 서버가 채웁니다. */
    struct UserContentCallInput
    {
        string           _authorName{}; ///< 올리기만 쓴다. 계정 키트가 없는 조립은 빈 글이다
        AccountID        _accountID{ kInvalidAccountID };
        UnixMilliseconds _now{};
        uint64           _keyHigh{ 0 }; ///< 요청 멱등 키(올리기)
        uint64           _keyLow{ 0 };
        uint64           _uniqueID{ 0 };             ///< 서버 보안 난수. 콘텐츠 키 · 신고 키의 고유 칸이며 저장소 재시도 바깥에서 한 번 뽑는다
        int32            _maxContentPerAccount{ 0 }; ///< 올리기만 쓴다(`UserContentKitConfig::_maxContentPerAccount`)
    };

    /** @brief 사용자 제작 콘텐츠 저장 함수 모음입니다. 저장소 스레드에서 부릅니다. */
    struct SW_KIT_SERVER_API UserContentStoreLogic
    {
        static constexpr const utf8* kReportCategory = "usercontent"; ///< 신고 큐의 종류(`ServiceReport::_category`)

        static const ServiceRecordTable<UserContentRecord>&       getContentTable(); ///< "usercontent_item"
        static const ServiceOpaqueTable&                          getBytesTable();   ///< "usercontent_bytes"
        static const ServiceRecordTable<UserContentUploadRecord>& getUploadTable();  ///< "usercontent_upload"

        /**
         * @brief 콘텐츠 하나를 올립니다(한 트랜잭션: 재전송 확인 · 계정 상한 · 머리 · 바이트 · 계정 색인). 종류 · 크기 상한은 서비스가 먼저 가른다.
         * @param outReply 올린 콘텐츠의 키입니다. 같은 멱등 키의 재전송은 다시 쓰지 않고 앞의 키로 Ok 입니다.
         */
        static UserContentServiceResult upload( IServiceStoreConnection& connection, const UserContentUploadRequest& request, const UserContentCallInput& input,
                                                UserContentUploadReply& outReply );
        /** @brief 종류 하나의 머리를 최근 것부터 @p outReply 에 채웁니다. @p accountID 가 올린 것은 `_bMine` 입니다. */
        static UserContentServiceResult list( IServiceStoreConnection& connection, AccountID accountID, const UserContentListRequest& request, UserContentListReply& outReply );
        /** @brief 콘텐츠 하나의 머리와 바이트를 읽습니다. 없으면 `kNotFound` 입니다. */
        static UserContentServiceResult download( IServiceStoreConnection& connection, AccountID accountID, string_view contentKey, UserContentDownloadReply& outReply );
        /** @brief 콘텐츠를 신고 큐에 열린 신고로 넣습니다. 자기 것은 `OwnContent`, 없으면 `kNotFound` 입니다. */
        static UserContentServiceResult report( IServiceStoreConnection& connection, const UserContentReportRequest& request, const UserContentCallInput& input );
        /** @brief @p accountID 가 올린 콘텐츠를 지웁니다. 없거나 남의 것이면 `kNotFound` 입니다. */
        static UserContentServiceResult deleteContent( IServiceStoreConnection& connection, AccountID accountID, string_view contentKey );
        /**
         * @brief 탈퇴한 계정 @p accountID 가 올린 콘텐츠를 모두 지웁니다(`IAccountDeletionHook` — 키트 조립이 훅으로 내놓는다). 쪽마다 커밋하고 멱등입니다.
         * @return 다 지웠으면 Ok, 그사이 바뀌었으면 Conflict(다음 회차), 색인 줄이 깨졌으면 Corrupt, 저장소 문제면 Unavailable 입니다.
         */
        [[nodiscard]] static ServiceStoreResult deleteAccount( IServiceStoreConnection& connection, AccountID accountID, UnixMilliseconds now );
    };
} // namespace sw
