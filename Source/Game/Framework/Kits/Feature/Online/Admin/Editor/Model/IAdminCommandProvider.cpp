#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Admin/Editor/Model/IAdminCommandProvider.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Runtime/Online/Service/OnlineMethodDesc.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

namespace sw::editor
{
    namespace
    {
        struct IAdminCommandProviderInternal
        {
            static constexpr int64 kSeedPlayerGold = 100;
            /** @brief 메모리 제공자의 제재 등급 표입니다. 서버는 키트 설정에서 읽는다. */
            static constexpr AdminSanctionRoleTable kSanctionRole = EnumArray<ServiceSanctionType, AdminRole>::makeKeyed( {
                {ServiceSanctionType::ChatMute,  AdminRole::Support},
                { ServiceSanctionType::Suspend, AdminRole::Operator},
                {     ServiceSanctionType::Ban,    AdminRole::Super},
                {ServiceSanctionType::MatchBan, AdminRole::Operator},
            } );

            static void deliver( const AdminClient::ReplyDelegate& onReply, uint16 method, const NetIdempotencyKey& key, uint16 errorCode, const AdminReply& reply )
            {
                if ( onReply.isBound() == false )
                    return;
                AdminClient::Reply clientReply;
                clientReply._reply          = reply;
                clientReply._idempotencyKey = key;
                clientReply._requestID      = 0;
                clientReply._method         = method;
                clientReply._errorCode      = errorCode;
                onReply( clientReply );
            }

            /** @brief 서버 감사 기록의 주체 모양(`acct.<16진>/…`)입니다. 패널의 감사 열람이 같은 접두어로 거릅니다. */
            static string makeAccountSubject( AccountID accountID )
            {
                StringBuilder<constant::buffer::kMax64> text;
                text.appendFormat( "acct.%#/admin", ServiceKeyUtil::makeHex64( accountID ) );
                return text.toString();
            }

            static LedgerBalance* findBalance( vector<LedgerBalance>& inoutListBalance, string_view assetID )
            {
                return VectorUtil::findIf( inoutListBalance, [&]( LedgerBalance& balance )
                { return balance._assetID.getText() == assetID; } );
            }
        };
    } // namespace

    AdminClientProvider::AdminClientProvider()
        : _pClient{ nullptr }
    {
    }

    void AdminClientProvider::link( AdminClient* pClient )
    {
        _pClient = pClient;
    }

    void AdminClientProvider::sendCommand( uint16 method, const AdminRequest& request, const NetIdempotencyKey& key, AdminClient::ReplyDelegate onReply )
    {
        if ( _pClient == nullptr )
        {
            IAdminCommandProviderInternal::deliver( onReply, method, key, OnlineError::kUnavailable, AdminReply{} );
            return;
        }
        (void)_pClient->sendCommand( method, request, key, onReply ); // 요청 번호는 응답 콜백이 받는다
    }

    FakeAdminProvider::FakeAdminProvider( UnixMilliseconds now )
        : _listAccount{}
        , _listAudit{}
        , _listRecorded{}
        , _now{ now }
        , _actingRole{ AdminRole::Operator }
        , _sanctionRole{ IAdminCommandProviderInternal::kSanctionRole }
    {
        FakeAdminAccount playerOne;
        playerOne._accountID   = kSeedPlayerID;
        playerOne._displayName = "Player One";
        LedgerBalance gold;
        gold._assetID = *LedgerAssetID::tryParse( "cur.gold" );
        gold._amount  = IAdminCommandProviderInternal::kSeedPlayerGold;
        gold._version = 1;
        playerOne._listBalance.push_back( gold );
        _listAccount.push_back( std::move( playerOne ) );

        FakeAdminAccount playerTwo;
        playerTwo._accountID   = kSeedOtherID;
        playerTwo._displayName = "Player Two";
        _listAccount.push_back( std::move( playerTwo ) );
    }

    const FakeAdminAccount* FakeAdminProvider::findAccount( AccountID accountID ) const
    {
        return VectorUtil::findBy<&FakeAdminAccount::_accountID>( _listAccount, accountID );
    }

    FakeAdminAccount* FakeAdminProvider::findMutableAccount( AccountID accountID )
    {
        return VectorUtil::findBy<&FakeAdminAccount::_accountID>( _listAccount, accountID );
    }

