#pragma once

#include "Core/Container/vector.h"
#include "Core/String/StringUtil.h"

#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionUtil.h"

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
            Memory::copy( listText.data(), pName, length );
            _listWord.push_back( ( static_cast<uint32>( listOperand.size() + listText.size() + 1 ) << 16 ) | static_cast<uint32>( opcode ) );
            _listWord.insert( _listWord.end(), listOperand.begin(), listOperand.end() );
            _listWord.insert( _listWord.end(), listText.begin(), listText.end() );
        }

        vector<uint8> toBytes() const
        {
            vector<uint8> bytes( _listWord.size() * 4 );
            Memory::copy( bytes.data(), _listWord.data(), bytes.size() );
            return bytes;
        }

        /** @brief `cbuffer Params { float4x3 world; float3 tint; }`(binding 2, set 1)을 담은 모듈입니다. 행렬은 DXC 처럼 float3 열 4 개다. */
        static SPIRVTestBuilder makeConstantBufferModule()
        {
            enum : uint32
            {
                kFloat = 1,
                kFloat3,
                kMatrix,
                kBlock,
                kPointer,
                kVariable
            };
            SPIRVTestBuilder builder;
            builder.addName( SPIRVOp::Name, { kVariable }, "Params" );
            builder.addName( SPIRVOp::MemberName, { kBlock, 0 }, "world" );
            builder.addName( SPIRVOp::MemberName, { kBlock, 1 }, "tint" );
            builder.add( SPIRVOp::Decorate, { kVariable, static_cast<uint32>( SPIRVDecoration::Binding ), 2 } );
            builder.add( SPIRVOp::Decorate, { kVariable, static_cast<uint32>( SPIRVDecoration::DescriptorSet ), 1 } );
            builder.add( SPIRVOp::MemberDecorate, { kBlock, 0, static_cast<uint32>( SPIRVDecoration::Offset ), 0 } );
            builder.add( SPIRVOp::MemberDecorate, { kBlock, 1, static_cast<uint32>( SPIRVDecoration::Offset ), 64 } );
            builder.add( SPIRVOp::TypeFloat, { kFloat, 32 } );
            builder.add( SPIRVOp::TypeVector, { kFloat3, kFloat, 3 } );
            builder.add( SPIRVOp::TypeMatrix, { kMatrix, kFloat3, 4 } );
            builder.add( SPIRVOp::TypeStruct, { kBlock, kMatrix, kFloat3 } );
            builder.add( SPIRVOp::TypePointer, { kPointer, static_cast<uint32>( SPIRVStorageClass::Uniform ), kBlock } );
            builder.add( SPIRVOp::Variable, { kPointer, kVariable, static_cast<uint32>( SPIRVStorageClass::Uniform ) } );
            return builder;
        }
    };
} // namespace sw::test
