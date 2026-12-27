#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginTicketAuthority.h"

#include "Core/Base/CharUtil.h"
#include "Core/Base/ReadResult.h"
#include "Core/Hash/Hash.h"
#include "Core/Hash/SecureUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/String/StringUtil.h"

#include "Engine/System/Config/Server/ServerSecret.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/AccountDevExtension.h"
#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginLogicDesc.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include "Foundation/Network/DevOnlineExtension.h"

namespace sw
{
    namespace
    {
        struct LoginTicketAuthorityInternal
        {
            static constexpr int32 kExpiryOffset     = 16; ///< 입장권 본문의 칸 자리
            static constexpr int32 kServerHashOffset = 24;

            static constexpr utf8  kTagLabel[]    = "sw-ticket-tag-v1";
            static constexpr utf8  kSecretLabel[] = "sw-ticket-secret-v1";
            static constexpr int32 kLabelCapacity = 32;
            static constexpr int32 kNonceOffset   = 32;
            static constexpr int32 kNonceSize     = 16;

            /** @brief 서버 id 는 `hashed_string` 규칙대로 대소문자를 구분하지 않습니다. */
            static uint64 computeServerHash( const hashed_string& serverID ) { return Hash::compute( serverID.c_str(), serverID.size(), TextCase::IgnoreCase ); }

            /** @brief 정보를 라벨 뒤에 본문을 붙인 값으로 하여 키를 쓰는 해시를 계산합니다. */
            static bool tryComputeLabeledHash( ILoginCrypto& crypto, const uint8* pMasterKey, int32 masterKeySize, const utf8* pLabel, int32 labelSize, const uint8* pBody,
                                               uint8* pOut, int32 outSize )
            {
                uint8 arrInfo[kLabelCapacity + NetGameTicket::kBodySize];
                Memory::copy( arrInfo, pLabel, static_cast<size_t>( labelSize ) );
                Memory::copy( arrInfo + labelSize, pBody, NetGameTicket::kBodySize );
                return crypto.tryComputeKeyedHash( pMasterKey, masterKeySize, arrInfo, labelSize + NetGameTicket::kBodySize, pOut, outSize );
            }
        };
    } // namespace

    LoginTicketAuthority::LoginTicketAuthority()
        : _pCrypto{ nullptr }
        , _arrMasterKey{}
    {
    }

    void LoginTicketAuthority::initialize( ILoginCrypto* pCrypto, const uint8 ( &arrMasterKey )[kMasterKeySize] )
    {
        _pCrypto = pCrypto;
        Memory::copy( _arrMasterKey, arrMasterKey, kMasterKeySize );
    }

    void LoginTicketAuthority::shutdown()
    {
        _pCrypto = nullptr;
        Memory::secureZero( _arrMasterKey, kMasterKeySize );
    }

    bool LoginTicketAuthority::issueTicket( uint64 accountID, uint64 sessionID, const hashed_string& serverID, UnixMilliseconds expiresAt, NetGameTicket& outTicket ) const
    {
        if ( _pCrypto == nullptr )
            return false;
        NetGameTicket ticket;
        uint8*        pBody = ticket._arrToken;
        ByteOrderCodec::writeUint64( pBody + 0, accountID );
        ByteOrderCodec::writeUint64( pBody + 8, sessionID );
        ByteOrderCodec::writeUint64( pBody + LoginTicketAuthorityInternal::kExpiryOffset, static_cast<uint64>( expiresAt.count() ) );
        ByteOrderCodec::writeUint64( pBody + LoginTicketAuthorityInternal::kServerHashOffset, LoginTicketAuthorityInternal::computeServerHash( serverID ) );
        if ( _pCrypto->fillRandom( pBody + LoginTicketAuthorityInternal::kNonceOffset, LoginTicketAuthorityInternal::kNonceSize ) == false )
            return false;
        uint8 arrTag[NetGameTicket::kTagSize];
        if ( tryComputeTag( pBody, arrTag ) == false || tryComputeSecret( pBody, ticket._secret.reveal() ) == false )
            return false;
        Memory::copy( pBody + NetGameTicket::kBodySize, arrTag, NetGameTicket::kTagSize );
        ticket._expiresAt = expiresAt;
        outTicket         = ticket;
        return true;
    }