    void FakeAdminProvider::sendCommand( uint16 method, const AdminRequest& request, const NetIdempotencyKey& key, AdminClient::ReplyDelegate onReply )
    {
        const bool              bMutating = AdminProtocol::Table::needsIdempotencyKey( method );
        const NetIdempotencyKey usedKey   = bMutating && key.isValid() == false ? NetIdempotencyKey::create() : key;
        AdminReply              reply;
        const RecordedReply*    pRecorded = bMutating ? VectorUtil::findBy<&RecordedReply::_key>( _listRecorded, usedKey ) : nullptr;
        if ( pRecorded != nullptr )
        {
            reply            = pRecorded->_reply;
            reply._bReplayed = SW_TRUE;
            IAdminCommandProviderInternal::deliver( onReply, method, usedKey, OnlineError::kOk, reply );
            return;
        }

        const AdminServiceResult result = execute( method, request, reply );
        reply._result                   = result._result;
        reply._targetAccountID          = request._accountID;
        if ( bMutating && result == AdminResult::Ok )
        {
            RecordedReply recorded;
            recorded._key   = usedKey;
            recorded._reply = reply;
            _listRecorded.push_back( std::move( recorded ) );
        }
        IAdminCommandProviderInternal::deliver( onReply, method, usedKey, result._errorCode, result.isFailed() ? AdminReply{} : reply ); // 서버와 같이 공통 범주는 오류 코드로만 간다
    }

    AdminServiceResult FakeAdminProvider::execute( uint16 method, const AdminRequest& request, AdminReply& outReply )
    {
        const AdminRole required = AdminProtocol::getRequiredRole( method, request._sanctionType, _sanctionRole );
        if ( AdminProtocol::isRoleAllowed( _actingRole, required ) == false )
            return AdminServiceResult::fail( OnlineError::kForbidden );
        if ( AdminProtocol::Table::needsIdempotencyKey( method ) && AdminProtocol::isMemoValid( request._memo ) == false )
            return AdminServiceResult::fail( OnlineError::kInvalidRequest ); // 상태를 바꾸는 명령은 메모(처리 근거)가 필수다
        if ( method == AdminProtocol::Table::getIDOf<AdminLookupAccountMethod>() )
            return executeLookup( request, outReply );
        if ( method == AdminProtocol::Table::getIDOf<AdminAdjustAssetMethod>() )
            return executeAdjust( request, outReply );
        if ( method == AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>() )
            return executeSanction( request, outReply );
        if ( method == AdminProtocol::Table::getIDOf<AdminListAuditMethod>() )
            return executeListAudit( request, outReply );
        return AdminServiceResult::fail( OnlineError::kUnavailable ); // 우편, 캠페인, 권한은 서버 저장소가 필요하다
    }

    AdminServiceResult FakeAdminProvider::executeLookup( const AdminRequest& request, AdminReply& outReply ) const
    {
        const FakeAdminAccount* pFound = nullptr;
        if ( request._accountID != kInvalidAccountID )
            pFound = findAccount( request._accountID );
        else if ( request._displayName.empty() == false )
            pFound = VectorUtil::findBy<&FakeAdminAccount::_displayName>( _listAccount, request._displayName );
        if ( pFound == nullptr )
            return AdminResult::UnknownAccount;
        outReply._identity._accountID   = pFound->_accountID;
        outReply._identity._displayName = pFound->_displayName;
        outReply._listBalance           = pFound->_listBalance;
        outReply._sanction              = pFound->_sanction;
        outReply._bOnline               = SW_FALSE;
        return AdminResult::Ok;
    }

