/**
 * @file Engine/Foundation/StateHashBuilder.h
 * @brief 결정성 상태 해시에 값을 접는 입구입니다. 컴포넌트(`Component::foldStateHash`)와 컴포넌트 밖 시뮬레이션(`computeStateHash`)이 함께 씁니다.
 * @details 실수는 -0.0 을 +0.0 으로, NaN 을 한 비트 패턴으로 바꿔 접는다(`HashUtil::appendValue64`). 같은 값이 프로세스마다 다른 비트(부호 있는 0 · NaN 페이로드)로 나와
 *          해시만 갈리는 일을 막는다. 값은 `addValue` 로 넣어 호출하는 쪽이 비트 변환이나 FNV 걸음을 직접 쓰지 않는다(FNV-1a 64).
 *          폭은 64 비트 하나다. 32 비트 와이어(잠금 걸음 체크섬)에는 이 값의 아래 32 비트를 보낸다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"
#include "Core/Hash/HashUtil.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include <type_traits>

namespace sw
{
    /** @brief 상태 해시 하나를 쌓습니다. 값을 넣는 순서가 해시의 일부입니다. */
    class StateHashBuilder
    {
    public:
        /**
         * @brief 직렬화한 상태 바이트처럼 이미 바이트열인 것을 접습니다. 실수를 정규화하지 않으니 값 하나는 `addValue` 로 넣는다.
         * @details `const uint8*` 만 받는다. `addBytes( &floatValue, 4 )` 나 구조체 주소는 `const uint8*` 로 바뀌지 않아 컴파일되지 않으므로 -0 · NaN 이 비트째 접히지 않는다.
         */
        void addBytes( const uint8* pData, size_t byteCount ) { _hash = HashUtil::appendBytes64( _hash, pData, byteCount ); }
        /** @brief 글(문자열 상태 값)을 길이와 철자 그대로 접습니다. 길이를 앞에 두어 이웃 칸과 경계가 섞이지 않는다. */
        void addText( string_view text )
        {
            addValue( static_cast<uint32>( text.size() ) );
            addBytes( reinterpret_cast<const uint8*>( text.data() ), text.size() );
        }
        /**
         * @brief 이름 하나를 정본 글자(ASCII 소문자로 맞춘 철자)의 바이트로 접습니다. 길이를 앞에 둔다.
         * @details 이름은 대소문자를 무시해 같다(2026-11-29 규칙). `c_str()` 은 적은 철자라서 같은 이름이 대소문자만 달라도 다른 글자로 접히므로
         *          소문자로 맞춘 바이트를 이 해시의 FNV 걸음에 그대로 잇는다. 이름 찾기용 해시(`hashed_string::getHash`)는 섞지 않는다(해시 규칙이 하나다).
         */
        void addName( const hashed_string& name ) { addNameText( name.view() ); }
        /** @brief intern 하지 않은 글로 든 이름을 `addName` 과 같은 값으로 접습니다. */
        void addNameText( string_view text )
        {
            addValue( static_cast<uint32>( text.size() ) );
            _hash = HashUtil::computeStringHash64( text, true, _hash );
        }

        /** @brief 정수 · 열거 · bool · 실수 값 하나를 접습니다. 구조체는 받지 않는다(패딩 바이트가 해시에 들어가므로 칸마다 넣는다). */
        template <typename T>
        void addValue( const T value )
        {
            static_assert( std::is_arithmetic_v<T> || std::is_enum_v<T>, "상태 해시는 칸 값을 하나씩 접는다" );
            _hash = HashUtil::appendValue64( _hash, value );
        }
        void addUint8( uint8 value ) { addValue( value ); }
        void addUint32( uint32 value ) { addValue( value ); }
        void addFloat( float32 value ) { addValue( value ); }
        void addFloat2( const float2& value )
        {
            addValue( value._x );
            addValue( value._y );
        }
        void addFloat3( const float3& value )
        {
            addValue( value._x );
            addValue( value._y );
            addValue( value._z );
        }
        uint64 getHash() const { return _hash; }

    private:
        uint64 _hash{ HashUtil::kFNVOffset64 };
    };
} // namespace sw
