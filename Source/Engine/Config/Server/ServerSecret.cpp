#include "pch.h"

#include "Engine/Config/Server/ServerSecret.h"

#include "Core/Log/Logger.h"
#include "Core/Process/Process.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    bool ServerSecret::read( string_view environmentName, SecretText& outSecret )
    {
        outSecret.wipe();
        if ( environmentName.empty() )
            return true;
        // 빈 값은 정해진 값이다(비밀번호 없는 개발 DB 처럼) — 없음과 가른다. 비었는지는 쓰는 쪽이 본다.
        string     value;
        const bool bSet = Process::tryReadEnvironment( environmentName, value );
        outSecret       = SecretText( value );
        StringUtil::wipeSecret( value ); // 환경 변수를 받은 그릇 — 비밀 형식으로 옮긴 뒤 지운다
        if ( bSet == false )
        {
            // 값이 아니라 변수 이름만 적는다 — 비밀이 로그 파일 · 수집기에 남지 않게.
            SW_LOG_ERROR_ID( "Server.SecretNotSet", "Server secret environment variable '%#' is not set", string{ environmentName }.c_str() );
            return false;
        }
        return true;
    }

    bool ServerSecret::tryReadNonEmpty( string_view environmentName, SecretText& outSecret )
    {
        outSecret.wipe();
        string     value;
        const bool bSet = environmentName.empty() == false && Process::tryReadEnvironmentNonEmpty( environmentName, value );
        if ( bSet )
            outSecret = SecretText( value );
        StringUtil::wipeSecret( value );
        return bSet;
    }
} // namespace sw
