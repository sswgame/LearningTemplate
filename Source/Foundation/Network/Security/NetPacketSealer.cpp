#include "pch.h"

#include "Foundation/Network/Security/NetPacketSealer.h"

#include "Core/Base/expected.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Serialization/ByteOrderCodec.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"

#include <cstring>

namespace sw
{
    namespace
    {
        struct NetPacketSealerInternal
        {
            /** @brief 키 확인 태그의 AAD입니다. 서버가 지정한 슬롯 번호(4바이트, 리틀 엔디언)와 서버 솔트(8바이트, 리틀 엔디언)를 이었습니다. */
            static void makeKeyConfirmAad( uint32 serverIndex, uint64 serverSalt, uint8* pOutAad )
            {
                ByteOrderCodec::writeUint32( pOutAad, serverIndex );
                ByteOrderCodec::writeUint64( pOutAad + 4, serverSalt );
            }

            /** @brief 데이터 패킷과 끊기 패킷의 AAD입니다. 프로토콜 ID(4바이트, 리틀 엔디언)와 본문 헤더(종류, 연결 값, 패킷 번호)를 이었습니다. */
            static void makePacketAad( uint32 protocolID, const uint8* pBodyHead, uint8* pOutAad )
            {
                ByteOrderCodec::writeUint32( pOutAad, protocolID );
                std::memcpy( pOutAad + 4, pBodyHead, NetPacketSealer::kSecureHeadSize );
            }

            /**
             * @brief 증명 태그의 AAD를 @p pOutAad(`kMaxProofAadSize` 바이트)에 만들고 길이를 반환합니다. 토큰 길이가 범위 밖이면 비어 있습니다.
             * @details 클라이언트 솔트, 서버 솔트(챌린지 값), 클라이언트 공개 키, 토큰을 이어 붙인다. 스택 버퍼이므로 핸드셰이크마다 할당하지 않는다.
             */
            [[nodiscard]] static optional<int32> makeProofAad( uint64 clientSalt, uint64 serverSalt, const uint8* pPublicKey, const uint8* pToken, int32 tokenSize, uint8* pOutAad )
            {
                if ( tokenSize < 0 || NetSecurityConstant::kMaxTokenSize < tokenSize )
                    return nullopt;
                ByteOrderCodec::writeUint64( pOutAad, clientSalt );
                ByteOrderCodec::writeUint64( pOutAad + 8, serverSalt );
                std::memcpy( pOutAad + 16, pPublicKey, NetSecurityConstant::kX25519KeySize );
                if ( tokenSize > 0 )
                    std::memcpy( pOutAad + 16 + NetSecurityConstant::kX25519KeySize, pToken, static_cast<size_t>( tokenSize ) );
                return 16 + NetSecurityConstant::kX25519KeySize + tokenSize;
            }

            /**
             * @brief 증명 태그 = HKDF-SHA256( 증명 키, info = 라벨 ‖ 전사 ) 의 앞 16 바이트입니다. 유도한 키는 지웁니다.
             * @details 예전에는 같은 키 · 고정 nonce(0) 의 AEAD 로 봉인했다 — 같은 비밀로 태그가 두 번 나가면(시간 초과 재시도 · 창 경계의 챌린지 둘)
             *          GCM · ChaCha20-Poly1305 의 인증 키가 복원되어 위조할 수 있었다(감사 N-1). PRF 출력은 nonce 가 없어 재사용이 문제가 아니다
             *          (netcode.io connect token · Steam 티켓이 HMAC · 서명으로 묶는 자리).
             */
            [[nodiscard]] static bool computeProof( INetSecurityProvider& provider, const NetSessionSecret& secret, const uint8* pAad, int32 aadSize, uint8* pOutTag )
            {
                static constexpr char kLabel[] = "sw.net.connect-proof.v2";
                uint8                 arrProofKey[NetSecurityConstant::kAEADKeySize]{};
                uint8                 arrInfo[sizeof( kLabel ) + NetPacketSealer::kMaxProofAadSize]{};
                bool                  bComputed = NetSessionKeys::computeProofKey( provider, secret, arrProofKey );
                if ( bComputed )
                {
                    std::memcpy( arrInfo, kLabel, sizeof( kLabel ) );
                    std::memcpy( arrInfo + sizeof( kLabel ), pAad, static_cast<size_t>( aadSize ) );
                    bComputed = provider.computeHKDFSHA256( arrProofKey, static_cast<int32>( sizeof( arrProofKey ) ), nullptr, 0, arrInfo,
                                                            static_cast<int32>( sizeof( kLabel ) ) + aadSize, pOutTag, NetSecurityConstant::kAEADTagSize );
                }
                Memory::secureZero( arrProofKey, sizeof( arrProofKey ) );
                return bComputed;
            }

