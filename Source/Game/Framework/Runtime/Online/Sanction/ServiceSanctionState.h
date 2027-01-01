/**
 * @file ServiceSanctionState.h
 * @brief 계정 제재의 값 형식입니다. 종류와 계정 하나의 제재 상태 — 관리자 조회 응답(키트 프로토콜)에 실려 클라이언트 · 도구도 읽습니다.
 * @details 레코드 읽기 · 쓰기(`ServiceSanctionStore`)와 제재 버스 주제는 서버만 돌아 `Sanction/Server/ServiceSanctionStore.h` 에 있다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Runtime/Online/Store/ServiceRecordUnknownFields.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 제재 종류입니다. 저장 값이라 순서를 바꾸지 않는다. 고정 글은 이의 신청의 신고 사유 코드(`[0-9a-z_.]`)이자 관리자 조회 글의 이름이다. */
    ENUM()
    enum class ServiceSanctionType : uint8
    {
        ChatMute ENUMERATOR( Text = "chat_mute" ) = 0, ///< 채팅 금지
        Suspend  ENUMERATOR( Text = "suspend" ),       ///< 기간 정지. 로그인을 거절하고 세션을 끊는다
        Ban      ENUMERATOR( Text = "ban" ),           ///< 영구 정지
        MatchBan ENUMERATOR( Text = "match_ban" ),     ///< 매칭 제한. 줄 서기와 로비 입장을 거절한다(로그인 · 세션은 그대로)
        TradeBan ENUMERATOR( Text = "trade_ban" ),     ///< 거래 제한. 거래소 등록 · 구매와 1:1 거래의 초대 · 수락을 거절한다. 이미 맡긴 등록은 거둘 수 있다
        Count,
    };

    /** @brief 범위 제재의 종류입니다. 저장 값이라 순서를 바꾸지 않는다. 추방은 짧은 `EntryBan`(재입장 대기)이다. */
    ENUM()
    enum class ServiceScopedSanctionType : uint8
    {
        EntryBan = 0, ///< 그 범위(서버 · 채널)에 들어가지 못한다
        ChatMute,     ///< 그 범위(서버 · 채널 · 대화방)에서 말하지 못한다
        Count,
    };

    /** @brief 채널 범위이자 그 채널의 대화방 id(`channel.<번호 16진>`)의 글 형식입니다. 채널 채팅 금지와 대화방 제재가 같은 글이 되게 한 곳에 둡니다. */
    inline constexpr utf8 kServiceChannelScopeFormat[] = "channel.%x";
    /** @brief 서버 범위(`server.<서버 id 16진>`)의 글 형식입니다. */
    inline constexpr utf8 kServiceServerScopeFormat[] = "server.%x";

    /** @brief 범위 하나에 걸린 제재입니다. 범위는 서버 · 채널 · 대화방(대화 채널 id)의 글입니다. 전체 범위는 `ServiceSanctionState::_arrUntilByType` 입니다. */
    REFLECT()
    struct SW_GAME_API ServiceScopedSanction
    {
        REFLECT_BODY();
        static constexpr int32 kMaxScopeSize = 48; ///< 대화 채널 id 상한(`ChatLimit::kMaxChannelIDSize`)과 같다

        PROPERTY( MaxCount = kMaxScopeSize )
        string _scope{};
        PROPERTY( Name = "untilMs" )
        UnixMilliseconds _until{};
        PROPERTY()
        ServiceScopedSanctionType _type{ ServiceScopedSanctionType::EntryBan };
    };

    /** @brief 계정 하나의 제재 상태입니다. 관리자 조회 응답에 스키마 결합형으로 실립니다. `_version` 은 레코드 버전이라 `PROPERTY` 가 아니며 와이어에 싣지 않습니다. */
    REFLECT()
    struct SW_GAME_API ServiceSanctionState
    {
        REFLECT_BODY();
        static constexpr UnixMilliseconds kPermanent{ 0x7FFFFFFFFFFFFFFFll }; ///< 영구 정지의 끝 시각

        static constexpr int32 kMaxReasonCodeSize = 256;                                              ///< 관리자 제재 요청(`AdminRequest::_reasonCode`)도 이 값을 상한으로 받는다
        static constexpr int32 kMaxSanctionCount  = static_cast<int32>( ServiceSanctionType::Count ); ///< 계정 제재 조회 응답은 제재 종류마다 많아야 한 줄이다

        PROPERTY( MaxCount = kMaxReasonCodeSize )
        string _reasonCode{}; ///< 표시용 사유 코드(로컬라이제이션 키). 가장 최근 것이다
        PROPERTY( Name = "untilByTypeMs" )
        EnumArray<ServiceSanctionType, UnixMilliseconds> _arrUntilByType{}; ///< 기준점(0) = 없음. 텍스트 키는 열거자 이름(`EnumArrayWrapper`), 스키마 결합형 본문은 종류 수만큼의 `int64` 배열과 같다(스키마 해시는 칸 철자를 섞어 바뀐다 — 같은 빌드끼리의 바이트라 변환이 필요 없다)
        /** @brief 지금 걸린 제재마다 받은 이의 신청 수입니다. 그 종류가 새로 걸리면 0 부터 다시 센다(`AdminStoreLogic`). */
        PROPERTY()
        EnumArray<ServiceSanctionType, int32> _arrAppealCount{};
        static constexpr int32                kMaxScopedCount = 32; ///< 계정 하나에 동시에 걸 수 있는 범위 제재 수. 차면 새 제재를 거절한다
        PROPERTY( MaxCount = kMaxScopedCount )
        vector<ServiceScopedSanction> _listScoped{};        ///< 범위 제재. 끝난 것은 다음에 쓸 때 지운다
        uint64                        _version{ 0 };        ///< 레코드 판(0 = 레코드 없음). 저장하지 않는다
        ServiceRecordUnknownFields    _unknownProperties{}; ///< 제재 표(`service_sanction`) 레코드가 이 빌드가 모르는 칸을 든다
    };
} // namespace sw