    bool LoginTicketAuthority::verifyTicket( const uint8* pToken, int32 tokenSize, const hashed_string& serverID, UnixMilliseconds now, NetGameTicketClaim& outClaim ) const
    {
        const bool bInvalidTicketInput = _pCrypto == nullptr || pToken == nullptr || tokenSize != NetGameTicket::kTokenSize;
        if ( bInvalidTicketInput )
            return false;
        uint8 arrTag[NetGameTicket::kTagSize];
        if ( tryComputeTag( pToken, arrTag ) == false )
            return false;
        if ( SecureUtil::equalsConstantTime( arrTag, pToken + NetGameTicket::kBodySize, NetGameTicket::kTagSize ) == false )
            return false;
        // 본문은 계정 id · 세션 id · 만료 시각 · 서버 해시(각 uint64)다. 길이는 위에서 kTokenSize 로 맞췄다.
        ByteReader             body( pToken, static_cast<size_t>( tokenSize ) );
        const uint64           accountID = body.readUint64();
        const uint64           sessionID = body.readUint64();
        const UnixMilliseconds expiresAt{ body.readInt64() };
        const uint64           serverHash = body.readUint64();
        if ( now >= expiresAt )
            return false;
        if ( serverHash != LoginTicketAuthorityInternal::computeServerHash( serverID ) )
            return false;
        NetGameTicketClaim claim;
        if ( tryComputeSecret( pToken, claim._secret.reveal() ) == false )
            return false;
        claim._accountID = accountID;
        claim._sessionID = sessionID;
        claim._expiresAt = expiresAt;
        outClaim         = claim;
        return true;
    }

    bool LoginTicketAuthority::tryComputeTag( const uint8* pBody, uint8 ( &outTag )[NetGameTicket::kTagSize] ) const
    {
        return LoginTicketAuthorityInternal::tryComputeLabeledHash( *_pCrypto, _arrMasterKey, kMasterKeySize, LoginTicketAuthorityInternal::kTagLabel,
                                                                    static_cast<int32>( sizeof( LoginTicketAuthorityInternal::kTagLabel ) - 1 ), pBody, outTag,
                                                                    NetGameTicket::kTagSize );
    }

    bool LoginTicketAuthority::tryComputeSecret( const uint8* pBody, uint8 ( &outSecret )[NetGameTicket::kSecretSize] ) const
    {
        return LoginTicketAuthorityInternal::tryComputeLabeledHash( *_pCrypto, _arrMasterKey, kMasterKeySize, LoginTicketAuthorityInternal::kSecretLabel,
                                                                    static_cast<int32>( sizeof( LoginTicketAuthorityInternal::kSecretLabel ) - 1 ), pBody, outSecret,
                                                                    NetGameTicket::kSecretSize );
    }

    bool LoginTicketAuthority::parseMasterKeyHex( string_view text, uint8 ( &outArrKey )[kMasterKeySize] )
    {
        // 사본 없이 글자에서 바로 키 칸으로 옮긴다(대소문자 무관). 뒤에서 실패하면 앞 바이트가 이미 써 있으므로 반쯤 채운 키를 지운다.
        if ( CharUtil::tryParseHexBytes( StringUtil::trim( text ), outArrKey, static_cast<uint32>( kMasterKeySize ) ) )
            return true;
        Memory::secureZero( outArrKey, sizeof( outArrKey ) );
        return false;
    }

    expected<void> LoginTicketAuthority::readMasterKey( const string& environment, uint8 ( &outArrKey )[kMasterKeySize] )
    {
        if ( environment.empty() )
        {
            // 개발 키는 DevOnline 단위만 준다 — 그 단위가 없는 구성(배포)은 주 키가 반드시 있어야 한다.
            expected<const AccountDevExtension*> devExtension = DevOnlineExtension<AccountDevExtension>::getOrError();
            if ( devExtension.has_value() == false )
                return unexpected( devExtension.error().appendDetail( " - the game ticket master key is required, set the ticketKeySecretEnvironment option" ) );
            SW_LOG_WARNING_ID( "LoginTicketKey.AccountKitNoTicketKeySecretEnvironment", "Account kit: no ticketKeySecretEnvironment - using the development ticket key (DevOnline)" );
            Memory::set( outArrKey, ( *devExtension )->_devTicketKeyByte, sizeof( outArrKey ) );
            return {};
        }
        SecretText secret;
        if ( ServerSecret::read( environment, Requirement::Required, secret ) == false )
            return unexpected( Error{ ErrorType::NotFound, "the game ticket master key environment variable is not set", environment } );
        if ( parseMasterKeyHex( secret.reveal(), outArrKey ) == false )
            return unexpected( Error{ ErrorType::InvalidArgument, "the game ticket master key must be 64 hexadecimal digits (32 bytes)" } );
        return {};
    }
} // namespace sw
