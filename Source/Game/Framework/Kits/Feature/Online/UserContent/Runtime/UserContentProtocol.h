/**
 * @file UserContentProtocol.h
 * @brief 사용자 제작 콘텐츠(만든 섬 · 사용자 맵) 공유 키트의 와이어 형식입니다. 올리기 · 목록 · 받기 · 신고 · 지우기의 메서드 표와 요청/응답 형식, 상한을 둡니다.
 * @details 결과는 두 층이다. 업무 결과(`UserContentResult`)는 응답의 `_result` 이고, 로그인 없음 · 깨진 요청 · 속도 제한 · 일시 장애와 없는 콘텐츠(`kNotFound` — 남의 것을 지우려 한 것도 같다)는
 *          공통 범주(`OnlineError`)로 `OnlineResult::_errorCode` 에 온다.
 *          서버는 바이트의 뜻을 읽지 않는다(종류 · 크기 · 계정 상한만 본다). 받은 쪽이 그 종류의 읽기로 검사하고, 맞지 않으면 버린다(복셀 섬은 `VoxelGameModeComponent::readIsland`).
 *          제목 같은 자유 글은 받지 않는다 — 채팅 금칙어 필터를 지나지 않는 글이 모든 계정의 목록에 보이게 된다(우편 소포와 같은 까닭). 목록은 올린 계정의 표시 이름과 시각만 싣는다.
 *          PlayFab 의 User Generated Content, Steam Workshop 의 올리기 · 구독 자리다. 언리얼 · 유니티 · Godot 엔진에는 없고 플랫폼 서비스가 맡는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Runtime/Online/Service/OnlineLimit.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodDesc.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief UserContent 키트의 업무 결과입니다. 와이어 값이므로 새 값은 `Count` 앞에만 더합니다.
     * @details 공통 범주는 두지 않는다(`OnlineError`). 없는 콘텐츠 · 남의 콘텐츠 지우기는 `kNotFound`, 올리기 · 신고 창을 넘으면 `kRateLimited` 다.
     */
    ENUM()
    enum class UserContentResult : uint8
    {
        Ok = 0,
        UnknownType,  ///< 서버 설정이 받지 않는 종류다
        TooLarge,     ///< 서버 설정의 바이트 상한을 넘었다
        QuotaReached, ///< 계정이 올려 둔 수가 상한이다 — 지운 뒤 다시 올린다
        OwnContent,   ///< 자기가 올린 것은 신고하지 않는다
        Count,
    };

    /** @brief 저장 함수의 결과입니다. 업무 결과이거나 공통 범주입니다. */
    using UserContentServiceResult = OnlineServiceResult<UserContentResult>;

    /** @brief 목록에 보이는 콘텐츠 하나입니다. 바이트는 싣지 않습니다(`Download` 가 준다). */
    REFLECT()
    struct SW_KIT_API UserContentView
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = UserContentProtocol::kMaxContentKeySize )
        string _contentKey{}; ///< 받기 · 신고 · 지우기가 되돌려 보내는 키
        PROPERTY( MaxCount = OnlineLimit::kMaxDisplayNameSize )
        string _authorName{}; ///< 올린 때의 표시 이름
        PROPERTY( Name = "createdMs" )
        UnixMilliseconds _created{};
        PROPERTY( Min = 0, Max = UserContentProtocol::kMaxContentBytes )
        int32 _byteCount{ 0 };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bMine{ SW_FALSE }; ///< 요청한 계정이 올린 것이다(지울 수 있고 신고할 수 없다)
    };

    /** @brief 올리기 요청입니다. 올린 계정 · 시각 · 키는 서버가 정합니다. */
    REFLECT()
    struct SW_KIT_API UserContentUploadRequest
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = UserContentProtocol::kMaxTypeSize )
        string _type{}; ///< 콘텐츠 종류 `[0-9a-z_-]`(예: `voxel_island`). 서버 설정이 받는 종류만 받는다
        PROPERTY( MaxCount = UserContentProtocol::kMaxContentBytes, Min = 0, Max = 255 )
        vector<uint8> _bytes{}; ///< 그 종류의 저장 바이트. 비면 `kInvalidRequest` 다
    };

    /** @brief 올리기 응답입니다. */
    REFLECT()
    struct SW_KIT_API UserContentUploadReply
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = UserContentProtocol::kMaxContentKeySize )
        string _contentKey{}; ///< `Ok` 일 때 올린 콘텐츠의 키. 같은 멱등 키의 재전송은 앞의 키를 돌려준다
        PROPERTY()
        UserContentResult _result{ UserContentResult::Ok };
    };

    /** @brief 목록 요청입니다. 종류 하나를 최근 것부터 읽습니다. */
    REFLECT()
    struct SW_KIT_API UserContentListRequest
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = UserContentProtocol::kMaxTypeSize )
        string _type{};
        PROPERTY( MaxCount = UserContentProtocol::kMaxContentKeySize )
        string _cursor{}; ///< 앞 응답의 `_nextCursor` 이며 처음에는 빈 글이다
        PROPERTY( Min = 1, Max = UserContentProtocol::kMaxListCount )
        int32 _maxCount{ 20 };
    };

    /** @brief 목록 응답입니다. */
    REFLECT()
    struct SW_KIT_API UserContentListReply
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = UserContentProtocol::kMaxListCount )
        vector<UserContentView> _listContent{};
        PROPERTY( MaxCount = UserContentProtocol::kMaxContentKeySize )
        string _nextCursor{}; ///< 비면 더 없다
    };

    /** @brief 콘텐츠 하나를 가리키는 요청입니다(받기 · 지우기). */
    REFLECT()
    struct SW_KIT_API UserContentKeyRequest
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = UserContentProtocol::kMaxContentKeySize )
        string _contentKey{};
    };

    /** @brief 받기 응답입니다. 바이트는 올린 그대로라 받은 쪽이 그 종류의 읽기로 검사합니다. */
    REFLECT()
    struct SW_KIT_API UserContentDownloadReply
    {
        REFLECT_BODY();
        PROPERTY()
        UserContentView _view{};
        PROPERTY( MaxCount = UserContentProtocol::kMaxContentBytes, Min = 0, Max = 255 )
        vector<uint8> _bytes{};
    };

    /** @brief 신고 요청입니다. 신고는 GM 도구의 신고 큐(`ServiceReportStore`)에 열린 신고로 쌓입니다. */
    REFLECT()
    struct SW_KIT_API UserContentReportRequest
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = UserContentProtocol::kMaxContentKeySize )
        string _contentKey{};
        PROPERTY( MaxCount = UserContentProtocol::kMaxReasonSize )
        string _reason{}; ///< 사유 코드 `[0-9a-z_.]`(현지화 키). 자유 글이 아니다
    };

    /** @brief 결과만 있는 응답입니다(신고 · 지우기). */
    REFLECT()
    struct SW_KIT_API UserContentResultReply
    {
        REFLECT_BODY();
        PROPERTY()
        UserContentResult _result{ UserContentResult::Ok };
    };

    /**
     * @struct UserContentProtocol
     * @brief UserContent 키트의 프로토콜 표, 메시지 목록, 등록 항목, 와이어 상한입니다.
     */
    struct SW_KIT_API UserContentProtocol
    {
        static constexpr uint16 kMethodRange = 0x0C00; ///< 메서드 · 알림 번호의 영역(와이어 값, 키트마다 다르다)

        using Table        = OnlineProtocolTable<UserContentProtocol, kMethodRange,
                                                 OnlineMethodList<
                                                     OnlineMethodDesc<struct UserContentUploadMethod, UserContentUploadRequest, UserContentUploadReply, OnlineMethodFlag::RequiresIdempotencyKey>,
                                                     OnlineMethodDesc<struct UserContentListMethod, UserContentListRequest, UserContentListReply, OnlineMethodFlag::ReadOnly>,
                                                     OnlineMethodDesc<struct UserContentDownloadMethod, UserContentKeyRequest, UserContentDownloadReply, OnlineMethodFlag::ReadOnly>,
                                                     OnlineMethodDesc<struct UserContentReportMethod, UserContentReportRequest, UserContentResultReply, OnlineMethodFlag::RequiresIdempotencyKey>,
                                                     // 올린 계정만 지운다
                                                     OnlineMethodDesc<struct UserContentDeleteMethod, UserContentKeyRequest, UserContentResultReply, OnlineMethodFlag::IdempotentRemove>>,
                                                 OnlinePushList<>>;
        using MessageTypes = Table::MessageTypes;
        using ResultName   = UserContentResult;

        static const OnlineProtocolEntry kOnlineEntry; ///< 온라인 스키마 해시에 섞이는 등록 항목. 정의가 `.cpp` 에 있어 모듈이 오를 때 등록된다

        /** @brief 콘텐츠 하나의 바이트 상한입니다. 요청 본문 · 저장소 레코드 상한 안에 들도록 머리 몫을 남긴다. 서버 설정(`_maxContentBytes`)은 이 안에서 고른다. */
        static constexpr int32 kMaxContentBytes   = 48 * 1024;
        static constexpr int32 kMaxTypeSize       = 32;
        static constexpr int32 kMaxContentKeySize = 80; ///< `<종류>/<올린 시각 16진>/<고유 16진>` — 종류 32 + 34
        static constexpr int32 kMaxReasonSize     = 64; ///< 신고 사유 코드. 신고 레코드의 사유 상한(`ServiceReportConstant::kMaxReasonSize`)과 같다
        static constexpr int32 kMaxListCount      = 50;
    };

    static_assert( UserContentProtocol::kMaxContentBytes < OnlineLimit::kMaxRequestBodySize && UserContentProtocol::kMaxContentBytes < OnlineLimit::kMaxRecordSize,
                   "a user content blob must fit in one service request body and one store record" );
} // namespace sw