    AdminServiceResult FakeAdminProvider::executeAdjust( const AdminRequest& request, AdminReply& outReply )
    {
        FakeAdminAccount* pAccount = findMutableAccount( request._accountID );
        if ( pAccount == nullptr )
            return AdminResult::UnknownAccount;
        // 서버와 같은 규칙이다(`AdminStoreLogic`) - 예전에는 길이만 봐 서버가 거절할 자산 이름이 메모리 제공자에서는 잔액이 되었다.
        if ( LedgerAssetID::isValid( request._assetID.getText() ) == false || request._amount == 0 )
            return AdminServiceResult::fail( OnlineError::kInvalidRequest );
        // 부호를 뒤집지 않고 비교한다 - INT64_MIN 의 부호 반전은 정의되지 않은 동작이다.
        if ( request._amount > kMaxAdjustAmount || request._amount < -kMaxAdjustAmount )
            return AdminServiceResult::fail( OnlineError::kCapExceeded );

        LedgerBalance* pBalance = IAdminCommandProviderInternal::findBalance( pAccount->_listBalance, request._assetID.getText() );
        const int64    before   = pBalance != nullptr ? pBalance->_amount : 0;
        const int64    after    = before + request._amount;
        const bool     bRefund  = request._bRefund == SW_TRUE;
        if ( after < 0 && bRefund == false )
            return AdminServiceResult::fail( OnlineError::kInsufficientFunds );
        if ( after > LedgerConstant::kMaxBalance )
            return AdminServiceResult::fail( OnlineError::kCapExceeded );

        if ( pBalance == nullptr )
        {
            LedgerBalance created;
            created._assetID = request._assetID;
            pAccount->_listBalance.push_back( std::move( created ) );
            pBalance = &pAccount->_listBalance.back();
        }
        pBalance->_amount = after;
        ++pBalance->_version;

        appendAudit( "admin.adjust", request, to_string( before ), to_string( after ) );
        outReply._listBalance = pAccount->_listBalance;
        return AdminResult::Ok;
    }

    AdminServiceResult FakeAdminProvider::executeSanction( const AdminRequest& request, AdminReply& outReply )
    {
        FakeAdminAccount* pAccount = findMutableAccount( request._accountID );
        if ( pAccount == nullptr )
            return AdminResult::UnknownAccount;
        // 메모리 제공자는 범위 제재를 담지 않는다. 받아 두면 범위 요청이 전체 제재로 걸린다
        if ( request._sanctionScope.empty() == false )
            return AdminServiceResult::fail( OnlineError::kUnavailable );
        // `==` 로는 Count 너머의 값이 지나 제재 칸 밖을 읽고 썼다.
        if ( request._until.count() < 0 || static_cast<uint8>( request._sanctionType ) >= static_cast<uint8>( ServiceSanctionType::Count ) )
            return AdminServiceResult::fail( OnlineError::kInvalidRequest );

        const UnixMilliseconds before = pAccount->_sanction._arrUntilByType[request._sanctionType];
        const bool             bBan   = request._sanctionType == ServiceSanctionType::Ban && request._until != UnixMilliseconds{};
        const UnixMilliseconds after  = bBan ? ServiceSanctionState::kPermanent : request._until;

        pAccount->_sanction._arrUntilByType[request._sanctionType] = after;
        if ( request._reasonCode.empty() == false )
            pAccount->_sanction._reasonCode = request._reasonCode; // 서버와 같다 - 사유 없는 해제가 앞의 사유를 지우지 않는다
        ++pAccount->_sanction._version;

        appendAudit( "admin.sanction", request, to_string( before.count() ), to_string( after.count() ) );
        outReply._sanction = pAccount->_sanction;
        return AdminResult::Ok;
    }

    AdminServiceResult FakeAdminProvider::executeListAudit( const AdminRequest& request, AdminReply& outReply ) const
    {
        const int32 limit = 0 < request._maxCount && request._maxCount <= AdminProtocol::kMaxListCount ? request._maxCount : AdminProtocol::kMaxListCount;
        // 최근 기록이 먼저 온다.
        for ( vector<ServiceAuditEntry>::const_reverse_iterator it = _listAudit.rbegin(); it != _listAudit.rend(); ++it )
        {
            if ( static_cast<int32>( outReply._listAudit.size() ) >= limit )
                break;
            if ( request._subject.empty() == false && StringUtil::startsWith( it->_subject, request._subject ) == false )
                continue;
            outReply._listAudit.push_back( *it );
        }
        return AdminResult::Ok;
    }

    void FakeAdminProvider::appendAudit( const utf8* pAction, const AdminRequest& request, string_view before, string_view after )
    {
        ServiceAuditEntry entry;
        entry._instigator = "gm.fake";
        entry._action     = pAction;
        entry._subject    = IAdminCommandProviderInternal::makeAccountSubject( request._accountID );
        entry._before     = string( before );
        entry._after      = string( after );
        entry._memo       = request._memo;
        entry._time       = _now;
        _listAudit.push_back( std::move( entry ) );
    }
} // namespace sw::editor
