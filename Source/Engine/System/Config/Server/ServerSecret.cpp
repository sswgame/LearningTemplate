#include "pch.h"

#include "Engine/System/Config/Server/ServerSecret.h"

#include "Core/Base/ReadResult.h"
#include "Core/Log/Logger.h"

#include "Engine/Data/Serialization/Serializer/SecretText.h"

namespace sw
{
    bool ServerSecret::read( string_view environmentName, Requirement requirement, SecretText& outSecret )
    {
        outSecret.secureZero();
        const bool bRequired = requirement == Requirement::Required;
        if ( environmentName.empty() )
            return bRequired == false;
        // 빈 값은 정해진 값이다(비밀번호 없는 개발 DB 처럼). 없음과 가르고, 꼭 있어야 하는 비밀만 빈 값을 거절한다.
        if ( SecretText::tryReadEnvironment( environmentName, outSecret ) == false )
        {
            // 값이 아니라 변수 이름만 적는다 — 비밀이 로그 파일 · 수집기에 남지 않게.
            SW_LOG_ERROR_ID( "Server.SecretNotSet", "Server secret environment variable '%#' is not set", string{ environmentName }.c_str() );
            return false;
        }
        return bRequired == false || outSecret.empty() == false;
    }
} // namespace sw
