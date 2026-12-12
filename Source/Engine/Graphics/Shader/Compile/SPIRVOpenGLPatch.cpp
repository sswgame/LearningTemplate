#include "pch.h"

#include "Engine/Graphics/Shader/Compile/SPIRVOpenGLPatch.h"

#include "Core/Container/unordered_set.h"
#include "Core/String/fixed_string.h"

#include "Engine/Graphics/Shader/Reflection/ShaderReflectionUtil.h"

namespace sw
{
    namespace
    {
        struct SPIRVOpenGLPatchInternal
        {
            /** @brief 디버그 이름 절까지(능력 · 확장 · 메모리 모델 · 진입점 · 실행 모드 · 소스 · 이름)의 명령이면 true 입니다 — 그 뒤가 장식 · 타입 절이다. */
            static bool isPreambleOpcode( SPIRVOp opcode )
            {
                constexpr SPIRVOp arrPreamble[] = { SPIRVOp::SourceContinued, SPIRVOp::Source, SPIRVOp::SourceExtension, SPIRVOp::Name, SPIRVOp::MemberName,
                                                    SPIRVOp::String, SPIRVOp::Extension, SPIRVOp::ExtInstImport, SPIRVOp::MemoryModel, SPIRVOp::EntryPoint,
                                                    SPIRVOp::ExecutionMode, SPIRVOp::Capability, SPIRVOp::ModuleProcessed, SPIRVOp::ExecutionModeID };
                for ( const SPIRVOp preamble : arrPreamble )
                {
                    if ( opcode == preamble )
                        return true;
                }
                return false;
            }

            /** @brief 매직이 맞고 단어로 나뉘는 모듈이면 단어 수, 아니면 0 입니다. */
            static size_t countWords( const vector<uint8>& bytecode )
            {
                const bool bShaped = bytecode.size() >= 20 && ( bytecode.size() % 4 ) == 0;
                return bShaped && reinterpret_cast<const uint32*>( bytecode.data() )[0] == ShaderReflectionUtil::kSPIRVMagic ? bytecode.size() / 4 : 0;
            }
        };
    } // namespace

    void SPIRVOpenGLPatch::apply( vector<uint8>& ioBytecode )
    {
        patchBuiltins( ioBytecode );
        nameStructMembers( ioBytecode );
        patchFragmentOriginLowerLeft( ioBytecode );
    }

    void SPIRVOpenGLPatch::patchBuiltins( vector<uint8>& ioBytecode )
    {
        const size_t wordCount = SPIRVOpenGLPatchInternal::countWords( ioBytecode );
        uint32*      pWord     = reinterpret_cast<uint32*>( ioBytecode.data() );
        size_t       offset    = 5;
        while ( offset < wordCount )
        {
            const SPIRVOp opcode = static_cast<SPIRVOp>( pWord[offset] & 0xFFFFu );
            const uint32  length = pWord[offset] >> 16;
            if ( length == 0 || offset + length > wordCount )
                break;
            uint32*    pValue             = nullptr;
            const bool bMemberBuiltIn     = opcode == SPIRVOp::MemberDecorate && length >= 5 && static_cast<SPIRVDecoration>( pWord[offset + 3] ) == SPIRVDecoration::BuiltIn;
            const bool bBuiltInDecoration = opcode == SPIRVOp::Decorate && length >= 4 && static_cast<SPIRVDecoration>( pWord[offset + 2] ) == SPIRVDecoration::BuiltIn;
            if ( bBuiltInDecoration )
                pValue = &pWord[offset + 3];
            else if ( bMemberBuiltIn )
                pValue = &pWord[offset + 4];
            if ( pValue != nullptr )
            {
                const SPIRVBuiltIn builtIn = static_cast<SPIRVBuiltIn>( *pValue );
                if ( builtIn == SPIRVBuiltIn::InstanceIndex )
                    *pValue = static_cast<uint32>( SPIRVBuiltIn::InstanceID );
                else if ( builtIn == SPIRVBuiltIn::VertexIndex )
                    *pValue = static_cast<uint32>( SPIRVBuiltIn::VertexID );
            }
            offset += length;
        }
    }

