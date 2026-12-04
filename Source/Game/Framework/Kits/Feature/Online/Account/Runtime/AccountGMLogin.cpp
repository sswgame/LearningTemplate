#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountGMLogin.h"

#include "Core/String/StringBuilder.h"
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

    bool AccountGMLogin::setCredentials( string_view loginName, string_view password )
    {
        if ( loginName.empty() || password.empty() )
        {
            SW_LOG_ERROR_ID( "AccountGMLogin.GMLoginNeedsBoth", "A GM login needs both an account name and a password" );
            return false;
        }
        _loginName = string( loginName );
        _password  = string( password );
        _failureText.clear();
        _state = AccountGMLoginState::Idle;
        return true;
    }

    void AccountGMLogin::onReady( OnlineServiceClient& client )
    {
        (void)client; // 계정 클라이언트가 attach 에서 받은 서비스 클라이언트로 보낸다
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
        for ( const AccountClientReply& reply : listReply )
        {
            const bool bLoginReply = reply._operation == AccountMethodName::Login || reply._operation == AccountMethodName::Resume;
            if ( bLoginReply == false )
                continue;
            StringUtil::wipeSecret( _password ); // 응답이 왔으면 비밀번호는 더 쓰지 않는다
            if ( reply._errorCode == 0 && reply._result == LoginResult::Ok )
            {
                _state = AccountGMLoginState::LoggedIn;
                _failureText.clear();
                continue;
            }
            _state = AccountGMLoginState::Failed;
            StringBuilder<constant::buffer::kMax256> failureTextBuilder;
            failureTextBuilder.appendFormat( "login refused: error %#, result %#", static_cast<int32>( reply._errorCode ), static_cast<int32>( reply._result._result ) );
            _failureText = string( failureTextBuilder.view() );
        }
    }
} // namespace sw
