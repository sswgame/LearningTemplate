/**
 * @file ServiceSanctionState.h
 * @brief 계정 제재의 값 형식입니다. 종류와 계정 하나의 제재 상태 — 관리자 조회 응답(키트 프로토콜)에 실려 클라이언트 · 도구도 읽습니다.
 * @details 레코드 읽기 · 쓰기(`ServiceSanction`)와 제재 버스 주제는 서버만 돌아 `Sanction/Server/ServiceSanction.h` 에 있다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Runtime/Online/Store/ServiceRecordUnknownFields.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 제재 종류입니다. 저장 값이라 순서를 바꾸지 않는다. */
    ENUM()
    enum class ServiceSanctionKind : uint8
    {
        ChatMute = 0, ///< 채팅 금지
        Suspend,      ///< 기간 정지. 로그인을 거절하고 세션을 끊는다
        Ban,          ///< 영구 정지
        MatchBan,     ///< 매칭 제한. 줄 서기와 로비 입장을 거절한다(로그인 · 세션은 그대로)
        Count
    };
} // namespace sw

namespace sw
{
    /** @brief 계정 하나의 제재 상태입니다. 관리자 조회 응답에 스키마 결합형으로 실립니다. `_version` 은 레코드 버전이라 `PROPERTY` 가 아니며 와이어에 싣지 않습니다. */
    REFLECT()
    struct SW_GAME_API ServiceSanctionState
    {
        REFLECT_BODY();
        static constexpr UnixMilliseconds kPermanent{ 0x7FFFFFFFFFFFFFFFll }; ///< 영구 정지의 끝 시각

        static constexpr int32 kMaxReasonCodeSize = 256; ///< 관리자 제재 요청(`AdminRequest::_reasonCode`)도 이 값을 상한으로 받는다

        PROPERTY( MaxCount = kMaxReasonCodeSize )
        string _reasonCode{}; ///< 표시용 사유 코드(로컬라이제이션 키). 가장 최근 것이다
        PROPERTY( Name = "_arrUntilMs" )
        EnumArray<ServiceSanctionKind, UnixMilliseconds> _arrUntil{}; ///< 기준점(0) = 없음. 텍스트 키는 열거자 이름(`EnumArrayWrapper`), 스키마 결합형 본문은 `int64[4]` 와 같다(스키마 해시는 칸 철자를 섞어 바뀐다 — 같은 빌드끼리의 바이트라 변환이 필요 없다)
        /** @brief 지금 걸린 제재마다 받은 이의 신청 수입니다. 그 종류가 새로 걸리면 0 부터 다시 센다(`AdminStoreLogic`). */
        PROPERTY()
        EnumArray<ServiceSanctionKind, int32> _arrAppealCount{};
        uint64                                _version{ 0 };        ///< 레코드 판(0 = 레코드 없음). 저장하지 않는다
        ServiceRecordUnknownFields            _unknownProperties{}; ///< 제재 표(`service_sanction`) 레코드가 이 빌드가 모르는 칸을 든다
    };
} // namespace sw
