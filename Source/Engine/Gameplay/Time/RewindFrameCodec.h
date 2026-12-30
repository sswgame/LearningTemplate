/**
 * @file RewindFrameCodec.h
 * @brief 되감기 기록 한 프레임의 바이트 형식입니다 — 오브젝트의 지금 상태를 바이트로 쓰고(`write`) 읽어 되살립니다(`read`).
 * @details 배치: 루트 트랜스폼, PROPERTY 덩이 크기, PROPERTY 덩이, 상태 코덱 덩이. 언제 쓰고 얼마나 거슬러 가는지는 `RewindComponent` 가 정한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

namespace sw
{
    class Component;
    class GameObject;

    /**
     * @class RewindFrameCodec
     * @brief 오브젝트 하나의 프레임 바이트를 쓰고 읽습니다. 부르는 동안만 쥡니다(게임 스레드).
     */
    class RewindFrameCodec
    {
    public:
        /** @param recorder 기록하는 컴포넌트입니다. 그 주인을 싣고, 자신의 PROPERTY 는 싣지 않습니다(상태 코덱이 싣는다). */
        explicit RewindFrameCodec( const Component& recorder );

        /**
         * @brief 지금 상태를 프레임 바이트로 씁니다. 못 쓰면 false 입니다(까닭은 직렬화기 · 상태 코덱이 남긴다).
         * @param bWithProperties 상태 코덱이 없는 컴포넌트의 값도 되살리게 저장하는 PROPERTY 를 함께 싣습니다.
         */
        [[nodiscard]] bool write( bool bWithProperties, vector<uint8>& outFrame ) const;
        /** @brief 프레임 바이트를 읽어 그 상태를 오브젝트에 되살립니다. 지금과 다른 값만 쓰고 알립니다. */
        void read( const vector<uint8>& frame ) const;
        /** @brief 프레임이 담은 루트의 자리(원점 0 기준)입니다. 프레임이 잘렸으면 비어 있습니다. */
        static optional<float3> findRootPosition( const vector<uint8>& frame );

    private:
        /** @brief 컴포넌트마다의 PROPERTY 바이트를 @p outBytes 뒤에 씁니다. 못 쓰는 컴포넌트가 있으면 false 입니다. */
        [[nodiscard]] bool writeProperties( vector<uint8>& outBytes ) const;
        /** @brief `writeProperties` 의 바이트와 지금이 다른 컴포넌트에만 값을 되살립니다. */
        void readProperties( const uint8* pData, size_t size ) const;

    private:
        const Component& _recorder;
        GameObject&      _object;
    };
} // namespace sw