            /** @brief 길이가 같은 두 바이트 열을 내용과 무관한 시간에 견줍니다(태그 비교가 첫 다른 바이트에서 멈추면 시간으로 한 바이트씩 맞춰 간다). */
            [[nodiscard]] static bool isEqualConstantTime( const uint8* pLeft, const uint8* pRight, int32 size )
            {
                uint8 difference = 0;
                for ( int32 index = 0; index < size; ++index )
                {
                    difference = static_cast<uint8>( difference | ( pLeft[index] ^ pRight[index] ) );
                }
                return difference == 0;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    void NetReceiveCryptContext::secureZero()
    {
        Memory::secureZero( _arrIv, sizeof( _arrIv ) );
        _aead.reset();
        _replayWindow.reset();
    }

    NetPacketSealer::NetPacketSealer()
        : _listSealScratch{}
    {
    }

    NetPacketSealer::~NetPacketSealer() = default;

    bool NetPacketSealer::seal( NetSlotSecurity& security, uint8 typeByte, uint32 connectionToken, uint32 protocolID, NetPeerRole role, const uint8* pPlain, int32 plainSize,
                                BitWriter& outWriter )
    {
        // 예약 번호(키 확인 태그의 nonce)에 닿으면 더 오르지 않고 봉인을 거절한다 — 오르면 0 으로 감겨 nonce 를 다시 쓴다.
        if ( security._sendPacketNumber == NetSessionKeys::kKeyConfirmPacketNumber )
            return false;
        const uint64 packetNumber = security._sendPacketNumber++;
        uint8        arrHead[kSecureHeadSize]{};
        arrHead[0] = typeByte; // 종류 3비트와 0 5비트다. BitWriter 는 낮은 비트부터 쓰므로 받는 쪽의 readBits( 3 )과 peekPacketKind 이 그대로 읽는다.
        ByteOrderCodec::writeUint32( arrHead + 1, connectionToken );
        for ( int32 index = 0; index < 8; ++index )
        {
            arrHead[5 + index] = static_cast<uint8>( packetNumber >> ( 56 - index * 8 ) );
        }
        uint8 arrAad[kAadSize]{};
        NetPacketSealerInternal::makePacketAad( protocolID, arrHead, arrAad );
        uint8                   arrNonce[NetSecurityConstant::kAEADNonceSize]{};
        const NetDirectionKeys& keys = role == NetPeerRole::Server ? security._keys._serverToClient : security._keys._clientToServer;
        NetSessionKeys::makeNonce( keys._arrIv, packetNumber, arrNonce );
        _listSealScratch.resize( static_cast<size_t>( plainSize ) + NetSecurityConstant::kAEADTagSize );
        if ( security._sendAEAD->seal( arrNonce, arrAad, kAadSize, pPlain, plainSize, _listSealScratch.data() ) == false )
            return false;
        outWriter.clear();
        outWriter.writeBytes( arrHead, kSecureHeadSize );
        outWriter.writeBytes( _listSealScratch.data(), static_cast<int32>( _listSealScratch.size() ) );
        return true;
    }

    NetPacketSealer::OpenResult NetPacketSealer::open( NetReceiveCryptContext& receive, uint32 protocolID, const uint8* pBody, int32 bodySize, SecretBuffer& inoutPlainBytes )
    {
        if ( bodySize < kSecureHeadSize + NetSecurityConstant::kAEADTagSize || receive._aead == nullptr )
            return OpenResult::Malformed;
        uint64 packetNumber = 0;
        for ( int32 index = 0; index < 8; ++index )
        {
            packetNumber = ( packetNumber << 8 ) | pBody[5 + index];
        }
        // 예약 번호는 키 확인 태그가 같은 방향 nonce 로 이미 썼다 — 데이터 패킷 번호로 받지 않는다.
        if ( packetNumber == NetSessionKeys::kKeyConfirmPacketNumber || receive._replayWindow.isAcceptable( packetNumber ) == false )
            return OpenResult::Replayed;
        uint8 arrAad[kAadSize]{};
        NetPacketSealerInternal::makePacketAad( protocolID, pBody, arrAad );
        uint8 arrNonce[NetSecurityConstant::kAEADNonceSize]{};
        NetSessionKeys::makeNonce( receive._arrIv, packetNumber, arrNonce );
        const int32  cipherSize = bodySize - kSecureHeadSize;
        const size_t plainStart = inoutPlainBytes.size();
        uint8* const pPlain     = inoutPlainBytes.appendForWrite( static_cast<size_t>( cipherSize - NetSecurityConstant::kAEADTagSize ) );
        if ( receive._aead->open( arrNonce, arrAad, kAadSize, pBody + kSecureHeadSize, cipherSize, pPlain ) == false )
        {
            inoutPlainBytes.truncate( plainStart );
            return OpenResult::AuthenticationFailed;
        }
        receive._replayWindow.markReceived( packetNumber ); // 복호가 성공한 뒤에만 표시한다. 먼저 표시하면 위조 패킷이 진짜 번호를 소모시킨다.
        return OpenResult::Opened;
    }

    bool NetPacketSealer::deriveServerKeys( INetSecurityProvider& provider, NetAEADAlgorithm algorithm, const uint8* pClientPublicKey, const NetSessionSecret* pSecret,
                                            uint64 clientSalt, uint64 serverSalt, uint32 protocolID, NetSlotSecurity& outSecurity )
    {
        uint8      arrShared[NetSecurityConstant::kX25519KeySize]{};
        const bool bKeys = provider.tryMakeX25519KeyPair( outSecurity._keyPair ) &&
                           provider.computeX25519SharedSecret( outSecurity._keyPair._arrPrivateKey, pClientPublicKey, arrShared ) &&
                           NetSessionKeys::computeSessionKeys( provider, arrShared, pSecret, clientSalt, serverSalt, protocolID, outSecurity._keys );
        Memory::secureZero( arrShared, sizeof( arrShared ) );
        outSecurity._keyPair.secureZero(); // 서버는 수락을 다시 보낼 때 쓰도록 공개 키만 남긴다.
        if ( bKeys == false )
            return false;
        outSecurity._sendAEAD      = provider.createAEAD( algorithm, outSecurity._keys._serverToClient._arrKey );
        outSecurity._receive._aead = provider.createAEAD( algorithm, outSecurity._keys._clientToServer._arrKey );
        std::memcpy( outSecurity._receive._arrIv, outSecurity._keys._clientToServer._arrIv, sizeof( outSecurity._receive._arrIv ) );
        return outSecurity._sendAEAD != nullptr && outSecurity._receive._aead != nullptr;
    }

    bool NetPacketSealer::deriveClientKeys( INetSecurityProvider& provider, NetAEADAlgorithm algorithm, const uint8* pServerPublicKey, const NetSessionSecret* pSecret,
                                            uint64 clientSalt, uint64 serverSalt, uint32 protocolID, NetSlotSecurity& inoutSecurity )
    {
        uint8      arrShared[NetSecurityConstant::kX25519KeySize]{};
        const bool bKeys = provider.computeX25519SharedSecret( inoutSecurity._keyPair._arrPrivateKey, pServerPublicKey, arrShared ) &&
                           NetSessionKeys::computeSessionKeys( provider, arrShared, pSecret, clientSalt, serverSalt, protocolID, inoutSecurity._keys );
        Memory::secureZero( arrShared, sizeof( arrShared ) );
        if ( bKeys == false )
            return false;
        inoutSecurity._sendAEAD      = provider.createAEAD( algorithm, inoutSecurity._keys._clientToServer._arrKey );
        inoutSecurity._receive._aead = provider.createAEAD( algorithm, inoutSecurity._keys._serverToClient._arrKey );
        std::memcpy( inoutSecurity._receive._arrIv, inoutSecurity._keys._serverToClient._arrIv, sizeof( inoutSecurity._receive._arrIv ) );
        return inoutSecurity._sendAEAD != nullptr && inoutSecurity._receive._aead != nullptr;
    }

    bool NetPacketSealer::sealKeyConfirmTag( NetSlotSecurity& security, uint32 serverIndex, uint64 serverSalt )
    {
        uint8 arrNonce[NetSecurityConstant::kAEADNonceSize]{};
        uint8 arrAad[kKeyConfirmAadSize]{};
        NetSessionKeys::makeNonce( security._keys._serverToClient._arrIv, NetSessionKeys::kKeyConfirmPacketNumber, arrNonce );
        NetPacketSealerInternal::makeKeyConfirmAad( serverIndex, serverSalt, arrAad );
        return security._sendAEAD->seal( arrNonce, arrAad, kKeyConfirmAadSize, nullptr, 0, security._arrKeyConfirmTag );
    }

    bool NetPacketSealer::isKeyConfirmTagValid( NetSlotSecurity& security, uint32 serverIndex, uint64 serverSalt, const uint8* pTag )
    {
        uint8 arrNonce[NetSecurityConstant::kAEADNonceSize]{};
        uint8 arrAad[kKeyConfirmAadSize]{};
        NetSessionKeys::makeNonce( security._keys._serverToClient._arrIv, NetSessionKeys::kKeyConfirmPacketNumber, arrNonce );
        NetPacketSealerInternal::makeKeyConfirmAad( serverIndex, serverSalt, arrAad );
        return security._receive._aead != nullptr && security._receive._aead->open( arrNonce, arrAad, kKeyConfirmAadSize, pTag, NetSecurityConstant::kAEADTagSize, nullptr );
    }

    bool NetPacketSealer::computeProofTag( INetSecurityProvider& provider, NetAEADAlgorithm algorithm, const NetSessionSecret& secret, uint64 clientSalt, uint64 serverSalt,
                                           const uint8* pPublicKey, const uint8* pToken, int32 tokenSize, uint8* pOutTag )
    {
        (void)algorithm; // 증명은 AEAD 가 아니라 PRF 다 — 알고리즘은 세션 봉인에만 쓴다
        uint8                 arrAad[kMaxProofAadSize]{};
        const optional<int32> aadSize = NetPacketSealerInternal::makeProofAad( clientSalt, serverSalt, pPublicKey, pToken, tokenSize, arrAad );
        return aadSize.has_value() && NetPacketSealerInternal::computeProof( provider, secret, arrAad, *aadSize, pOutTag );
    }

    bool NetPacketSealer::isProofTagValid( INetSecurityProvider& provider, NetAEADAlgorithm algorithm, const NetSessionSecret& secret, uint64 clientSalt, uint64 serverSalt,
                                           const uint8* pPublicKey, const uint8* pToken, int32 tokenSize, const uint8* pTag )
    {
        uint8 arrExpected[NetSecurityConstant::kAEADTagSize]{};
        if ( computeProofTag( provider, algorithm, secret, clientSalt, serverSalt, pPublicKey, pToken, tokenSize, arrExpected ) == false )
            return false;
        return NetPacketSealerInternal::isEqualConstantTime( arrExpected, pTag, NetSecurityConstant::kAEADTagSize );
    }
} // namespace sw

namespace sw
{
    NetReplayWindow::NetReplayWindow()
        : _arrBit{}
        , _highest{ 0 }
        , _bHasReceived{ SW_FALSE }
    {
    }

