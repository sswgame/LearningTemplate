/**
 * @file FakeNetSecurityProvider.h
 * @brief 온라인 키트 테스트가 함께 쓰는 가짜 보안 제공자입니다. 키가 없어도 서명 · 사슬 확인 규칙을 가짜 답으로 볼 수 있게 합니다(`OnlineHostTestUtil.h` 와 같은 자리).
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Hash/HashUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Network/Security/INetSecurityProvider.h"

namespace sw::test
{
    /**
     * @brief 키 · nonce · AAD · 암호문을 FNV-1a 로 섞은 값을 태그로 쓰는 가짜 AEAD 입니다. 평문은 키 첫 바이트와 XOR 합니다.
     * @details 암호가 아니다 — 봉인 형식 · 문맥(AAD) · 변조 거절 규칙을 키 없이 보는 용도이다. 키나 AAD 나 nonce 나 암호문이 하나라도 다르면 열리지 않는다.
     */
    class FakeAEAD final : public INetAEAD
    {
    public:
        explicit FakeAEAD( const uint8* pKey ) { Memory::copy( _arrKey, pKey, sizeof( _arrKey ) ); }

        [[nodiscard]] bool seal( const uint8* pNonce, const uint8* pAad, int32 aadSize, const uint8* pPlain, int32 plainSize, uint8* pOut ) override
        {
            for ( int32 index = 0; index < plainSize; ++index )
            {
                pOut[index] = static_cast<uint8>( pPlain[index] ^ _arrKey[0] );
            }
            computeTag( pNonce, pAad, aadSize, pOut, plainSize, pOut + plainSize );
            return true;
        }

        [[nodiscard]] bool open( const uint8* pNonce, const uint8* pAad, int32 aadSize, const uint8* pCipher, int32 cipherSize, uint8* pOut ) override
        {
            const int32 plainSize = cipherSize - NetSecurityConstant::kAEADTagSize;
            if ( plainSize < 0 )
                return false;
            uint8 arrTag[NetSecurityConstant::kAEADTagSize];
            computeTag( pNonce, pAad, aadSize, pCipher, plainSize, arrTag );
            for ( int32 index = 0; index < NetSecurityConstant::kAEADTagSize; ++index )
            {
                if ( arrTag[index] != pCipher[plainSize + index] )
                    return false;
            }
            for ( int32 index = 0; index < plainSize; ++index )
            {
                pOut[index] = static_cast<uint8>( pCipher[index] ^ _arrKey[0] );
            }
            return true;
        }

        static void mix( uint64& inoutHash, const uint8* pData, int32 size )
        {
            for ( int32 index = 0; index < size; ++index )
            {
                inoutHash = HashUtil::fnvStep64( inoutHash, pData[index] );
            }
        }

    private:
        void computeTag( const uint8* pNonce, const uint8* pAad, int32 aadSize, const uint8* pCipher, int32 cipherSize, uint8* pOutTag ) const
        {
            uint64 hash = HashUtil::kFNVOffset64;
            mix( hash, _arrKey, static_cast<int32>( sizeof( _arrKey ) ) );
            mix( hash, pNonce, NetSecurityConstant::kAEADNonceSize );
            mix( hash, pAad, aadSize );
            mix( hash, pCipher, cipherSize );
            for ( int32 index = 0; index < NetSecurityConstant::kAEADTagSize; ++index )
            {
                hash           = HashUtil::fnvStep64( hash, static_cast<uint64>( index ) );
                pOutTag[index] = static_cast<uint8>( hash >> 56 );
            }
        }

    private:
        uint8 _arrKey[NetSecurityConstant::kAEADKeySize]{};
    };
} // namespace sw::test

