#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginSecretVault.h"

#include "Core/Memory/Memory.h"
#include "Core/Serialization/ByteReader.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"

namespace sw
{
    namespace
    {
        constexpr size_t kCipherOffset = LoginSecretVault::kNonceOffset + NetSecurityConstant::kAEADNonceSize; ///< 봉인 바이트에서 암호문이 시작하는 자리(머리 · nonce 뒤)
    } // namespace

    LoginSecretVault::LoginSecretVault()
        : _pSecurity{ nullptr }
        , _keyArray{}
    {
    }

    LoginSecretVault::~LoginSecretVault()
    {
        shutdown();
    }

    void LoginSecretVault::initialize( INetSecurityProvider* pSecurity, const uint8 ( &keys )[kKeySize] )
    {
        _pSecurity = pSecurity;
        Memory::copy( _keyArray, keys, kKeySize );
    }

    void LoginSecretVault::shutdown()
    {
        Memory::secureZero( _keyArray, sizeof( _keyArray ) );
        _pSecurity = nullptr;
    }

    bool LoginSecretVault::seal( string_view plain, string_view context, vector<uint8>& outSealedList ) const
    {
        if ( _pSecurity == nullptr )
            return false;
        unique_ptr<INetAEAD> aead = _pSecurity->createAEAD( NetAEADAlgorithm::AES256Gcm, _keyArray );
        if ( aead == nullptr )
            return false;
        uint8 nonces[NetSecurityConstant::kAEADNonceSize];
        if ( _pSecurity->fillRandomBytes( nonces, NetSecurityConstant::kAEADNonceSize ) == false )
            return false;
        const int32 plainSize = static_cast<int32>( plain.size() );
        outSealedList.clear();
        kFormat.write( outSealedList );
        outSealedList.resize( kCipherOffset + static_cast<size_t>( plainSize ) + NetSecurityConstant::kAEADTagSize, 0 );
        Memory::copy( outSealedList.data() + kNonceOffset, nonces, NetSecurityConstant::kAEADNonceSize );
        const bool bSealed = aead->seal( nonces, reinterpret_cast<const uint8*>( context.data() ), static_cast<int32>( context.size() ),
                                         reinterpret_cast<const uint8*>( plain.data() ), plainSize, outSealedList.data() + kCipherOffset );
        if ( bSealed == false )
            outSealedList.clear();
        return bSealed;
    }

    bool LoginSecretVault::open( const vector<uint8>& sealedList, string_view context, SecretText& outPlain ) const
    {
        outPlain.secureZero();
        if ( _pSecurity == nullptr || sealedList.size() < kCipherOffset + NetSecurityConstant::kAEADTagSize )
            return false;
        ByteReader reader{ sealedList.data(), sealedList.size() };
        if ( kFormat.check( reader ).has_value() == false )
            return false;
        unique_ptr<INetAEAD> aead = _pSecurity->createAEAD( NetAEADAlgorithm::AES256Gcm, _keyArray );
        if ( aead == nullptr )
            return false;
        const int32   cipherSize = static_cast<int32>( sealedList.size() - kCipherOffset );
        vector<uint8> plains( static_cast<size_t>( cipherSize - NetSecurityConstant::kAEADTagSize ), 0 );
        const bool    bOpened = aead->open( sealedList.data() + kNonceOffset, reinterpret_cast<const uint8*>( context.data() ), static_cast<int32>( context.size() ), sealedList.data() + kCipherOffset,
                                            cipherSize, plains.data() );
        if ( bOpened )
            outPlain = SecretText( string_view( reinterpret_cast<const utf8*>( plains.data() ), plains.size() ) );
        Memory::secureZero( plains.data(), plains.size() ); // 태그가 틀려도 복호기는 평문을 먼저 썼을 수 있다
        return bOpened;
    }
} // namespace sw
