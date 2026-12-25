#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountGMLogin.h"

#include "Core/String/StringUtil.h"

namespace sw
{
    AccountGMLogin::AccountGMLogin()
        : _account{}
        , _loginName{}
        , _password{}
        , _failureText{}
        , _state{ AccountGMLoginState::Idle }
        , _bAttached{ SW_FALSE }
    {
    }

    bool AccountGMLogin::attach( OnlineServiceClient& client, const AccountClientInfo& info )
    {
        if ( _bAttached )
            return true;
        _account.initialize( &client, info );
        if ( client.registerClientService( &_account ) == false )
        {
            SW_LOG_ERROR_ID( "AccountGMLogin.AccountClientCouldNot", "The account client could not be registered (method range already taken)" );
            return false;
        }
        _bAttached = SW_TRUE;
        return true;
    }

    bool AccountGMLogin::setCredentials( string_view loginName, const SecretText& password )
    {
        if ( loginName.empty() || password.empty() )
        {
            SW_LOG_ERROR_ID( "AccountGMLogin.GMLoginNeedsBoth", "A GM login needs both an account name and a password" );
            return false;
        }
        _loginName = string( loginName );
        _password  = password;
        _failureText.clear();
        _account.setToken( LoginSessionToken{} ); // 앞 계정의 토큰이 남으면 새 계정으로 로그인하지 않고 앞 계정으로 재접속한다
        _state = AccountGMLoginState::Idle;
        return true;
    }

    void AccountGMLogin::onReady( OnlineServiceClient& /*client*/ )
    {
        // 계정 클라이언트가 attach 에서 받은 서비스 클라이언트로 보낸다
        const bool bShouldLogIn = _bAttached && _state == AccountGMLoginState::Idle && _loginName.empty() == false && _account.getToken().isEmpty();
        if ( bShouldLogIn == false )
            return; // 토큰이 있으면 다시 연결된 것이고, 재접속은 계정 클라이언트가 스스로 한다
        _state = AccountGMLoginState::LoggingIn;
        (void)_account.login( _loginName, _password ); // 결과는 update 가 응답으로 읽는다
    }

    void AccountGMLogin::update()
    {
        if ( _bAttached == false )
            return;
        vector<AccountClientReply> listReply;
        (void)_account.pollReplies( listReply );
        if ( _state == AccountGMLoginState::Idle )
            return; // 아직 보내지 않았다 — 앞 로그인의 늦은 답이거나 연결을 닫으며 온 취소 답이다
        for ( const AccountClientReply& reply : listReply )
        {
            const bool bLoginReply = reply._operation == AccountMethodID::Login || reply._operation == AccountMethodID::Resume;
            if ( bLoginReply == false )
                continue;
            _password.secureZero(); // 응답이 왔으면 비밀번호는 더 쓰지 않는다
            if ( reply.isOk() )
            {
                _state = AccountGMLoginState::LoggedIn;
                _failureText.clear();
                continue;
            }
            _state       = AccountGMLoginState::Failed;
            _failureText = "login refused: ";
            _failureText += reply.describeFailure();
        }
    }
} // namespace sw