namespace sw::test
{
    /**
     * @brief 서명 쪽을 답하는 가짜 제공자입니다. 사슬 확인은 `_bChainOk`, 서명 만들기는 `_bSignOk` 를 따르고 서명 확인은 늘 맞다.
     * @details 난수(`_bRandomOk`, 셈 값으로 채운다), AEAD(`_bAEADOk`, `FakeAEAD`), SHA-256(`_bHashOk`, `computeFakeDigest`), 키 교환(`_bKeyExchangeOk`),
     *          HKDF(`_bDeriveOk`, `deriveFakeKey`)는 켠 테스트만 쓴다. 기본은 실패라 쓰지 않는 테스트의 길이 바뀌지 않는다.
     *          Core · Engine 단위 테스트는 OpenSSL(GameFramework)을 링크하지 못해 이 가짜 하나를 함께 쓴다.
     */
    class FakeNetSecurityProvider final : public INetSecurityProvider
    {
    public:
        uint8 _bChainOk{ SW_TRUE };
        uint8 _bSignOk{ SW_TRUE };
        uint8 _bRandomOk{ SW_FALSE };
        uint8 _bAEADOk{ SW_FALSE };
        uint8 _bHashOk{ SW_FALSE };        ///< 참이면 computeSHA256 이 가짜 요약(`computeFakeDigest`)을 준다
        uint8 _bKeyExchangeOk{ SW_FALSE }; ///< 참이면 가짜 X25519 다. 공개 키 = 비밀 키, 공유 비밀 = 둘의 XOR 이라 양쪽이 같은 값을 얻는다
        uint8 _bDeriveOk{ SW_FALSE };      ///< 참이면 HKDF 가 입력을 `_lastDerive*` 에 적고 섞은 값(`deriveFakeKey`)을 준다
        uint8 _nextRandomByte{ 1 };        ///< 난수 대신 채우는 셈 값이다. 부를 때마다 이어지므로 nonce 가 겹치지 않는다
        int32 _keyPairCount{ 0 };          ///< 만든 키 쌍 수. 키 쌍마다 비밀 키가 다르다

        vector<uint8> _lastDeriveSecret{};
        vector<uint8> _lastDeriveSalt{};
        vector<uint8> _lastDeriveInfo{};

        const utf8* getName() const override { return "FakeNetSecurity"; }
        bool        fillRandomBytes( uint8* pOut, int32 size ) override
        {
            if ( _bRandomOk == SW_FALSE )
                return false;
            for ( int32 index = 0; index < size; ++index )
            {
                pOut[index] = _nextRandomByte++;
            }
            return true;
        }
        bool makeX25519KeyPair( NetX25519KeyPair& outKeyPair ) override
        {
            if ( _bKeyExchangeOk == SW_FALSE )
                return false;
            ++_keyPairCount;
            for ( int32 index = 0; index < NetSecurityConstant::kX25519KeySize; ++index )
            {
                outKeyPair._arrPrivateKey[index] = static_cast<uint8>( _keyPairCount * 37 + index );
                outKeyPair._arrPublicKey[index]  = outKeyPair._arrPrivateKey[index];
            }
            return true;
        }
        bool computeX25519SharedSecret( const uint8* pPrivateKey, const uint8* pPeerPublicKey, uint8* pOutSecret ) override
        {
            if ( _bKeyExchangeOk == SW_FALSE )
                return false;
            for ( int32 index = 0; index < NetSecurityConstant::kX25519KeySize; ++index )
            {
                pOutSecret[index] = static_cast<uint8>( pPrivateKey[index] ^ pPeerPublicKey[index] );
            }
            return true;
        }
        bool computeHKDFSHA256( const uint8* pSecret, int32 secretSize, const uint8* pSalt, int32 saltSize, const uint8* pInfo, int32 infoSize, uint8* pOut, int32 outSize ) override
        {
            if ( _bDeriveOk == SW_FALSE )
                return false;
            _lastDeriveSecret.assign( pSecret, pSecret + secretSize );
            _lastDeriveSalt.assign( pSalt, pSalt + saltSize );
            _lastDeriveInfo.assign( pInfo, pInfo + infoSize );
            deriveFakeKey( pSecret, secretSize, pSalt, saltSize, pInfo, infoSize, pOut, outSize );
            return true;
        }

