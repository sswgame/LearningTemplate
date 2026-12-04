/**
 * @file FakeLoginCrypto.h
 * @brief 계정 키트 테스트가 함께 쓰는 결정적인 가짜 암호입니다(Tests 폴더라 배포에 없다). 같은 입력이면 같은 해시, 난수는 세는 값이다.
 */
#pragma once
#include "Core/Hash/Hash.h"

#include "Game/Framework/Kits/Feature/Online/Account/Server/LoginLogicDesc.h"

namespace sw::test
{
    /** @brief 키를 쓰는 해시는 키와 정보를 출력 바이트마다 다시 섞어, 키나 본문이 한 바이트라도 다르면 값이 다르다. 규칙(저장 · 비교 · 티켓 확인)만 본다. */
    class FakeLoginCrypto final : public ILoginCrypto
    {
    public:
        bool fillRandom( uint8* pOut, int32 size ) override
        {
            for ( int32 index = 0; index < size; ++index )
            {
                pOut[index] = static_cast<uint8>( ++_counter );
            }
            return true;
        }
        bool computeKeyedHash( const uint8* pKey, int32 keySize, const uint8* pInfo, int32 infoSize, uint8* pOut, int32 outSize ) override
        {
            return fill( pKey, keySize, pInfo, infoSize, pOut, outSize );
        }

        /** @brief @p pA · @p pB 를 섞은 @p outSize 바이트입니다. 가짜 비밀번호 해시도 이것으로 만든다. */
        static bool fill( const uint8* pA, int32 aSize, const uint8* pB, int32 bSize, uint8* pOut, int32 outSize )
        {
            Hasher hasher;
            for ( int32 index = 0; index < outSize; ++index )
            {
                for ( int32 a = 0; a < aSize; ++a )
                {
                    hasher.add( pA[a] );
                }
                for ( int32 b = 0; b < bSize; ++b )
                {
                    hasher.add( pB[b] );
                }
                hasher.add( static_cast<uint8>( index ) );
                pOut[index] = static_cast<uint8>( hasher.finish() >> 24 );
            }
            return true;
        }

    private:
        uint32 _counter{ 0 };
    };
} // namespace sw::test
