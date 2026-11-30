/**
 * @file StableHasher.h
 * @brief 여러 칸을 차례로 접어 `StableHash` 와 같은 FNV-1a 64 값을 쌓는 빌더입니다. 결정성 상태 해시(`Component::foldStateHash` · 시뮬레이션 `computeStateHash`)와 다이제스트가 함께 쓴다.
 * @details 실수는 -0.0 을 +0.0 으로, NaN 을 한 비트 패턴으로 바꿔 접는다. 같은 값이 프로세스마다 다른 비트(부호 있는 0 · NaN 페이로드)로 나와 해시만 갈리는 일을 막는다.
 *          값은 `addValue` 로 넣어 부르는 쪽이 비트 변환이나 FNV 걸음을 직접 쓰지 않는다. 32 비트 와이어(잠금 걸음 체크섬)에는 이 값의 아래 32 비트를 보낸다.
 *          언리얼 `FBlake3`(Update · Finalize) · Godot `HashingContext` 자리다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"
#include "Core/Hash/StableHash.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include <type_traits>

namespace sw
{
    /** @brief 안정 해시 하나를 쌓습니다. 값을 넣는 순서가 해시의 일부입니다. */
    class StableHasher
    {
    public:
        StableHasher() = default;
        /** @brief 앞 결과 @p seed 에 이어 접습니다(`StableHash::bytes( …, seed )` 와 같은 이어 세기). */
        explicit StableHasher( const uint64 seed )
            : _hash{ seed }
        {
        }

        /**
         * @brief 직렬화한 상태 바이트처럼 이미 바이트열인 것을 접습니다. 실수를 정규화하지 않으니 값 하나는 `addValue` 로 넣는다.
         * @details `const uint8*` 만 받는다. `addBytes( &floatValue, 4 )` 나 구조체 주소는 `const uint8*` 로 바뀌지 않아 컴파일되지 않으므로 -0 · NaN 이 비트째 접히지 않는다.
         */
        void addBytes( const uint8* pData, const size_t byteCount ) { _hash = StableHash::bytes( pData, byteCount, _hash ); }
        /** @brief 글을 길이와 함께 접습니다. 길이를 앞에 두어 이웃 칸과 경계가 섞이지 않는다. `TextCase::IgnoreCase` 는 ASCII 소문자로 맞춘 바이트를 접는다. */
        void addText( const string_view text, const TextCase textCase )
        {
            addValue( static_cast<uint32>( text.size() ) );
            _hash = StableHash::text( text, textCase, _hash );
        }
        /**
         * @brief 이름 하나를 `addText( name.view(), TextCase::IgnoreCase )` 로 접습니다.
         * @details 이름은 대소문자를 무시해 같다(2026-11-29 규칙). 이름 찾기용 해시(`hashed_string::getHash`, 32 비트)는 섞지 않는다.
         */
        void addName( const hashed_string& name ) { addText( name.view(), TextCase::IgnoreCase ); }

        /** @brief 정수 · 열거 · bool · 실수 값 하나를 접습니다. 구조체는 받지 않는다(패딩 바이트가 해시에 들어가므로 칸마다 넣는다). */
        template <typename T>
        void addValue( const T value )
        {
            static_assert( std::is_arithmetic_v<T> || std::is_enum_v<T>, "칸 값을 하나씩 접는다" );
            if constexpr ( std::is_floating_point_v<T> )
            {
                static_assert( std::is_same_v<T, float32> || std::is_same_v<T, float64>, "float32 · float64 밖의 실수는 정규화 규칙이 없다" );
                T normalized = value == T( 0 ) ? T( 0 ) : value;
                if ( std::isnan( value ) )
                    normalized = std::numeric_limits<T>::quiet_NaN();
                _hash = StableHash::rawBytes<uint64>( &normalized, sizeof( T ), _hash );
            }
            else
            {
                _hash = StableHash::rawBytes<uint64>( &value, sizeof( T ), _hash );
            }
        }
        /** @brief 2 차원 벡터를 성분마다 `addValue` 로 접습니다. */
        void addValue( const float2& value )
        {
            addValue( value._x );
            addValue( value._y );
        }
        /** @brief 3 차원 벡터를 성분마다 `addValue` 로 접습니다. */
        void addValue( const float3& value )
        {
            addValue( value._x );
            addValue( value._y );
            addValue( value._z );
        }

        [[nodiscard]] uint64 getHash() const { return _hash; }

    private:
        uint64 _hash{ StableHash::kSeed64 };
    };
} // namespace sw