        /** @brief 가짜 HKDF(`_bDeriveOk` 일 때 쓰는 값)입니다. 비밀 · 소금 · 정보를 FNV-1a 로 섞어 편다. 입력이 하나라도 다르면 출력이 다르다. */
        static void deriveFakeKey( const uint8* pSecret, int32 secretSize, const uint8* pSalt, int32 saltSize, const uint8* pInfo, int32 infoSize, uint8* pOut,
                                   int32 outSize )
        {
            uint64 hash = HashUtil::kFNVOffset64;
            FakeAEAD::mix( hash, pSecret, secretSize );
            FakeAEAD::mix( hash, pSalt, saltSize );
            FakeAEAD::mix( hash, pInfo, infoSize );
            for ( int32 index = 0; index < outSize; ++index )
            {
                hash        = HashUtil::fnvStep64( hash, static_cast<uint64>( index ) );
                pOut[index] = static_cast<uint8>( hash >> 56 );
            }
        }
        bool computePasswordHash( const uint8* pPassword, int32 passwordSize, const uint8* pSalt, int32 saltSize, const NetPasswordHashParams& params, uint8* pOut, int32 outSize ) override
        {
            (void)pPassword;
            (void)passwordSize;
            (void)pSalt;
            (void)saltSize;
            (void)params;
            (void)pOut;
            (void)outSize;
            return false;
        }
        unique_ptr<INetAEAD> createAEAD( NetAEADAlgorithm algorithm, const uint8* pKey ) override
        {
            (void)algorithm;
            if ( _bAEADOk == SW_FALSE )
                return nullptr;
            return make_unique<FakeAEAD>( pKey );
        }
        expected<unique_ptr<ITLSContext>> createTLSContext( const TLSContextConfig& settings ) override
        {
            (void)settings;
            return unexpected( Error{ ErrorKind::Unsupported, "not supported" } );
        }
        bool createSelfSignedCertificate( string_view commonName, int32 validDays, string& outCertificatePem, string& outPrivateKeyPem ) override
        {
            (void)commonName;
            (void)validDays;
            (void)outCertificatePem;
            (void)outPrivateKeyPem;
            return false;
        }
        bool computeCertificateSHA256( const string& certificatePem, string& outHex ) override
        {
            (void)certificatePem;
            (void)outHex;
            return false;
        }
        bool computeSHA256( const uint8* pData, int32 dataSize, uint8* pOutDigest ) override
        {
            if ( _bHashOk == SW_FALSE )
                return false;
            computeFakeDigest( pData, dataSize, pOutDigest );
            return true;
        }

        /** @brief 가짜 SHA-256(`_bHashOk` 일 때 `computeSHA256` 이 쓰는 값) — 입력을 FNV-1a 로 섞어 32 바이트로 편다. 테스트가 기대값을 같은 식으로 만든다. */
        static void computeFakeDigest( const uint8* pData, int32 dataSize, uint8* pOutDigest )
        {
            uint64 hash = HashUtil::kFNVOffset64;
            for ( int32 index = 0; index < dataSize; ++index )
            {
                hash = HashUtil::fnvStep64( hash, pData[index] );
            }
            for ( int32 index = 0; index < NetSecurityConstant::kSHA256Size; ++index )
            {
                hash              = HashUtil::fnvStep64( hash, static_cast<uint64>( index ) );
                pOutDigest[index] = static_cast<uint8>( hash >> 56 );
            }
        }
        bool verifySignature( const NetPublicKey& publicKey, const uint8* pData, int32 dataSize, const uint8* pSignature, int32 signatureSize ) override
        {
            (void)publicKey;
            (void)pData;
            (void)dataSize;
            (void)pSignature;
            (void)signatureSize;
            return true;
        }
        bool createSigningKeyPair( NetSignatureAlgorithm algorithm, string& outPrivateKeyPem, NetPublicKey& outPublicKey ) override
        {
            (void)algorithm;
            (void)outPrivateKeyPem;
            (void)outPublicKey;
            return false;
        }
        bool signData( NetSignatureAlgorithm algorithm, string_view privateKeyPem, const uint8* pData, int32 dataSize, vector<uint8>& outSignatureBytes ) override
        {
            (void)algorithm;
            (void)privateKeyPem;
            (void)pData;
            (void)dataSize;
            outSignatureBytes.assign( 1, uint8( 's' ) );
            return _bSignOk == SW_TRUE;
        }
        bool verifyCertificateChain( const vector<vector<uint8>>& listChainDer, const string& trustedRootsPem, int64 unixSeconds, string_view leafRequiredOid, string_view issuerRequiredOid,
                                     NetPublicKey& outLeafPublicKey ) override
        {
            (void)listChainDer;
            (void)trustedRootsPem;
            (void)unixSeconds;
            (void)leafRequiredOid;
            (void)issuerRequiredOid;
            outLeafPublicKey            = NetPublicKey{};
            outLeafPublicKey._algorithm = NetSignatureAlgorithm::EcdsaP256Sha256;
            return _bChainOk == SW_TRUE;
        }
    };
} // namespace sw::test
