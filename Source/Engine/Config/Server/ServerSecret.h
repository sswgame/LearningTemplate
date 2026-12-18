/**
 * @file ServerSecret.h
 * @brief 서버 비밀(DB 비밀번호 · 캐시 AUTH · 키 암호)을 환경 변수에서 읽습니다. 설정 파일에는 변수 이름만 둡니다(`ServerConfig`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"

namespace sw
{
    class SecretText;

    enum class Requirement : uint8;

    /** @brief 서버 비밀을 읽는 도우미입니다. 로그에 값을 남기지 않습니다. */
    struct SW_API ServerSecret
    {
        /**
         * @brief @p environmentName 환경 변수를 @p outSecret 에 담습니다. 이름이 있는데 변수가 없으면 false 이며 오류 로그에는 이름만 적습니다.
         *        `Optional` 은 이름이 비면 true(비밀 없음)이고 빈 값도 받는다(비밀번호 없는 개발 DB). `Required`(서명 키 · 발급자 키)는 이름이 비거나 값이 비면 false 다.
         *        받는 형식이 사라질 때 지우는 `SecretText` 라 부르는 쪽이 지우기를 잊어도 값이 남지 않는다.
         */
        [[nodiscard]] static bool read( string_view environmentName, Requirement requirement, SecretText& outSecret );
        // 없음이 뜻인 토큰(관리 채널 · 운영 끝점)은 클라이언트와 함께 `SecretText::tryReadEnvironmentNonEmpty` 로 읽는다.
    };
} // namespace sw
