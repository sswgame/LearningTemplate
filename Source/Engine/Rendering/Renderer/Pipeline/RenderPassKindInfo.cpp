#include "pch.h"

#include "Engine/Rendering/Renderer/Pipeline/RenderPassKindInfo.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Rendering/Graphics/Debug/GPUMessageChannel.h"
#include "Engine/Rendering/Graphics/Debug/RenderDiagnostics.h"
#include "Engine/Rendering/Graphics/Material/MaterialPermutation.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompiler.h"

namespace sw
{
    static_assert( RenderPassKindTable::hasEveryKindOnce( RenderPassKindTable::makeRows() ), "RenderPassKindInfo 표에 종류마다 정확히 한 줄이 있어야 한다(빠짐 · 겹침)" );
    static_assert( RenderPassKindTable::isTableConsistent( kRenderPassKindTable ), "RenderPassKindInfo 표의 줄이 규칙을 어긴다" );

    void RenderPassKindInfo::reportOutOfRange( uint32 value )
    {
        reportFatalError( "RenderPassKind %# is outside the pass kind table (%# kinds) - a bad cast or a stale enum value reached the renderer", value, kRenderPassKindCount );
    }

    const MaterialPassFilter& RenderPassKindInfo::getDefaultMaterialFilter() const
    {
        // 표 값은 글자 상수라 처음 한 번 글로 옮겨 둔다 — 드로우 루프가 프레임마다 묻는다.
        static const vector<MaterialPassFilter> s_listFilter = []
        {
            vector<MaterialPassFilter> listFilter( kRenderPassKindCount );
            for ( uint32 typeIndex = 0; typeIndex < kRenderPassKindCount; ++typeIndex )
            {
                const RenderPassKindInfo& info = kRenderPassKindTable._arrRow[typeIndex];
                if ( info.getRequiredMaterialDefine() != nullptr )
                    listFilter[typeIndex]._requiredDefine = info.getRequiredMaterialDefine();
                if ( info.getExcludedMaterialDefine() != nullptr )
                    listFilter[typeIndex]._excludedDefine = info.getExcludedMaterialDefine();
            }
            return listFilter;
        }();
        return s_listFilter[static_cast<uint32>( _type )]; // 줄은 표에서만 나오므로 범위 안이다
    }

    bool RenderPassKindInfo::writesVelocityTo( RenderPassKind type, const RenderGraphPassDesc* pTargetDesc )
    {
        if ( pTargetDesc == nullptr || RenderPassKindInfo::find( type ).writesVelocity() == false )
            return false;
        return ContainerUtil::containsIf( pTargetDesc->_listResolvedColorOutput, []( const RenderGraphPassDesc::ResolvedAttachment& output )
        { return output._role == EngineTextureRole::Velocity; } );
    }

    RenderPassShaderSelection RenderPassKindInfo::selectShader( RenderPassKind type, const RenderGraphPassDesc* pPassDesc, const RenderGraphPassDesc* pTargetDesc,
                                                                const EngineDefaultAssets& engineDefaultAssets )
    {
        const RenderPassKindInfo& info = RenderPassKindInfo::find( type );

        RenderPassShaderSelection selection;
        if ( pPassDesc != nullptr && pPassDesc->_shaderPath.empty() == false )
            selection._shaderPath = pPassDesc->_shaderPath.path();
        else if ( info.getDefaultShader() != nullptr )
            selection._shaderPath = ( engineDefaultAssets.*info.getDefaultShader() ).get();

        if ( pPassDesc != nullptr )
            selection._listDefine = pPassDesc->_listPermutation;
        if ( info.getPassDefine() != nullptr )
        {
            const string passDefine{ info.getPassDefine() };
            VectorUtil::addUnique( selection._listDefine, passDefine );
        }
        // 씬 메시를 그리는 패스 PSO 는 머티리얼 없는 배치를 그린다 — 머티리얼 칸 0 을 적는다(에뮬은 칸 수가 없으면 머티리얼 칸 읽기가 정의되지 않는다).
        // 머티리얼 변형은 같은 이름을 머티리얼 칸 수로 바꾼다(MaterialPermutation::mergeDefine).
        if ( info.shouldDrawSceneMeshes() )
            selection._listDefine.push_back( MaterialPermutation::makeTextureCountDefine( 0 ) );
        // 화면 속도 — 출력 선언(데이터)이 정한다. 내부 슬롯은 대신 그리는 패스의 선언을 본다(컬러 포맷과 같은 근거).
        if ( RenderPassKindInfo::writesVelocityTo( type, pTargetDesc ) )
            selection._listDefine.push_back( kPassVelocityDefine );
        // 셰이더 메시지 — 대상 표지는 늘 붙어 대상 밖의 메시지가 컴파일 오류가 된다. 메시지 변형은 요구될 때만이다(Shipping 은 늘 없다).
        if ( info.isGPUMessageTarget() )
        {
            selection._listDefine.push_back( kGPUMessageTargetDefine );
            if ( GPUMessageChannel::isRequested() )
                selection._listDefine.push_back( kGPUMessagesDefine );
        }
        return selection;
    }

