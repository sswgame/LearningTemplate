#include "pch.h"

#include "Engine/Rendering/Graphics/Shader/Compile/RHIShaderRequest.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHICompiledGraphicsStages.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIVertexAttributeFormat.h"
#include "Engine/Rendering/Graphics/RHI/RHICapabilities.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCacheSubsystem.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderMessageText.h"
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionData.h"
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionUtil.h"

namespace sw
{
    namespace
    {
        struct RHIShaderRequestInternal
        {
            /** @brief 스테이지 @p stage 의 컴파일 결과 칸입니다. */
            static RHICompiledShaderStage& getOutputStage( RHICompiledGraphicsStages& outStages, ShaderStage stage )
            {
                switch ( stage )
                {
                    case ShaderStage::Vertex:
                        return outStages._vertex;
                    case ShaderStage::Pixel:
                        return outStages._pixel;
                    case ShaderStage::Compute:
                        return outStages._compute;
                    case ShaderStage::Geometry:
                        return outStages._geometry;
                    case ShaderStage::Hull:
                        return outStages._hull;
                    case ShaderStage::Domain:
                        return outStages._domain;
                    case ShaderStage::Count:
                        break;
                }
                SW_ASSERT( stage != ShaderStage::Count );
                return outStages._vertex;
            }

            /** @brief 스테이지가 요구하는 장치 기능을 싣습니다. 기능 대조는 Vulkan 의 것이라 SPIR-V Vulkan 대상만 읽는다(GL 의 SPIR-V 는 GL 4.6 코어 기능이다). */
            static void recordRequiredFeatures( RHICompiledShaderStage& inoutStage, RHIBackend targetFormat )
            {
                if ( targetFormat == RHIBackend::Vulkan )
                    inoutStage._requiredFeatures = ShaderReflectionUtil::findSPIRVDeviceFeatures( inoutStage._bytecode );
            }

            /**
             * @brief (개발 구성) 정점 밖 그래픽스 스테이지의 루트 상수 바이트를 바이트코드 리플렉션으로 싣습니다. 배포는 대조하지 않으니 읽지 않는다.
             * @details 리플렉션을 못 읽으면 0 으로 둔다 — 진단 값이라 PSO 를 막지 않는다.
             */
            static void recordRootConstantBytes( RHICompiledShaderStage& inoutStage, RHIBackend targetFormat )
            {
                if constexpr ( build::kShipping == false )
                {
                    if ( inoutStage.isPresent() == false )
                        return;
                    const expected<ShaderReflectionData> reflected = ShaderReflectionData::reflect( inoutStage._bytecode, targetFormat );
                    if ( reflected.has_value() )
                        inoutStage._rootConstantBytes = reflected->findRootConstantBytes();
                }
            }
        };
    } // namespace

    vector<ShaderCompileDesc*> RHIGraphicsShaderRequest::collectStages()
    {
        vector<ShaderCompileDesc*> listStage{ &_vertex };
        if ( _bHasPixelShader != SW_FALSE )
            listStage.push_back( &_pixel );
        if ( _bHasGeometryShader != SW_FALSE )
            listStage.push_back( &_geometry );
        if ( _bHasTessellation != SW_FALSE )
        {
            listStage.push_back( &_hull );
            listStage.push_back( &_domain );
        }
        return listStage;
    }