    void SPIRVOpenGLPatch::patchFragmentOriginLowerLeft( vector<uint8>& ioBytecode )
    {
        const size_t wordCount = SPIRVOpenGLPatchInternal::countWords( ioBytecode );
        uint32*      pWord     = reinterpret_cast<uint32*>( ioBytecode.data() );
        size_t       offset    = 5;
        while ( offset < wordCount )
        {
            const SPIRVOp opcode = static_cast<SPIRVOp>( pWord[offset] & 0xFFFFu );
            const uint32  length = pWord[offset] >> 16;
            if ( length == 0 || offset + length > wordCount )
                return;
            // OpExecutionMode <진입점> <모드>
            const bool bOriginUpperLeft = length >= 3 && static_cast<SPIRVExecutionMode>( pWord[offset + 2] ) == SPIRVExecutionMode::OriginUpperLeft;
            if ( opcode == SPIRVOp::ExecutionMode && bOriginUpperLeft )
                pWord[offset + 2] = static_cast<uint32>( SPIRVExecutionMode::OriginLowerLeft );
            offset += length;
        }
    }

    void SPIRVOpenGLPatch::nameStructMembers( vector<uint8>& ioBytecode )
    {
        const size_t                      wordCount = SPIRVOpenGLPatchInternal::countWords( ioBytecode );
        const uint32*                     pWord     = reinterpret_cast<const uint32*>( ioBytecode.data() );
        vector<std::pair<uint32, uint32>> listStruct; // (구조체 번호, 멤버 수)
        unordered_set<uint64>             setNamed;   // (구조체 번호 << 32) | 멤버
        size_t                            insertAt = 0;
        size_t                            offset   = 5;
        while ( offset < wordCount )
        {
            const SPIRVOp opcode = static_cast<SPIRVOp>( pWord[offset] & 0xFFFFu );
            const uint32  length = pWord[offset] >> 16;
            if ( length == 0 || offset + length > wordCount )
                return; // 깨진 모듈은 건드리지 않는다
            if ( insertAt == 0 && SPIRVOpenGLPatchInternal::isPreambleOpcode( opcode ) == false )
                insertAt = offset;
            if ( opcode == SPIRVOp::TypeStruct && length >= 2 )
                listStruct.emplace_back( pWord[offset + 1], length - 2u );
            if ( opcode == SPIRVOp::MemberName && length >= 4 )
                setNamed.insert( ( static_cast<uint64>( pWord[offset + 1] ) << 32 ) | pWord[offset + 2] );
            offset += length;
        }
        vector<uint32> listInsert;
        for ( const auto& [structID, memberCount] : listStruct )
        {
            for ( uint32 member = 0; member < memberCount; ++member )
            {
                if ( setNamed.count( ( static_cast<uint64>( structID ) << 32 ) | member ) != 0 )
                    continue;
                // 문자열은 널로 끝나고 단어 경계까지 0 으로 채운다(SPIR-V 리터럴 문자열).
                fixed_string<constant::buffer::kMax16> name;
                name.assignFormat( "_m%#", member );
                const uint32   stringWords = static_cast<uint32>( name.size() / 4u + 1u );
                const uint32   length      = 3u + stringWords;
                vector<uint32> listString( stringWords, 0u );
                std::memcpy( listString.data(), name.data(), name.size() );
                listInsert.push_back( ( length << 16 ) | static_cast<uint32>( SPIRVOp::MemberName ) );
                listInsert.push_back( structID );
                listInsert.push_back( member );
                listInsert.insert( listInsert.end(), listString.begin(), listString.end() );
            }
        }
        if ( listInsert.empty() || insertAt == 0 )
            return;
        const uint8* pInsert = reinterpret_cast<const uint8*>( listInsert.data() );
        ioBytecode.insert( ioBytecode.begin() + static_cast<std::ptrdiff_t>( insertAt * 4u ), pInsert, pInsert + listInsert.size() * 4u );
    }
} // namespace sw