    void NetReplayWindow::reset()
    {
        for ( uint64& word : _arrBit )
        {
            word = 0;
        }
        _highest      = 0;
        _bHasReceived = SW_FALSE;
    }

    bool NetReplayWindow::isMarked( uint64 packetNumber ) const
    {
        const uint64 slot = packetNumber % kWindowSize;
        return ( _arrBit[slot / kBitsPerWord] & ( 1ull << ( slot % kBitsPerWord ) ) ) != 0;
    }

    bool NetReplayWindow::isAcceptable( uint64 packetNumber ) const
    {
        if ( _bHasReceived == SW_FALSE || packetNumber > _highest )
            return true;
        if ( _highest - packetNumber >= kWindowSize )
            return false; // 창보다 옛것 — 받았는지 알 수 없으니 거절
        return isMarked( packetNumber ) == false;
    }

    void NetReplayWindow::markReceived( uint64 packetNumber )
    {
        if ( _bHasReceived == SW_FALSE || packetNumber > _highest )
        {
            // 창이 앞으로 간다 — 새로 창에 들어오는 비트(옛 번호가 쓰던 비트)를 비운다.
            const uint64 advance = _bHasReceived == SW_FALSE ? kWindowSize : packetNumber - _highest;
            if ( advance >= kWindowSize )
            {
                for ( uint64& word : _arrBit )
                {
                    word = 0;
                }
            }
            else
            {
                // 번호가 아니라 차이로 돈다 — `number <= packetNumber` 꼴은 packetNumber 가 2^64-1 이면 number 가 0 으로 감겨 끝나지 않았다(상대가 정한 번호로 수신 스레드 정지).
                // 횟수는 advance(< kWindowSize)로 묶이고, packetNumber > _highest 라 _highest + step 은 감기지 않는다(RFC 4303 §3.4.3 · RFC 6347 §4.1.2.6).
                for ( uint64 step = 1; step <= advance; ++step )
                {
                    const uint64 slot = ( _highest + step ) % kWindowSize;
                    _arrBit[slot / kBitsPerWord] &= ~( 1ull << ( slot % kBitsPerWord ) );
                }
            }
            _highest      = packetNumber;
            _bHasReceived = SW_TRUE;
        }
        else if ( _highest - packetNumber >= kWindowSize )
        {
            return;
        }
        const uint64 slot = packetNumber % kWindowSize;
        _arrBit[slot / kBitsPerWord] |= 1ull << ( slot % kBitsPerWord );
    }
} // namespace sw

namespace sw
{
    namespace
    {
        struct NetSessionKeysInternal
        {
            static constexpr utf8  kSessionLabel[] = "sw-net-v1";
            static constexpr utf8  kProofLabel[]   = "sw-net-proof-v1";
            static constexpr int32 kKeyBlockSize   = 2 * ( NetSecurityConstant::kAEADKeySize + NetSecurityConstant::kAEADNonceSize );
        };
    } // namespace
} // namespace sw

namespace sw
{
    void NetSessionKeys::secureZero()
    {
        Memory::secureZero( this, sizeof( NetSessionKeys ) );
    }