    RHIGraphicsShaderRequest RHIShaderRequest::resolveGraphics( const RHIPipelineStateDesc& desc, RHIBackend targetFormat, const RHICapabilities& capabilities )
    {
        RHIGraphicsShaderRequest request;

        // 뎁스만 쓰는 파이프라인(RT 0 개)도 PS 경로가 있으면 픽셀 스테이지를 둔다. 알파 컷오프 머티리얼이 그림자와 깊이 프리패스에서
        // 같은 형태로 오려지려면 픽셀에서 버려야 한다(`RenderPassTypeInfo::hasMaterialDepthPixelStage`). 컬러 출력이 없는 패스 PSO 는
        // FrameRenderer 가 PS 경로를 비운다(FramePSOManager::makePassPSODesc). 어느 쪽이든 디스크립터의 경로가 답이다.
        request._bDepthOnly      = ( desc._numRenderTargets == 0 && desc._renderState._bEnableDepthTest != 0 ) ? SW_TRUE : SW_FALSE;
        request._bHasPixelShader = desc._pixelShaderPath.empty() == false ? SW_TRUE : SW_FALSE;
        request._numRenderTargets =
            request._bDepthOnly != SW_FALSE ? 0u : ( desc._numRenderTargets > 0 ? desc._numRenderTargets : 1u );

        request._vertex._source       = ShaderSourceID{ desc._vertexShaderPath };
        request._vertex._entryPoint   = string( ShaderStageInfo::resolveEntryPoint( desc._vertexEntryPoint, ShaderStage::Vertex ) );
        request._vertex._stage        = ShaderStage::Vertex;
        request._vertex._targetFormat = targetFormat;

        if ( request._bHasPixelShader != SW_FALSE )
        {
            request._pixel._source       = ShaderSourceID{ desc._pixelShaderPath };
            request._pixel._entryPoint   = string( ShaderStageInfo::resolveEntryPoint( desc._pixelEntryPoint, ShaderStage::Pixel ) );
            request._pixel._stage        = ShaderStage::Pixel;
            request._pixel._targetFormat = targetFormat;
        }

        // 선택 스테이지의 소스는 정점 스테이지와 같은 파일이다.
        const auto fillOptional = [&]( ShaderCompileDesc& outStage, const string& entryPoint, ShaderStage stage )
        {
            outStage._source       = request._vertex._source;
            outStage._entryPoint   = entryPoint;
            outStage._stage        = stage;
            outStage._targetFormat = targetFormat;
        };
        request._bHasGeometryShader = desc._geometryEntryPoint.empty() ? SW_FALSE : SW_TRUE;
        request._bHasTessellation   = ( desc._hullEntryPoint.empty() || desc._domainEntryPoint.empty() ) ? SW_FALSE : SW_TRUE;
        if ( request._bHasGeometryShader != SW_FALSE )
            fillOptional( request._geometry, desc._geometryEntryPoint, ShaderStage::Geometry );
        if ( request._bHasTessellation != SW_FALSE )
        {
            fillOptional( request._hull, desc._hullEntryPoint, ShaderStage::Hull );
            fillOptional( request._domain, desc._domainEntryPoint, ShaderStage::Domain );
        }

        // define 은 모든 스테이지에 같이 붙는다. 퍼뮤테이션은 파이프라인 단위다.
        for ( ShaderCompileDesc* pStage : request.collectStages() )
        {
            ShaderMacroDefine::appendParsed( desc._listShaderDefine, pStage->_listDefine );
            applyDeviceDefines( *pStage, capabilities );
        }
        return request;
    }

    void RHIShaderRequest::applyDeviceDefines( ShaderCompileDesc& inoutStage, const RHICapabilities& capabilities )
    {
        if ( inoutStage._stage == ShaderStage::Compute )
            return; // 컴퓨트의 메시지 링은 자리가 그대로다(`resolveCompute` 는 이 규칙을 타지 않는다)
        // 셰이더 메시지 하나다. 픽셀 앞 단계가 버퍼에 쓰지 못하는 장치에서 붙인 채로 두면 PSO 가 서지 않는다(WebGPU 는 WGSL 변환부터 진다). 빠진다는 것은 채널이 켜질 때
        // 알린다(`GPUMessage.VertexStagesUnsupported`).
        const bool bCannotWrite = inoutStage._stage != ShaderStage::Pixel && capabilities._bVertexPipelineShaderWrites == SW_FALSE;
        if ( bCannotWrite )
        {
            (void)VectorUtil::removeIf( inoutStage._listDefine, []( const ShaderMacroDefine& define )
            { return define._name == kGPUMessagesDefine; } );
        }
        // 이 능력이 참인 D3D11 장치(11_1 이상)는 UAV 도 64 칸이다. 거는 쪽(`D3D11RHICommandContext::setGraphicsUnorderedAccess`)이 같은 장치 질의로 같은 레지스터를 고른다.
        const bool bBehindTargets = inoutStage._targetFormat == RHIBackend::DirectX11 && capabilities._bVertexPipelineShaderWrites != SW_FALSE &&
                                    VectorUtil::findBy<&ShaderMacroDefine::_name>( inoutStage._listDefine, string_view( kGPUMessagesDefine ) ) != nullptr;
        if ( bBehindTargets )
            inoutStage._listDefine.push_back( ShaderMacroDefine::parse( kGPUMessagesBehindTargetsDefine ) );
    }

    ShaderCompileDesc RHIShaderRequest::resolveCompute( string_view shaderPath, string_view entryPoint, const vector<string>& listDefine, RHIBackend targetFormat )
    {
        ShaderCompileDesc desc{};
        desc._source       = ShaderSourceID{ shaderPath };
        desc._entryPoint   = string( ShaderStageInfo::resolveEntryPoint( entryPoint, ShaderStage::Compute ) );
        desc._stage        = ShaderStage::Compute;
        desc._targetFormat = targetFormat;
        ShaderMacroDefine::appendParsed( listDefine, desc._listDefine );
        return desc;
    }

