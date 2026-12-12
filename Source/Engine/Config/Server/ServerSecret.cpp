#include "pch.h"

#include "Engine/Config/Server/ServerSecret.h"

#include "Core/Log/Logger.h"

#include "Engine/Serialization/Serializer/SecretText.h"

namespace sw
{
    bool ServerSecret::read( string_view environmentName, SecretText& outSecret )
    {
        outSecret.secureZero();
        if ( environmentName.empty() )
            return true;
        // 빈 값은 정해진 값이다(비밀번호 없는 개발 DB 처럼). 없음과 가르고, 비었는지는 쓰는 쪽이 본다.
        if ( SecretText::tryReadEnvironment( environmentName, outSecret ) == false )
        {
            // 값이 아니라 변수 이름만 적는다 — 비밀이 로그 파일 · 수집기에 남지 않게.
            SW_LOG_ERROR_ID( "Server.SecretNotSet", "Server secret environment variable '%#' is not set", string{ environmentName }.c_str() );
            return false;
        }
        return true;
    }
} // namespace sw
