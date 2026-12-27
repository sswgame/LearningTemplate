#include "pch.h"

#include "Foundation/Network/Security/NetPacketSealer.h"

#include "Core/Base/expected.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Hash/SecureUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/Serialization/ByteReader.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"

namespace sw
{
    namespace
    {
        struct NetPacketSealerInternal
        {
            static constexpr int32 kSaltPairBytes = 16; ///< 클라이언트 · 서버 솔트(uint64 둘)

            /** @brief 보안 머리에서 패킷 번호(8 바이트, 빅 엔디언)의 자리입니다 — 종류 1 바이트와 연결 값 4 바이트 뒤. */
            static constexpr size_t kPacketNumberOffset = 1 + sizeof( uint32 );

            /** @brief 유도한 세션 키로 보내기 · 받기 AEAD 를 만들고 받는 쪽 IV 를 옮깁니다. 둘 다 만들어졌으면 true 입니다. */
            [[nodiscard]] static bool installAEAD( INetSecurityProvider& provider, NetAEADAlgorithm algorithm, const NetDirectionKeys& sendKeys, const NetDirectionKeys& receiveKeys,
                                                   NetSlotSecurity& inoutSecurity )
            {
                inoutSecurity._sendAEAD      = provider.createAEAD( algorithm, sendKeys._keyArray );
                inoutSecurity._receive._aead = provider.createAEAD( algorithm, receiveKeys._keyArray );
                Memory::copy( inoutSecurity._receive._ivs, receiveKeys._ivs, sizeof( inoutSecurity._receive._ivs ) );
                return inoutSecurity._sendAEAD != nullptr && inoutSecurity._receive._aead != nullptr;
            }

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
                Memory::copy( pOutAad + 4, pBodyHead, NetPacketSealer::kSecureHeadSize );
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
                Memory::copy( pOutAad + kSaltPairBytes, pPublicKey, NetSecurityConstant::kX25519KeySize );
                if ( tokenSize > 0 )
                    Memory::copy( pOutAad + kSaltPairBytes + NetSecurityConstant::kX25519KeySize, pToken, static_cast<size_t>( tokenSize ) );
                return kSaltPairBytes + NetSecurityConstant::kX25519KeySize + tokenSize;
            }

