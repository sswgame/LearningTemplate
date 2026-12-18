#pragma once

#include "Core/Container/vector.h"
#include "Core/String/StringUtil.h"

#include "Engine/Graphics/Shader/Reflection/ShaderReflectionUtil.h"

#include <cstring>

namespace sw::test
{
    /** @brief 손으로 짜는 SPIR-V 모듈입니다. 헤더 다섯 워드(@p idBound 가 id 상한)로 시작하고 명령어 단위로 워드를 쌓는다. */
    struct SPIRVTestBuilder
    {
        vector<uint32> _listWord;

        explicit SPIRVTestBuilder( uint32 idBound = 100u )
            : _listWord{ ShaderReflectionUtil::kSPIRVMagic, 0x00010000u, 0u, idBound, 0u }
        {
        }

        void add( SPIRVOp opcode, std::initializer_list<uint32> listOperand )
        {
            _listWord.push_back( ( static_cast<uint32>( listOperand.size() + 1 ) << 16 ) | static_cast<uint32>( opcode ) );
            _listWord.insert( _listWord.end(), listOperand.begin(), listOperand.end() );
        }

        /** @brief 이름 명령어(OpName · OpMemberName)입니다. 글은 널 끝 · 4 바이트 채움이다. */
        void addName( SPIRVOp opcode, std::initializer_list<uint32> listOperand, const utf8* pName )
        {
            const size_t   length = StringUtil::strlen( pName ) + 1;
            vector<uint32> listText( ( length + 3 ) / 4, 0u );
            std::memcpy( listText.data(), pName, length );
            _listWord.push_back( ( static_cast<uint32>( listOperand.size() + listText.size() + 1 ) << 16 ) | static_cast<uint32>( opcode ) );
            _listWord.insert( _listWord.end(), listOperand.begin(), listOperand.end() );
            _listWord.insert( _listWord.end(), listText.begin(), listText.end() );
        }

        vector<uint8> toBytes() const
        {
            vector<uint8> bytes( _listWord.size() * 4 );
            std::memcpy( bytes.data(), _listWord.data(), bytes.size() );
            return bytes;
        }
    };
} // namespace sw::test
