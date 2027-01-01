/**
 * @file OnlineLimitSettings.h
 * @brief 온라인 서비스의 방어용 바이트 상한입니다. 서버 설정 파일(`Config/Server/Online/<이름>.online.json` 의 `_limit`)이 정하고, 클라이언트는 접속(Hello 답)에서 서버의 값을 받습니다.
 * @details - 칸 하나를 더할 때 고치는 곳은 여기 한 줄이다. 기본값 · 최소 · 최대가 선언에 있고, 이 구조체가 그대로 설정 칸이자 Hello 답의 몸이다.
 *          - 기본값을 선언에 두는 까닭: 클라이언트는 접속하기 전에도 값이 있어야 하고, 파일에 필수로 적게 하면 칸 하나에 고치는 곳이 둘이 된다.
 *          - 최대는 형식이 정한다(레코드 쓰기 블록 · 개수 칸 폭 · 보낼 줄). 올리려면 코드와 스키마가 바뀐다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Game/Framework/Runtime/Online/Service/OnlineLimit.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;

    /** @brief 온라인 서비스의 방어용 바이트 상한입니다. 콘텐츠 수를 정하지 않습니다. */
    REFLECT( ReadValidate = validate )
    struct SW_GAME_API OnlineLimitSettings
    {
        REFLECT_BODY();

        static constexpr int32 kBodyHeadroom  = 4096;            ///< 큰 칸 하나를 싣는 본문이 나머지 칸(종류 · 이름 · 키)에 남길 자리
        static constexpr int32 kMinFrameBytes = 1024 * 1024;     ///< 목록 응답의 쪽 크기(코드 상수)가 이 프레임에 들게 정해져 있다
        static constexpr int32 kMaxFrameBytes = 2 * 1024 * 1024; ///< 연결의 보낼 줄 상한(4 MiB)의 절반이다. 클라이언트는 서버 값을 받기 전이라 늘 여기까지 받는다

        /** @brief 요청 본문 하나의 상한입니다. 넘으면 클라이언트는 보내지 않고, 서버는 거절하고 연결을 닫습니다. */
        PROPERTY( Min = 16384, Max = 1048576 )
        int32 _maxRequestBytes{ 64 * 1024 };
        /** @brief 서버가 받고 보내는 스트림 프레임 본문 하나의 상한입니다(`StreamEndpointDesc::_maxFrameBodySize`). */
        PROPERTY( Min = OnlineLimitSettings::kMinFrameBytes, Max = OnlineLimitSettings::kMaxFrameBytes )
        int32 _maxFrameBytes{ kMinFrameBytes };
        /** @brief 저장 레코드 하나의 상한입니다. 넘는 커밋은 `Invalid` 입니다. 기본값은 상용 문서 저장소의 문서 하나 상한(Firestore 1 MiB)과 같습니다. 이미 저장된 레코드보다 작게 내리면 그 레코드를 고쳐 쓰지 못합니다. */
        PROPERTY( Min = 65536, Max = OnlineLimit::kMaxRecordSize )
        int32 _maxRecordBytes{ 1024 * 1024 };
        /** @brief 사용자 제작 콘텐츠 하나의 상한입니다. 넘는 올리기는 `UserContentResult::TooLarge` 입니다. */
        PROPERTY( Min = 1, Max = OnlineLimit::kMaxUserContentSize )
        int32 _maxUserContentBytes{ 48 * 1024 };
        /** @brief 스토어 영수증 한 장의 상한입니다. Apple JWS 는 수 KB 입니다. */
        PROPERTY( Min = 4096, Max = OnlineLimit::kMaxReceiptSize )
        int32 _maxReceiptBytes{ 16 * 1024 };

        /** @brief 칸 사이 규칙을 봅니다 — 콘텐츠 · 영수증은 요청 하나에, 콘텐츠는 레코드 하나에, 요청은 프레임 하나에 들어야 한다. 서버는 설정을 읽을 때, 클라이언트는 받은 값을 읽을 때 부른다. */
        void validate( ValidationContext& context ) const;
    };
} // namespace sw