            /**
             * @brief 증명 태그 = HKDF-SHA256( 증명 키, info = 라벨 ‖ 전사 ) 의 앞 16 바이트입니다. 유도한 키는 지웁니다.
             * @details 예전에는 같은 키 · 고정 nonce(0) 의 AEAD 로 봉인했다 — 같은 비밀로 태그가 두 번 나가면(시간 초과 재시도 · 창 경계의 챌린지 둘)
             *          GCM · ChaCha20-Poly1305 의 인증 키가 복원되어 위조할 수 있었다(감사 N-1). PRF 출력은 nonce 가 없어 재사용이 문제가 아니다
             *          (netcode.io connect token · Steam 티켓이 HMAC · 서명으로 묶는 자리).
             */
            [[nodiscard]] static bool tryComputeProof( INetSecurityProvider& provider, const NetSessionSecret& secret, const uint8* pAad, int32 aadSize, uint8* pOutTag )
            {
                static constexpr char kLabel[] = "sw.net.connect-proof.v2";
                uint8                 proofKeys[NetSecurityConstant::kAEADKeySize]{};
                uint8                 infos[sizeof( kLabel ) + NetPacketSealer::kMaxProofAadSize]{};
                bool                  bComputed = NetSessionKeys::computeProofKey( provider, secret, proofKeys );
                if ( bComputed )
                {
                    Memory::copy( infos, kLabel, sizeof( kLabel ) );
                    Memory::copy( infos + sizeof( kLabel ), pAad, static_cast<size_t>( aadSize ) );
                    bComputed = provider.tryComputeHKDFSHA256( proofKeys, static_cast<int32>( sizeof( proofKeys ) ), nullptr, 0, infos,
                                                               static_cast<int32>( sizeof( kLabel ) ) + aadSize, pOutTag, NetSecurityConstant::kAEADTagSize );
                }
                Memory::secureZero( proofKeys, sizeof( proofKeys ) );
                return bComputed;
            }
        };
    } // namespace

    void NetReceiveCryptContext::secureZero()
    {
        Memory::secureZero( _ivs, sizeof( _ivs ) );
        _aead.reset();
        _replayWindow.reset();
    }

    NetPacketSealer::NetPacketSealer()
        : _sealScratchBytes{}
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
        uint8        heads[kSecureHeadSize]{};
        heads[0] = typeByte; // 종류 3비트와 0 5비트다. BitWriter 는 낮은 비트부터 쓰므로 받는 쪽의 readBits( 3 )과 peekPacketType 이 그대로 읽는다.
        ByteOrderCodec::writeUint32( heads + 1, connectionToken );
        ByteOrderCodec::writeUint64<ByteOrder::Big>( heads + NetPacketSealerInternal::kPacketNumberOffset, packetNumber );
        uint8 aads[kAadSize]{};
        NetPacketSealerInternal::makePacketAad( protocolID, heads, aads );
        uint8                   nonces[NetSecurityConstant::kAEADNonceSize]{};
        const NetDirectionKeys& keys = role == NetPeerRole::Server ? security._keys._serverToClient : security._keys._clientToServer;
        NetSessionKeys::makeNonce( keys._ivs, packetNumber, nonces );
        _sealScratchBytes.resize( static_cast<size_t>( plainSize ) + NetSecurityConstant::kAEADTagSize );
        if ( security._sendAEAD->seal( nonces, aads, kAadSize, pPlain, plainSize, _sealScratchBytes.data() ) == false )
            return false;
        outWriter.clear();
        outWriter.writeBytes( heads, kSecureHeadSize );
        outWriter.writeBytes( _sealScratchBytes.data(), static_cast<int32>( _sealScratchBytes.size() ) );
        return true;
    }

    NetPacketSealer::OpenResult NetPacketSealer::open( NetReceiveCryptContext& receive, uint32 protocolID, const uint8* pBody, int32 bodySize, SecretBuffer& inoutPlainBytes )
    {
        if ( bodySize < kSecureHeadSize + NetSecurityConstant::kAEADTagSize || receive._aead == nullptr )
            return OpenResult::Malformed;
        const uint64 packetNumber = ByteReader( pBody + NetPacketSealerInternal::kPacketNumberOffset, sizeof( uint64 ) ).readUint64<ByteOrder::Big>();
        // 예약 번호는 키 확인 태그가 같은 방향 nonce 로 이미 썼다 — 데이터 패킷 번호로 받지 않는다.
        if ( packetNumber == NetSessionKeys::kKeyConfirmPacketNumber || receive._replayWindow.isAcceptable( packetNumber ) == false )
            return OpenResult::Replayed;
        uint8 aads[kAadSize]{};
        NetPacketSealerInternal::makePacketAad( protocolID, pBody, aads );
        uint8 nonces[NetSecurityConstant::kAEADNonceSize]{};
        NetSessionKeys::makeNonce( receive._ivs, packetNumber, nonces );
        const int32  cipherSize = bodySize - kSecureHeadSize;
        const size_t plainStart = inoutPlainBytes.size();
        uint8* const pPlain     = inoutPlainBytes.appendForWrite( static_cast<size_t>( cipherSize - NetSecurityConstant::kAEADTagSize ) );
        if ( receive._aead->open( nonces, aads, kAadSize, pBody + kSecureHeadSize, cipherSize, pPlain ) == false )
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
        uint8      sharedArray[NetSecurityConstant::kX25519KeySize]{};
        const bool bKeys = provider.tryMakeX25519KeyPair( outSecurity._keyPair ) &&
                           provider.tryComputeX25519SharedSecret( outSecurity._keyPair._privateKeys, pClientPublicKey, sharedArray ) &&
                           NetSessionKeys::computeSessionKeys( provider, sharedArray, pSecret, clientSalt, serverSalt, protocolID, outSecurity._keys );
        Memory::secureZero( sharedArray, sizeof( sharedArray ) );
        outSecurity._keyPair.secureZero(); // 서버는 수락을 다시 보낼 때 쓰도록 공개 키만 남긴다.
        if ( bKeys == false )
            return false;
        return NetPacketSealerInternal::installAEAD( provider, algorithm, outSecurity._keys._serverToClient, outSecurity._keys._clientToServer, outSecurity );
    }

    bool NetPacketSealer::deriveClientKeys( INetSecurityProvider& provider, NetAEADAlgorithm algorithm, const uint8* pServerPublicKey, const NetSessionSecret* pSecret,
                                            uint64 clientSalt, uint64 serverSalt, uint32 protocolID, NetSlotSecurity& inoutSecurity )
    {
        uint8      sharedArray[NetSecurityConstant::kX25519KeySize]{};
        const bool bKeys = provider.tryComputeX25519SharedSecret( inoutSecurity._keyPair._privateKeys, pServerPublicKey, sharedArray ) &&
                           NetSessionKeys::computeSessionKeys( provider, sharedArray, pSecret, clientSalt, serverSalt, protocolID, inoutSecurity._keys );
        Memory::secureZero( sharedArray, sizeof( sharedArray ) );
        if ( bKeys == false )
            return false;
        return NetPacketSealerInternal::installAEAD( provider, algorithm, inoutSecurity._keys._clientToServer, inoutSecurity._keys._serverToClient, inoutSecurity );
    }

    bool NetPacketSealer::sealKeyConfirmTag( NetSlotSecurity& security, uint32 serverIndex, uint64 serverSalt )
    {
        uint8 nonces[NetSecurityConstant::kAEADNonceSize]{};
        uint8 aads[kKeyConfirmAadSize]{};
        NetSessionKeys::makeNonce( security._keys._serverToClient._ivs, NetSessionKeys::kKeyConfirmPacketNumber, nonces );
        NetPacketSealerInternal::makeKeyConfirmAad( serverIndex, serverSalt, aads );
        return security._sendAEAD->seal( nonces, aads, kKeyConfirmAadSize, nullptr, 0, security._keyConfirmTags );
    }

    bool NetPacketSealer::isKeyConfirmTagValid( NetSlotSecurity& security, uint32 serverIndex, uint64 serverSalt, const uint8* pTag )
    {
        uint8 nonces[NetSecurityConstant::kAEADNonceSize]{};
        uint8 aads[kKeyConfirmAadSize]{};
        NetSessionKeys::makeNonce( security._keys._serverToClient._ivs, NetSessionKeys::kKeyConfirmPacketNumber, nonces );
        NetPacketSealerInternal::makeKeyConfirmAad( serverIndex, serverSalt, aads );
        return security._receive._aead != nullptr && security._receive._aead->open( nonces, aads, kKeyConfirmAadSize, pTag, NetSecurityConstant::kAEADTagSize, nullptr );
    }

    bool NetPacketSealer::computeProofTag( INetSecurityProvider& provider, const NetSessionSecret& secret, uint64 clientSalt, uint64 serverSalt, const uint8* pPublicKey,
                                           const uint8* pToken, int32 tokenSize, uint8* pOutTag )
    {
        uint8                 aads[kMaxProofAadSize]{};
        const optional<int32> aadSize = NetPacketSealerInternal::makeProofAad( clientSalt, serverSalt, pPublicKey, pToken, tokenSize, aads );
        return aadSize.has_value() && NetPacketSealerInternal::tryComputeProof( provider, secret, aads, *aadSize, pOutTag );
    }

    bool NetPacketSealer::isProofTagValid( INetSecurityProvider& provider, const NetSessionSecret& secret, uint64 clientSalt, uint64 serverSalt, const uint8* pPublicKey,
                                           const uint8* pToken, int32 tokenSize, const uint8* pTag )
    {
        uint8 expectedArray[NetSecurityConstant::kAEADTagSize]{};
        if ( computeProofTag( provider, secret, clientSalt, serverSalt, pPublicKey, pToken, tokenSize, expectedArray ) == false )
            return false;
        return SecureUtil::equalsConstantTime( expectedArray, pTag, NetSecurityConstant::kAEADTagSize );
    }

    NetReplayWindow::NetReplayWindow()
        : _bits{}
        , _highest{ 0 }
        , _bHasReceived{ SW_FALSE }
    {
    }

    void NetReplayWindow::reset()
    {
        clearBits();
        _highest      = 0;
        _bHasReceived = SW_FALSE;
    }

    void NetReplayWindow::clearBits()
    {
        for ( uint64& word : _bits )
        {
            word = 0;
        }
    }

    bool NetReplayWindow::isMarked( uint64 packetNumber ) const
    {
        const uint64 slot = packetNumber % kWindowSize;
        return ( _bits[slot / kBitsPerWord] & ( 1ull << ( slot % kBitsPerWord ) ) ) != 0;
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
                clearBits();
            }
            else
            {
                // 번호가 아니라 차이로 돈다 — `number <= packetNumber` 꼴은 packetNumber 가 2^64-1 이면 number 가 0 으로 감겨 끝나지 않았다(상대가 정한 번호로 수신 스레드 정지).
                // 횟수는 advance(< kWindowSize)로 묶이고, packetNumber > _highest 라 _highest + step 은 감기지 않는다(RFC 4303 §3.4.3 · RFC 6347 §4.1.2.6).
                for ( uint64 step = 1; step <= advance; ++step )
                {
                    const uint64 slot = ( _highest + step ) % kWindowSize;
                    _bits[slot / kBitsPerWord] &= ~( 1ull << ( slot % kBitsPerWord ) );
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
        _bits[slot / kBitsPerWord] |= 1ull << ( slot % kBitsPerWord );
    }

    namespace
    {
        struct NetSessionKeysInternal
        {
            static constexpr utf8  kSessionLabel[] = "sw-net-v1";
            static constexpr utf8  kProofLabel[]   = "sw-net-proof-v1";
            static constexpr int32 kKeyBlockSize   = 2 * ( NetSecurityConstant::kAEADKeySize + NetSecurityConstant::kAEADNonceSize );
        };
    } // namespace

    void NetSessionKeys::secureZero()
    {
        Memory::secureZero( this, sizeof( NetSessionKeys ) );
    }

    bool NetSessionKeys::computeSessionKeys( INetSecurityProvider& provider, const uint8* pSharedSecret, const NetSessionSecret* pSessionSecret, uint64 clientSalt,
                                             uint64 serverSalt, uint32 protocolID, NetSessionKeys& outKeys )
    {
        using Internal             = NetSessionKeysInternal;
        constexpr int32 kLabelSize = static_cast<int32>( sizeof( Internal::kSessionLabel ) - 1 );
        uint8           infos[kLabelSize + sizeof( clientSalt ) + sizeof( serverSalt ) + sizeof( protocolID )];
        Memory::copy( infos, Internal::kSessionLabel, static_cast<size_t>( kLabelSize ) );
        ByteOrderCodec::writeUint64( infos + kLabelSize, clientSalt );
        ByteOrderCodec::writeUint64( infos + kLabelSize + sizeof( clientSalt ), serverSalt );
        ByteOrderCodec::writeUint32( infos + kLabelSize + sizeof( clientSalt ) + sizeof( serverSalt ), protocolID );
        const uint8  zeroSalts[NetSecurityConstant::kSHA256Size] = {};
        const uint8* pSalt                                       = pSessionSecret != nullptr ? pSessionSecret->_byteArray : zeroSalts;
        uint8        blocks[Internal::kKeyBlockSize];
        const bool   bDerived = provider.tryComputeHKDFSHA256( pSharedSecret, NetSecurityConstant::kX25519KeySize, pSalt, NetSecurityConstant::kSHA256Size, infos,
                                                               static_cast<int32>( sizeof( infos ) ), blocks, Internal::kKeyBlockSize );
        if ( bDerived == false )
            return false;
        const uint8* pCursor = blocks;
        Memory::copy( outKeys._clientToServer._keyArray, pCursor, NetSecurityConstant::kAEADKeySize );
        pCursor += NetSecurityConstant::kAEADKeySize;
        Memory::copy( outKeys._clientToServer._ivs, pCursor, NetSecurityConstant::kAEADNonceSize );
        pCursor += NetSecurityConstant::kAEADNonceSize;
        Memory::copy( outKeys._serverToClient._keyArray, pCursor, NetSecurityConstant::kAEADKeySize );
        pCursor += NetSecurityConstant::kAEADKeySize;
        Memory::copy( outKeys._serverToClient._ivs, pCursor, NetSecurityConstant::kAEADNonceSize );
        Memory::secureZero( blocks, sizeof( blocks ) );
        return true;
    }

    bool NetSessionKeys::computeProofKey( INetSecurityProvider& provider, const NetSessionSecret& secret, uint8* pOutKey )
    {
        using Internal = NetSessionKeysInternal;
        return provider.tryComputeHKDFSHA256( secret._byteArray, NetSecurityConstant::kSHA256Size, nullptr, 0, reinterpret_cast<const uint8*>( Internal::kProofLabel ),
                                              static_cast<int32>( sizeof( Internal::kProofLabel ) - 1 ), pOutKey, NetSecurityConstant::kAEADKeySize );
    }

    void NetSessionKeys::makeNonce( const uint8* pIv, uint64 packetNumber, uint8* pOutNonce )
    {
        // IV 의 끝 8 바이트에 패킷 번호(빅 엔디언)를 XOR 한다(RFC 8446 5.3 의 nonce 꼴)
        Memory::copy( pOutNonce, pIv, NetSecurityConstant::kAEADNonceSize );
        uint8 numbers[sizeof( uint64 )]{};
        ByteOrderCodec::writeUint64<ByteOrder::Big>( numbers, packetNumber );
        uint8* const pTail = pOutNonce + NetSecurityConstant::kAEADNonceSize - sizeof( uint64 );
        for ( size_t index = 0; index < sizeof( uint64 ); ++index )
        {
            pTail[index] ^= numbers[index];
        }
    }

    // NetSecurity.h 의 키 쌍 · 세션 비밀 지우기 — 그 헤더는 .cpp 가 따로 없어 키를 다루는 이 파일에 둔다.
    void NetX25519KeyPair::secureZero()
    {
        Memory::secureZero( _privateKeys, sizeof( _privateKeys ) );
    }

    NetSessionSecret::~NetSessionSecret()
    {
        Memory::secureZero( _byteArray, sizeof( _byteArray ) );
    }
} // namespace sw
