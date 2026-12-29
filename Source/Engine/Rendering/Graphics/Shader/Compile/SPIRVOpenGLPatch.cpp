#include "pch.h"

#include "Engine/Rendering/Graphics/Shader/Compile/SPIRVOpenGLPatch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_set.h"
#include "Core/String/fixed_string.h"

#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionUtil.h"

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
                return VectorUtil::contains( arrPreamble, opcode );
            }

            /**
             * @brief Vulkan 전용 내장 변수를 GL 것으로 바꿉니다(InstanceIndex→InstanceId, VertexIndex→VertexId).
             * @details DXC 는 SV_InstanceID/SV_VertexID 를 Vulkan 의 InstanceIndex/VertexIndex 로 냅니다. ARB_gl_spirv 는 그 둘을
             *          지원하지 않아 바꾸지 않으면 드라이버가 조용히 0 을 반환합니다(인스턴스드 드로우가 모두 원소 0 을 읽어 한
             *          자리에 겹칩니다). 지금 셰이더는 인스턴스 자리를 정점 스트림(`SW_INSTANCESLOT`)으로 받아 SV_InstanceID 를 쓰지
             *          않습니다 — 다시 쓰게 되면 gl_InstanceID 는 startInstance 를 빼고 센다는 점(Vulkan InstanceIndex 와 다르다)에
             *          주의하십시오. OpDecorate(71) / OpMemberDecorate(72) 의 BuiltIn(11) 만 손댑니다.
             */
            static void patchBuiltins( vector<uint8>& inoutBytecode )
            {
                uint32* const pWord = reinterpret_cast<uint32*>( inoutBytecode.data() );
                (void)ShaderReflectionUtil::forEachSPIRVInstruction( pWord, ShaderReflectionUtil::getValidSPIRVWordCount( inoutBytecode ), []( uint32* pInst, uint32 length, SPIRVOp opcode )
                {
                    uint32*    pValue             = nullptr;
                    const bool bMemberBuiltIn     = opcode == SPIRVOp::MemberDecorate && length >= 5 && static_cast<SPIRVDecoration>( pInst[3] ) == SPIRVDecoration::BuiltIn;
                    const bool bBuiltInDecoration = opcode == SPIRVOp::Decorate && length >= 4 && static_cast<SPIRVDecoration>( pInst[2] ) == SPIRVDecoration::BuiltIn;
                    if ( bBuiltInDecoration )
                        pValue = &pInst[3];
                    else if ( bMemberBuiltIn )
                        pValue = &pInst[4];
                    if ( pValue == nullptr )
                        return;
                    const SPIRVBuiltIn builtIn = static_cast<SPIRVBuiltIn>( *pValue );
                    if ( builtIn == SPIRVBuiltIn::InstanceIndex )
                        *pValue = static_cast<uint32>( SPIRVBuiltIn::InstanceID );
                    else if ( builtIn == SPIRVBuiltIn::VertexIndex )
                        *pValue = static_cast<uint32>( SPIRVBuiltIn::VertexID );
                } );
            }
        };
    } // namespace

    void SPIRVOpenGLPatch::apply( vector<uint8>& inoutBytecode )
    {
        SPIRVOpenGLPatchInternal::patchBuiltins( inoutBytecode );
        nameStructMembers( inoutBytecode );
        patchFragmentOriginLowerLeft( inoutBytecode );
    }

    void SPIRVOpenGLPatch::patchFragmentOriginLowerLeft( vector<uint8>& inoutBytecode )
    {
        uint32* const pWord = reinterpret_cast<uint32*>( inoutBytecode.data() );
        (void)ShaderReflectionUtil::forEachSPIRVInstruction( pWord, ShaderReflectionUtil::getValidSPIRVWordCount( inoutBytecode ), []( uint32* pInst, uint32 length, SPIRVOp opcode )
        {
            // OpExecutionMode <진입점> <모드>
            const bool bOriginUpperLeft = length >= 3 && static_cast<SPIRVExecutionMode>( pInst[2] ) == SPIRVExecutionMode::OriginUpperLeft;
            if ( opcode == SPIRVOp::ExecutionMode && bOriginUpperLeft )
                pInst[2] = static_cast<uint32>( SPIRVExecutionMode::OriginLowerLeft );
        } );
    }

    void SPIRVOpenGLPatch::nameStructMembers( vector<uint8>& inoutBytecode )
    {
        const uint32* const          pWord = reinterpret_cast<const uint32*>( inoutBytecode.data() );
        vector<pair<uint32, uint32>> listStruct;  // (구조체 번호, 멤버 수)
        unordered_set<uint64>        uniqueNamed; // (구조체 번호 << 32) | 멤버
        size_t                       insertAt = 0;
        const bool                   bWhole   = ShaderReflectionUtil::forEachSPIRVInstruction( pWord, ShaderReflectionUtil::getValidSPIRVWordCount( inoutBytecode ), [&]( const uint32* pInst, uint32 length, SPIRVOp opcode )
        {
            if ( insertAt == 0 && SPIRVOpenGLPatchInternal::isPreambleOpcode( opcode ) == false )
                insertAt = static_cast<size_t>( pInst - pWord );
            if ( opcode == SPIRVOp::TypeStruct && length >= 2 )
                listStruct.emplace_back( pInst[1], length - 2u );
            if ( opcode == SPIRVOp::MemberName && length >= 4 )
                uniqueNamed.insert( ( static_cast<uint64>( pInst[1] ) << 32 ) | pInst[2] );
        } );
        if ( bWhole == false )
            return; // 깨진 모듈은 건드리지 않는다
        vector<uint32> listInsert;
        for ( const auto& [structID, memberCount] : listStruct )
        {
            for ( uint32 member = 0; member < memberCount; ++member )
            {
                if ( uniqueNamed.count( ( static_cast<uint64>( structID ) << 32 ) | member ) != 0 )
                    continue;
                // 문자열은 널로 끝나고 단어 경계까지 0 으로 채운다(SPIR-V 리터럴 문자열).
                fixed_string<constant::buffer::kMax16> name;
                formatstring( name, "_m%#", member );
                const uint32   stringWords = static_cast<uint32>( name.size() / 4u + 1u );
                const uint32   length      = 3u + stringWords;
                vector<uint32> listString( stringWords, 0u );
                Memory::copy( listString.data(), name.data(), name.size() );
                listInsert.push_back( ( length << 16 ) | static_cast<uint32>( SPIRVOp::MemberName ) );
                listInsert.push_back( structID );
                listInsert.push_back( member );
                listInsert.insert( listInsert.end(), listString.begin(), listString.end() );
            }
        }
        if ( listInsert.empty() || insertAt == 0 )
            return;
        const uint8* pInsert = reinterpret_cast<const uint8*>( listInsert.data() );
        inoutBytecode.insert( inoutBytecode.begin() + static_cast<std::ptrdiff_t>( insertAt * 4u ), pInsert, pInsert + listInsert.size() * 4u );
    }
} // namespace sw