    void RHIShaderRequest::appendGraphicsStages( RHIBackend targetFormat, const RHICapabilities& capabilities, const RHIPipelineStateDesc& desc, vector<ShaderCompileDesc>& inoutListShader )
    {
        RHIGraphicsShaderRequest request = resolveGraphics( desc, targetFormat, capabilities );
        for ( ShaderCompileDesc* pStage : request.collectStages() )
        {
            inoutListShader.push_back( std::move( *pStage ) );
        }
    }

    bool RHIShaderRequest::populateGraphicsStages( const RHIPipelineStateDesc& desc, RHIBackend targetFormat, const RHICapabilities& capabilities, RHICompiledGraphicsStages& outStages )
    {
        RHIGraphicsShaderRequest request = resolveGraphics( desc, targetFormat, capabilities );
        outStages                        = RHICompiledGraphicsStages{};
        outStages._numRenderTargets      = request._numRenderTargets;
        if ( desc._vertexShaderPath.empty() == false )
        {
            // 장치에 없는 선택 스테이지는 컴파일하기 전에 거절한다(WebGPU 는 단계 자체가 없고, Vulkan 은 장치 기능이 없을 수 있다 — 기동 때 채운 능력).
            const bool bOptionalUnsupported = ( request._bHasGeometryShader != SW_FALSE && capabilities._bGeometryStage == SW_FALSE ) ||
                                              ( request._bHasTessellation != SW_FALSE && capabilities._bTessellationStages == SW_FALSE );
            if ( bOptionalUnsupported )
            {
                SW_LOG_ERROR_ID( "RHI.PipelineOptionalStageUnsupported", "createPipelineState: the device has no geometry or tessellation stage - PSO '%#' is not created", desc._vertexShaderPath );
                return false;
            }
            // 붙는 스테이지는 collectStages 하나가 정하고, 컴파일 결과는 같은 스테이지의 칸에 싣는다.
            for ( ShaderCompileDesc* pStage : request.collectStages() )
            {
                const shared_ptr<const ShaderCompileResult> pResult = engine::getSubsystem<ShaderCacheSubsystem>().getOrCompile( *pStage );
                if ( pResult->_bSuccess == false || pResult->_bytecode.empty() ) // 빈 바이트코드는 실패다 — 스테이지가 있는지는 `isPresent` 하나가 답한다
                {
                    const utf8* const pStageTag  = ShaderStageInfo::find( pStage->_stage )._pTag;
                    const bool        bMainStage = pStage->_stage == ShaderStage::Vertex || pStage->_stage == ShaderStage::Pixel;
                    if ( bMainStage )
                        SW_LOG_WARNING_ID( "RHI.PipelineShaderCompileFailed", "createPipelineState: %# shader compile failed '%#'", pStageTag, desc._vertexShaderPath );
                    else
                        SW_LOG_ERROR_ID( "RHI.PipelineOptionalStageCompileFailed", "createPipelineState: optional stage %# compile failed '%#'", pStageTag, desc._vertexShaderPath );
                    return false;
                }
                RHIShaderRequestInternal::getOutputStage( outStages, pStage->_stage ) = RHICompiledShaderStage{ pResult->_bytecode, pStage->_entryPoint }; // 스테이지가 바이트를 가져간다 — 캐시의 한 벌에서 한 번만 베낀다
            }
            // 정점 리플렉션이 실패하면 끊는다 — 빈 결과로 물러나면 속성 마스크가 0 이라 정점 입력 없는 PSO 가 조용히 선다.
            // 리플렉션의 출처는 바이트코드와 같다(쿠킹본 정책은 매니페스트 — 배포본에는 DXIL 리플렉터(`dxcompiler.dll`)가 없다).
            const shared_ptr<const ShaderReflectionData> pReflected = engine::getSubsystem<ShaderCacheSubsystem>().acquireReflection( request._vertex );
            if ( pReflected == nullptr )
            {
                SW_LOG_ERROR_ID( "RHI.PipelineVertexReflectionFailed", "createPipelineState: vertex shader reflection failed '%#'", desc._vertexShaderPath );
                return false;
            }
            outStages._consumedAttributeMask     = computeConsumedVertexAttributeMask( *pReflected );
            outStages._vertexSlotMask            = toVertexSlotMask( outStages._consumedAttributeMask );
            outStages._vertex._rootConstantBytes = pReflected->findRootConstantBytes();
            for ( RHICompiledShaderStage* pStage : { &outStages._vertex, &outStages._pixel, &outStages._geometry, &outStages._hull, &outStages._domain } )
            {
                RHIShaderRequestInternal::recordRequiredFeatures( *pStage, targetFormat );
            }
            for ( RHICompiledShaderStage* pStage : { &outStages._pixel, &outStages._geometry, &outStages._hull, &outStages._domain } )
            {
                RHIShaderRequestInternal::recordRootConstantBytes( *pStage, targetFormat );
            }
        }
        if ( desc._computeShaderPath.empty() == false )
        {
            if ( populateComputeStage( desc._computeShaderPath, desc._computeEntryPoint, desc._listShaderDefine, targetFormat, outStages._compute ) == false )
                return false;
        }
        return true;
    }