    RenderPassShaderStages RenderPassKindInfo::enumerateShaderStages( RenderPassKind type, const RenderGraphPassDesc* pPassDesc, const RenderGraphPassDesc* pTargetDesc,
                                                                      const vector<RenderPassAttachment>& listAttachment, const EngineDefaultAssets& engineDefaultAssets )
    {
        const RenderPassKindInfo&       info   = RenderPassKindInfo::find( type );
        const RenderPassShaderSelection shader = RenderPassKindInfo::selectShader( type, pPassDesc, pTargetDesc, engineDefaultAssets );
        RenderPassShaderStages          stages;
        if ( shader._shaderPath.empty() )
            return stages;
        const auto add = [&stages, &shader]( ShaderStage stage, string_view entryPoint )
        { stages._listStage.push_back( RenderPassShaderStage{ stage, shader._shaderPath, string( entryPoint ), shader._listDefine } ); };
        const auto resolvePassEntryPoint = [pPassDesc]( string RenderGraphPassDesc::* pEntryPoint, ShaderStage stage )
        { return ShaderStageInfo::resolveEntryPoint( pPassDesc != nullptr ? string_view( pPassDesc->*pEntryPoint ) : string_view{}, stage ); };

        if ( info.isComputePass() )
        {
            add( ShaderStage::Compute, resolvePassEntryPoint( &RenderGraphPassDesc::_computeEntryPoint, ShaderStage::Compute ) );
            return stages;
        }
        add( ShaderStage::Vertex, resolvePassEntryPoint( &RenderGraphPassDesc::_vertexEntryPoint, ShaderStage::Vertex ) );
        // 컬러 출력이 없는 패스(그림자 · 깊이 프리패스)는 픽셀 스테이지가 없다 — 그 위에 머티리얼 define 을 얹은 변형도 같은 판정을 물려받는다. 그림자 캐시 복원(kWritesPixelDepth)만 컬러 없이 픽셀 깊이를 쓴다.
        const bool   bDeclaredColor = info.getColorFormats() == nullptr && pTargetDesc != nullptr;
        const uint32 colorCount     = bDeclaredColor ? pTargetDesc->collectColorOutputFormats( listAttachment, nullptr, kMaxColorAttachments, info.getColorTargetCount() ) : info.getColorTargetCount();
        if ( colorCount > 0 || info.writesPixelDepth() )
            add( ShaderStage::Pixel, resolvePassEntryPoint( &RenderGraphPassDesc::_pixelEntryPoint, ShaderStage::Pixel ) );
        if ( pPassDesc == nullptr )
            return stages;
        // 선택 스테이지는 진입점을 적은 패스만 쓴다.
        if ( pPassDesc->_geometryEntryPoint.empty() == false )
            add( ShaderStage::Geometry, pPassDesc->_geometryEntryPoint );
        if ( pPassDesc->_hullEntryPoint.empty() == false )
            add( ShaderStage::Hull, pPassDesc->_hullEntryPoint );
        if ( pPassDesc->_domainEntryPoint.empty() == false )
            add( ShaderStage::Domain, pPassDesc->_domainEntryPoint );
        if ( pPassDesc->_implementation == RenderPassExecutionMode::Compute && info.hasComputeImplementation() )
        {
            RenderPassShaderSelection computeShader = pPassDesc->selectComputeShader( engineDefaultAssets );
            stages._computeImplementation           = RenderPassShaderStage{ ShaderStage::Compute, std::move( computeShader._shaderPath ),
                                                                             string( ShaderStageInfo::find( ShaderStage::Compute )._pEntryPoint ), std::move( computeShader._listDefine ) };
        }
        return stages;
    }

    void RenderPassKindInfo::appendWaveOperationDefine( RenderPassKind type, bool bWaveOperations, vector<string>& inoutListDefine )
    {
        if ( bWaveOperations || RenderPassKindInfo::find( type ).usesWaveOperations() == false )
            return;
        const string define{ kNoWaveOperationsDefine };
        VectorUtil::addUnique( inoutListDefine, define );
    }

    bool RenderPassKindInfo::isDiagnosticRequested( RenderPassKind type )
    {
        const RenderPassKindInfo& info = RenderPassKindInfo::find( type );
        if ( info.isDiagnostic() == false )
            return false;
        return RenderDiagnostics::get().*info._pDiagnosticRequest != SW_FALSE; // 배포본은 정책 기본값(끔)이라 PSO 도 디스패치도 없다
    }
} // namespace sw