    bool NetSessionKeys::computeSessionKeys( INetSecurityProvider& provider, const uint8* pSharedSecret, const NetSessionSecret* pSessionSecret, uint64 clientSalt,
                                             uint64 serverSalt, uint32 protocolID, NetSessionKeys& outKeys )
    {
        using Internal             = NetSessionKeysInternal;
        constexpr int32 kLabelSize = static_cast<int32>( sizeof( Internal::kSessionLabel ) - 1 );
        uint8           arrInfo[kLabelSize + sizeof( clientSalt ) + sizeof( serverSalt ) + sizeof( protocolID )];
        std::memcpy( arrInfo, Internal::kSessionLabel, static_cast<size_t>( kLabelSize ) );
        ByteOrderCodec::writeUint64( arrInfo + kLabelSize, clientSalt );
        ByteOrderCodec::writeUint64( arrInfo + kLabelSize + sizeof( clientSalt ), serverSalt );
        ByteOrderCodec::writeUint32( arrInfo + kLabelSize + sizeof( clientSalt ) + sizeof( serverSalt ), protocolID );
        const uint8  arrZeroSalt[NetSecurityConstant::kSHA256Size] = {};
        const uint8* pSalt                                         = pSessionSecret != nullptr ? pSessionSecret->_arrByte : arrZeroSalt;
        uint8        arrBlock[Internal::kKeyBlockSize];
        const bool   bDerived = provider.computeHKDFSHA256( pSharedSecret, NetSecurityConstant::kX25519KeySize, pSalt, NetSecurityConstant::kSHA256Size, arrInfo,
                                                            static_cast<int32>( sizeof( arrInfo ) ), arrBlock, Internal::kKeyBlockSize );
        if ( bDerived == false )
            return false;
        const uint8* pCursor = arrBlock;
        std::memcpy( outKeys._clientToServer._arrKey, pCursor, NetSecurityConstant::kAEADKeySize );
        pCursor += NetSecurityConstant::kAEADKeySize;
        std::memcpy( outKeys._clientToServer._arrIv, pCursor, NetSecurityConstant::kAEADNonceSize );
        pCursor += NetSecurityConstant::kAEADNonceSize;
        std::memcpy( outKeys._serverToClient._arrKey, pCursor, NetSecurityConstant::kAEADKeySize );
        pCursor += NetSecurityConstant::kAEADKeySize;
        std::memcpy( outKeys._serverToClient._arrIv, pCursor, NetSecurityConstant::kAEADNonceSize );
        Memory::secureZero( arrBlock, sizeof( arrBlock ) );
        return true;
    }

