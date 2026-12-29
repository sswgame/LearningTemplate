/**
 * @file ScopedFakeShaderBytecode.h
 * @brief 엔진 셰이더 캐시(`ShaderCacheSubsystem`)의 공급자를 범위 동안 가짜로 바꿔, PSO 앞단(`IRHIDevice::createPipelineState`)을 컴파일러 없이 지나게 합니다.
 * @details 가짜는 모든 요청에 SPIR-V 머리(5 단어, 명령 없음)를 낸다. 리플렉션은 정점에 POSITION 입력 하나, 컴퓨트에 1×1×1 스레드 그룹을 주고 나머지는 없다고 답한다.
 *          PSO 앞단은 정점 리플렉션과 컴퓨트 그룹 크기가 없으면 PSO 를 만들지 않기 때문이다. 바인딩 레이아웃은 비어 선다.
 *          대상 형식이 SPIR-V(`RHIBackend::Vulkan`)인 장치에서만 쓴다(DX 리플렉션은 진짜 바이트코드가 있어야 한다). 언리얼 `FNullDynamicRHI` 테스트가 셰이더 없이 PSO 경로를 도는 자리다.
 *          바꿀 때와 되돌릴 때 메모리 캐시를 비운다. 앞 테스트의 진짜 결과가 남거나 가짜 결과가 뒤 테스트로 새지 않게 한다.
 */
#pragma once
#include "Core/Container/vector.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/Shader/Compile/IShaderBytecodeProvider.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCacheSubsystem.h"
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionData.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

namespace sw
{
    /** @brief 셰이더 캐시 안을 바꾸는 테스트 창구입니다(반사 개발 칸 · 개발 메서드, friend 없음). */
    struct ShaderCacheTestAccess
    {
        /** @brief @p cache 의 공급자를 @p pProvider 로 바꾸고 옛 공급자를 돌려줍니다. 진행 중인 로드를 기다린 뒤 메모리 캐시를 비운다. */
        static unique_ptr<IShaderBytecodeProvider> exchangeProvider( ShaderCacheSubsystem& cache, unique_ptr<IShaderBytecodeProvider> pProvider )
        {
            test::ReflectedMethod<void()>::call( cache, "waitForLoadsInFlight" );
            cache.clearCache();
            std::swap( test::ReflectedFieldRead::edit<unique_ptr<IShaderBytecodeProvider>>( cache, "_pProvider" ), pProvider );
            return pProvider;
        }
    };
} // namespace sw

namespace sw::test
{
    /**
     * @brief 범위 동안 엔진 셰이더 캐시의 공급자를 가짜(SPIR-V 머리만 낸다)로 둡니다. 파일 머리말 참고.
     */
    class ScopedFakeShaderBytecode
    {
    public:
        ScopedFakeShaderBytecode()
            : ScopedFakeShaderBytecode( make_unique<Provider>() )
        {
        }
        /** @brief 범위 동안 공급자를 @p pProvider 로 둡니다(리플렉션 답을 테스트가 정할 때). */
        explicit ScopedFakeShaderBytecode( unique_ptr<IShaderBytecodeProvider> pProvider )
            : _pPrevious{ ShaderCacheTestAccess::exchangeProvider( engine::EngineScopeUtil::getSubsystem<ShaderCacheSubsystem>(), std::move( pProvider ) ) }
        {
        }
        ~ScopedFakeShaderBytecode() { (void)ShaderCacheTestAccess::exchangeProvider( engine::EngineScopeUtil::getSubsystem<ShaderCacheSubsystem>(), std::move( _pPrevious ) ); }
        ScopedFakeShaderBytecode( const ScopedFakeShaderBytecode& )            = delete;
        ScopedFakeShaderBytecode& operator=( const ScopedFakeShaderBytecode& ) = delete;

        /** @brief 모든 요청에 같은 SPIR-V 머리를 내는 공급자입니다(로드 워커가 함께 불러도 된다 — 상태가 없다). 로드를 세거나 붙드는 테스트는 물려받는다. */
        class Provider : public IShaderBytecodeProvider
        {
        public:
            [[nodiscard]] ShaderCompileResult load( const ShaderCompileDesc& ) const override
            {
                // 작은 끝 단어: 매직 0x07230203 · 판 1.0 · 생성기 0 · id 상한 1 · 스키마 0.
                ShaderCompileResult result;
                result._bytecode = { 0x03, 0x02, 0x23, 0x07, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
                result._bSuccess = true;
                return result;
            }
            [[nodiscard]] bool                                   isCurrent( const ShaderCompileResult&, const ShaderCompileDesc& ) const override { return true; }
            [[nodiscard]] shared_ptr<const ShaderReflectionData> loadReflection( ShaderCacheSubsystem&, const ShaderCompileDesc& desc ) const override
            {
                shared_ptr<ShaderReflectionData> pReflection = sw::make_shared<ShaderReflectionData>();
                if ( desc._stage == ShaderStage::Vertex )
                {
                    ShaderReflectionData::VertexInputInfo input{};
                    input._semantic = "POSITION";
                    pReflection->_listVertexInput.push_back( input );
                    return pReflection;
                }
                if ( desc._stage != ShaderStage::Compute )
                    return nullptr;
                pReflection->_groupSize = RHIThreadGroupSize{ 1, 1, 1 };
                return pReflection;
            }
        };

    private:
        unique_ptr<IShaderBytecodeProvider> _pPrevious; ///< 범위 앞의 공급자 — 소멸자가 되돌린다
    };
} // namespace sw::test
