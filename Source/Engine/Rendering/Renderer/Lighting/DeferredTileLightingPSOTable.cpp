#include "pch.h"

#include "Engine/Rendering/Renderer/Lighting/DeferredTileLightingPSOTable.h"

#include "Core/Container/vector.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPipelineAsset.h"
#include "Engine/System/Config/EngineDefaultAssets.h"

namespace sw
{
    void DeferredTileLightingPSOTable::create( FramePSOManager& psoManager, const RenderPipelineAsset& pipeline, IRHIDevice& device )
    {
        for ( uint64& descHash : _arrDescHash )
        {
            descHash = 0;
        }
        // 조명 패스 서술 그대로(패스 PSO 가 적어 둔 서술)에 종류 define 과 타일 정점 진입점을 얹는다. 키는 서술체 지문이라 파이프라인마다 조명 서술이 달라도 섞이지 않는다.
        const RenderGraphPassDesc* pLighting = pipeline.findDeferredTilePass();
        RHIPipelineStateDesc       lightingDesc{};
        const bool                 bCapable = pLighting != nullptr && device.getCapabilities()._bGPUCulling != SW_FALSE;
        if ( bCapable == false || psoManager.getCache().tryGetDesc( psoManager.getPassPSO( *pLighting ), lightingDesc ) == false )
            return;
        const EngineDefaultAssets&   engineDefaultAssets = engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>();
        vector<RHIPipelineStateDesc> listDesc( kDeferredTileClassCount, lightingDesc );
        for ( uint32 tileClass = 0; tileClass < kDeferredTileClassCount; ++tileClass )
        {
            listDesc[tileClass]._listShaderDefine = pLighting->selectDeferredTileShader( tileClass, engineDefaultAssets )._listDefine;
            listDesc[tileClass]._vertexEntryPoint = kDeferredTileVertexEntryPoint;
        }
        psoManager.warmGraphicsShaders( listDesc );
        for ( uint32 tileClass = 0; tileClass < kDeferredTileClassCount; ++tileClass )
        {
            _arrDescHash[tileClass] = listDesc[tileClass].computeHash();
            (void)psoManager.getOrCreateGlobalPSO( listDesc[tileClass], "deferred lighting tile" ); // 못 만들면 이유를 남기고 0 을 적는다 — 조명은 풀스크린 한 장이다
        }
    }

    RHIPipelineStateHandle DeferredTileLightingPSOTable::find( const FramePSOManager& psoManager, uint32 tileClass ) const
    {
        const uint64 descHash = tileClass < kDeferredTileClassCount ? _arrDescHash[tileClass] : 0;
        return descHash != 0 ? psoManager.findGlobalPSO( descHash ) : RHIPipelineStateHandle{ 0 };
    }
} // namespace sw