    bool NetSessionKeys::computeProofKey( INetSecurityProvider& provider, const NetSessionSecret& secret, uint8* pOutKey )
    {
        using Internal = NetSessionKeysInternal;
        return provider.computeHKDFSHA256( secret._arrByte, NetSecurityConstant::kSHA256Size, nullptr, 0, reinterpret_cast<const uint8*>( Internal::kProofLabel ),
                                           static_cast<int32>( sizeof( Internal::kProofLabel ) - 1 ), pOutKey, NetSecurityConstant::kAEADKeySize );
    }

    void NetSessionKeys::makeNonce( const uint8* pIv, uint64 packetNumber, uint8* pOutNonce )
    {
        std::memcpy( pOutNonce, pIv, NetSecurityConstant::kAEADNonceSize );
        for ( int32 index = 0; index < 8; ++index )
        {
            pOutNonce[NetSecurityConstant::kAEADNonceSize - 1 - index] ^= static_cast<uint8>( packetNumber >> ( index * 8 ) );
        }
    }
} // namespace sw

namespace sw
{
    // NetSecurityTypes.h 의 키 쌍 · 세션 비밀 지우기 — 그 헤더는 .cpp 가 따로 없어 키를 다루는 이 파일에 둔다.
    void NetX25519KeyPair::secureZero()
    {
        Memory::secureZero( _arrPrivateKey, sizeof( _arrPrivateKey ) );
    }

    NetSessionSecret::~NetSessionSecret()
    {
        Memory::secureZero( _arrByte, sizeof( _arrByte ) );
    }
} // namespace sw