    bool RHIShaderRequest::populateComputeStage( string_view shaderPath, string_view entryPoint, const vector<string>& listDefine, RHIBackend targetFormat, RHICompiledShaderStage& outStage )
    {
        const ShaderCompileDesc                     csDesc    = resolveCompute( shaderPath, entryPoint, listDefine, targetFormat );
        const shared_ptr<const ShaderCompileResult> pCSResult = engine::getSubsystem<ShaderCacheSubsystem>().getOrCompile( csDesc );
        if ( pCSResult->_bSuccess == false || pCSResult->_bytecode.empty() )
        {
            SW_LOG_ERROR_ID( "RHI.ComputeShaderCompileFailed", "createComputePipelineState: compute shader compile failed '%#'", shaderPath );
            return false;
        }
        // 스레드 그룹 크기는 셰이더가 정본이다 — 공급자(쿠킹 매니페스트 · 실행 중 리플렉션)에서 받고, 못 읽으면 PSO 를 만들지 않는다(그룹 수를 짐작하지 않는다).
        const shared_ptr<const ShaderReflectionData> pReflection = engine::getSubsystem<ShaderCacheSubsystem>().acquireReflection( csDesc );
        if ( pReflection == nullptr || pReflection->_groupSize.isValid() == false )
        {
            SW_LOG_ERROR_ID( "RHI.ComputeReflectionFailed", "createComputePipelineState: compute shader '%#' [%#] has no thread group size in its reflection", shaderPath, csDesc._entryPoint.c_str() );
            return false;
        }
        outStage                    = RHICompiledShaderStage{ pCSResult->_bytecode, csDesc._entryPoint, pReflection->_groupSize };
        outStage._groupSharedBytes  = pReflection->_groupSharedBytes;
        outStage._rootConstantBytes = pReflection->findRootConstantBytes();
        RHIShaderRequestInternal::recordRequiredFeatures( outStage, targetFormat );
        return true;
    }

    uint32 RHIShaderRequest::computeConsumedVertexAttributeMask( const ShaderReflectionData& vertexReflection )
    {
        static_assert( constant::render::kVertexAttributeCount <= 32u, "정점 속성 마스크가 uint32 를 넘는다" );
        uint32 mask{ 0 };
        for ( uint32 attributeIndex = 0; attributeIndex < constant::render::kVertexAttributeCount; ++attributeIndex )
        {
            for ( const ShaderVertexInputInfo& input : vertexReflection._listVertexInput )
            {
                // 시맨틱 이름으로 대조한다 — DX 리플렉션의 location(시그니처 레지스터)은 선언 순서라 위치만 받는 셰이더(VertexPositionInput)에서 표의 칸과 다르다.
                // 두 형식 표의 시맨틱은 같다. 시맨틱 인덱스는 표에 하나뿐이라(TEXCOORD0) 보지 않는다.
                if ( StringUtil::equals( input._semantic, constant::render::arrPackedMeshVertexAttribute[attributeIndex]._pSemanticName, TextCase::IgnoreCase ) == false )
                    continue;
                mask |= ( 1u << attributeIndex );
                break;
            }
        }
        return mask;
    }

    uint32 RHIShaderRequest::toVertexSlotMask( uint32 attributeMask )
    {
        uint32 slotMask{ 0 };
        for ( uint32 attributeIndex = 0; attributeIndex < constant::render::kVertexAttributeCount; ++attributeIndex )
        {
            if ( ( attributeMask & ( 1u << attributeIndex ) ) != 0 )
                slotMask |= 1u << constant::render::arrPackedMeshVertexAttribute[attributeIndex]._inputSlot;
        }
        return slotMask;
    }
} // namespace sw
