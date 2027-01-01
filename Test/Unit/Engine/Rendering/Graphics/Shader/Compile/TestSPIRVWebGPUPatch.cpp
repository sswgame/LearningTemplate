#include "pch.h"

#include "Engine/Rendering/Graphics/Shader/Compile/SPIRVWebGPUPatch.h"
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionUtil.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/Shader/Reflection/SPIRVTestBuilder.h"

SW_TEST_FILE_BEGIN( TestSPIRVWebGPUPatch )

using namespace sw;

// WebGPU 용 SPIR-V 패치(SPIRVWebGPUPatch) — 손으로 짠 작은 모듈로 본다. 디바이스 · DXC · Tint 없음.

namespace
{
    constexpr uint32 kWriteOnly = 10u; ///< 쓰기만 하는 이미지 변수
    constexpr uint32 kReadOnly  = 11u; ///< 읽기만 하는 이미지 변수
    constexpr uint32 kReadWrite = 12u; ///< 읽고 쓰는 이미지 변수
    constexpr uint32 kUnused    = 13u; ///< 쓰이지 않는 이미지 변수

    /** @brief 저장 이미지 변수 넷을 둔 모듈입니다. 접근은 이름대로다. */
    vector<uint8> makeStorageImageModule()
    {
        constexpr uint32       kFloat           = 2u;
        constexpr uint32       kImage           = 3u;
        constexpr uint32       kPointer         = 4u;
        constexpr uint32       kUniformConstant = static_cast<uint32>( SPIRVStorageClass::UniformConstant );
        test::SPIRVTestBuilder module{ 40u };
        module.add( SPIRVOp::Capability, { 1u } );
        module.add( SPIRVOp::MemoryModel, { 0u, 1u } );
        for ( uint32 variable = kWriteOnly; variable <= kUnused; ++variable )
        {
            module.add( SPIRVOp::Decorate, { variable, static_cast<uint32>( SPIRVDecoration::Binding ), variable } );
        }
        module.add( SPIRVOp::TypeFloat, { kFloat, 32u } );
        module.add( SPIRVOp::TypeImage, { kImage, kFloat, 1u, 2u, 0u, 0u, 2u, 1u } ); // 2D · Sampled 2 · rgba32f
        module.add( SPIRVOp::TypePointer, { kPointer, kUniformConstant, kImage } );
        for ( uint32 variable = kWriteOnly; variable <= kUnused; ++variable )
        {
            module.add( SPIRVOp::Variable, { kPointer, variable, kUniformConstant } );
        }
        // 값 20 · 21 · 22 는 변수를 읽은 이미지다. 좌표 · 텍셀 번호는 패치가 보지 않는다.
        module.add( SPIRVOp::Load, { kImage, 20u, kWriteOnly } );
        module.add( SPIRVOp::ImageWrite, { 20u, 30u, 31u } );
        module.add( SPIRVOp::Load, { kImage, 21u, kReadOnly } );
        module.add( SPIRVOp::ImageRead, { kFloat, 23u, 21u, 30u } );
        module.add( SPIRVOp::Load, { kImage, 22u, kReadWrite } );
        module.add( SPIRVOp::ImageRead, { kFloat, 24u, 22u, 30u } );
        module.add( SPIRVOp::ImageWrite, { 22u, 30u, 31u } );
        return module.toBytes();
    }

    /** @brief @p variable 에 붙은 접근 장식입니다. 없으면 `Binding` 을 돌려준다. */
    SPIRVDecoration findAccessDecoration( const vector<uint8>& bytecode, uint32 variable )
    {
        SPIRVDecoration found  = SPIRVDecoration::Binding;
        const bool      bWhole = ShaderReflectionUtil::forEachSPIRVInstruction( reinterpret_cast<const uint32*>( bytecode.data() ), ShaderReflectionUtil::getValidSPIRVWordCount( bytecode ),
                                                                                [&found, variable]( const uint32* pInst, uint32 length, SPIRVOp opcode )
        {
            const bool bAccessDecoration = opcode == SPIRVOp::Decorate && length == 3u;
            if ( bAccessDecoration && pInst[1] == variable )
                found = static_cast<SPIRVDecoration>( pInst[2] );
        } );
        SW_EXPECT_TRUE( bWhole );
        return found;
    }
} // namespace

/**
 * @brief [SPIRVWebGPUPatchTest] 저장 텍스처에 셰이더가 하지 않는 접근만 장식으로 붙고, 읽고 쓰거나 쓰이지 않는 것은 그대로인지 검증
 */
SW_TEST_CASE( SPIRVWebGPUPatchTest, DecoratesStorageImagesWithUnusedAccess )
{
    const vector<uint8> original = makeStorageImageModule();
    vector<uint8>       bytecode = original;
    SPIRVWebGPUPatch::apply( bytecode );

    SW_EXPECT_TRUE( findAccessDecoration( bytecode, kWriteOnly ) == SPIRVDecoration::NonReadable );
    SW_EXPECT_TRUE( findAccessDecoration( bytecode, kReadOnly ) == SPIRVDecoration::NonWritable );
    SW_EXPECT_TRUE( findAccessDecoration( bytecode, kReadWrite ) == SPIRVDecoration::Binding );
    SW_EXPECT_TRUE( findAccessDecoration( bytecode, kUnused ) == SPIRVDecoration::Binding );
    SW_EXPECT_EQUAL( original.size() + 2u * 3u * sizeof( uint32 ), bytecode.size() );
}

/**
 * @brief [SPIRVWebGPUPatchTest] SPIR-V 가 아니거나 명령 길이가 깨진 바이트는 그대로 두는지 검증
 */
SW_TEST_CASE( SPIRVWebGPUPatchTest, LeavesBrokenModulesUntouched )
{
    vector<uint8>       bytes( 24u, 0xABu );
    const vector<uint8> original = bytes;
    SPIRVWebGPUPatch::apply( bytes );
    SW_EXPECT_TRUE( bytes == original );

    vector<uint8> truncated = makeStorageImageModule();
    truncated.resize( truncated.size() - sizeof( uint32 ) );
    const vector<uint8> beforePatch = truncated;
    SPIRVWebGPUPatch::apply( truncated );
    SW_EXPECT_TRUE( truncated == beforePatch );
}

SW_TEST_FILE_END()
