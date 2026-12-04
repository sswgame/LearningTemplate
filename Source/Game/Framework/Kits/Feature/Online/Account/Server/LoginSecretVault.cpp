#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginSecretVault.h"

#include "Core/Memory/Memory.h"
#include "Core/Serialization/ByteReader.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"

namespace sw
{
    LoginSecretVault::LoginSecretVault()
        : _pSecurity{ nullptr }
        , _arrKey{}
    {
    }

    LoginSecretVault::~LoginSecretVault()
    {
        shutdown();
    }

    void LoginSecretVault::initialize( INetSecurityProvider* pSecurity, const uint8 ( &arrKey )[kKeySize] )
    {
        _pSecurity = pSecurity;
        Memory::copy( _arrKey, arrKey, kKeySize );
    }

    void LoginSecretVault::shutdown()
    {
        Memory::secureZero( _arrKey, sizeof( _arrKey ) );
        _pSecurity = nullptr;
    }

    bool LoginSecretVault::seal( string_view plain, string_view context, vector<uint8>& outListSealed ) const
    {
        if ( _pSecurity == nullptr )
            return false;
        unique_ptr<INetAEAD> aead = _pSecurity->createAEAD( NetAEADAlgorithm::AES256Gcm, _arrKey );
        if ( aead == nullptr )
            return false;
        uint8 arrNonce[NetSecurityConstant::kAEADNonceSize];
        if ( _pSecurity->fillRandomBytes( arrNonce, NetSecurityConstant::kAEADNonceSize ) == false )
            return false;
        const int32 plainSize = static_cast<int32>( plain.size() );
        outListSealed.clear();
        kFormat.write( outListSealed );
        outListSealed.resize( kNonceOffset + NetSecurityConstant::kAEADNonceSize + static_cast<size_t>( plainSize ) + NetSecurityConstant::kAEADTagSize, 0 );
        Memory::copy( outListSealed.data() + kNonceOffset, arrNonce, NetSecurityConstant::kAEADNonceSize );
        const bool bSealed = aead->seal( arrNonce, reinterpret_cast<const uint8*>( context.data() ), static_cast<int32>( context.size() ),
                                         reinterpret_cast<const uint8*>( plain.data() ), plainSize, outListSealed.data() + kNonceOffset + NetSecurityConstant::kAEADNonceSize );
        if ( bSealed == false )
            outListSealed.clear();
        return bSealed;
    }

    bool LoginSecretVault::open( const vector<uint8>& listSealed, string_view context, SecretText& outPlain ) const
    {
        outPlain.secureZero();
        constexpr size_t kHeaderSize = kNonceOffset + NetSecurityConstant::kAEADNonceSize;
        if ( _pSecurity == nullptr || listSealed.size() < kHeaderSize + NetSecurityConstant::kAEADTagSize )
            return false;
        ByteReader reader{ listSealed.data(), listSealed.size() };
        if ( kFormat.check( reader ).has_value() == false )
            return false;
        unique_ptr<INetAEAD> aead = _pSecurity->createAEAD( NetAEADAlgorithm::AES256Gcm, _arrKey );
        if ( aead == nullptr )
            return false;
        const int32   cipherSize = static_cast<int32>( listSealed.size() - kHeaderSize );
        vector<uint8> listPlain( static_cast<size_t>( cipherSize - NetSecurityConstant::kAEADTagSize ), 0 );
        const bool    bOpened = aead->open( listSealed.data() + kNonceOffset, reinterpret_cast<const uint8*>( context.data() ), static_cast<int32>( context.size() ), listSealed.data() + kHeaderSize,
                                            cipherSize, listPlain.data() );
        if ( bOpened )
            outPlain = SecretText( string_view( reinterpret_cast<const utf8*>( listPlain.data() ), listPlain.size() ) );
        Memory::secureZero( listPlain.data(), listPlain.size() ); // 태그가 틀려도 복호기는 평문을 먼저 썼을 수 있다
        return bOpened;
    }
} // namespace sw
