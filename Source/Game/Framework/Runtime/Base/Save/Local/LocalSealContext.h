/**
 * @file LocalSealContext.h
 * @brief 로컬 슬롯 봉투입니다. 모든 저장소가 같은 바이트 형식(형식 버전, 코덱, 봉인, 키 표시, CRC32/AEAD 태그)을 씁니다.
 * @details 리틀 엔디언, 머리 36 B:
 *          `[magic "SWLS" 4][봉투 판 u8 = 1][봉인 u8][코덱 u8][예약 u8][형식 판 u32][원래 크기 u64][몸 크기 u64][키 표시 u64]` 뒤에
 *          - None: `[몸][CRC32(머리 ‖ 몸) 4]`
 *          - Authenticated: `[본문][nonce 12][태그 16]`. 태그는 AEAD(빈 평문, 연관 데이터 = 헤더 ‖ 본문)다
 *          - Encrypted: `[nonce 12][암호문 = 본문 크기][태그 16]`. 연관 데이터는 헤더다
 *          압축 → 봉인 순서. 줄지 않으면 코덱 0(원문). 원래 크기 상한은 `ILocalStore::kMaxSlotSize`(압축 폭탄 막기).
 *          봉인 키와 키 표시는 장치 키에서 HKDF 로 파생한다. 키 표시가 다르면 WrongKey, 같은데 태그가 틀리면 Tampered 다.
 *          봉인 종류는 읽는 쪽이 정한다. 머리의 봉인 바이트는 None 봉투의 CRC 와 함께 열쇠 없이 다시 쓸 수 있기 때문이다.
 *          장치 키는 그 PC 에 있으므로 치트는 막지 못한다. 실수와 가벼운 변조를 막는 용도다(경쟁 데이터의 원본은 서버).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Base/Save/Local/ILocalStore.h"

namespace sw
{
    class CompressionCodecRegistrySubsystem;
    class INetSecurityProvider;

    /** @brief 봉투를 만들고 열 때 쓰는 인터페이스들입니다(모두 빌려 쓴다). 봉인하지 않는 슬롯만 쓰면 암호 인터페이스와 키는 비워도 됩니다. */
    struct SW_GAME_API LocalSealContext
    {
        INetSecurityProvider*              _pSecurityProvider{ nullptr };
        ILocalStoreKeyProvider*            _pKeyProvider{ nullptr };
        CompressionCodecRegistrySubsystem* _pCodecRegistry{ nullptr }; ///< 비면 `CompressionCodecRegistrySubsystem::getActive()`

        // 봉투를 만들고 엽니다. 쓰는 인터페이스들이 스레드 안전하므로 아무 스레드에서나 부를 수 있습니다.
        static constexpr uint8  kEnvelopeVersion = 0;
        static constexpr size_t kHeaderSize      = 36;
        /** @brief 봉투가 가질 수 있는 가장 큰 크기입니다. 몸은 원래 크기를 넘지 않고(줄지 않으면 원문), 꼬리는 nonce 12 · 태그 16 이 CRC 4 보다 길다. 저장소가 읽기 전에 본다. */
        static constexpr size_t kMaxEnvelopeSize = kHeaderSize + static_cast<size_t>( ILocalStore::kMaxSlotSize ) + 12 + 16;

        static LocalStoreResult seal( const LocalSealContext& context, const uint8* pBody, size_t bodySize, const LocalStoreWriteParams& params,
                                      vector<uint8>& outEnvelopeBytes );
        /** @brief 봉투를 엽니다. 머리의 봉인이 @p expectedSeal 과 다르거나 AEAD 태그가 틀리면 Tampered 입니다(머리를 믿지 않는다). */
        static LocalStoreResult open( const LocalSealContext& context, LocalStoreSeal expectedSeal, const uint8* pEnvelopeBytes, size_t envelopeByteCount,
                                      vector<uint8>& outBodyBytes, uint32& outFormatVersion );
    };
} // namespace sw
