/**
 * @file HZBOcclusion.cpp
 * @brief 뷰마다의 HZB 피라미드 짓기와 GPU 컬링의 가림 판정 상수 · 주 시점 가림 타일 되읽기입니다(헤더 머리말 참고).
 * @details 가림 판정: 컬링(gpu_cull.hlsl)이 절두체를 통과한 인스턴스의 경계 상자를 피라미드의 깊이를 그린 뷰-투영으로 옮겨, 사각형이 한 축 발자국 텍셀(설정 `_footprintTexels`)
 *          안에 드는 가장 고운 밉에서 덮는 텍셀의 최대 깊이보다 모두 멀면 그리지 않는다 — 큰 물체는 굵은 밉에서 판정한다(언리얼 HZB 가림 · Adria 의 2 단계 HZB 와 같은 모양).
 *          예전 가림 타일(16 px 밉 한 단)은 화면에서 타일 8 x 8 을 넘게 덮는 큰 물체를 판정하지 못했다.
 *          주 시점의 16 px 밉은 GPU 컬링 말고 게임 스레드도 쓴다 — `requestReadback` 이 그 밉의 최대 깊이(가림 타일 버퍼)를 `AsyncBufferReadback` 으로 몇 프레임 늦게 되읽어
 *          `OcclusionTileMailbox` 에 올리면 `RenderViewCollector` 가 모니터(보임 오브젝트)의 구를 판정한다(언리얼 `WasRecentlyRendered`).
 * @note 가림 판정은 기본 끔이다(`-gv_occlusionCulling`, 프레임 설정 사본으로 받는다). 켰을 때의 모양(2 단계 · 문턱)은 엔진 설정 `_render._occlusionCulling` 이다.
 */
#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Execute/HZBOcclusion.h"

#include "Core/Log/LogOnce.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPUCullShader.h"
#include "Engine/Rendering/Renderer/Frame/Execute/ViewGraphResource.h"
#include "Engine/Rendering/Renderer/Frame/View/FrameViewTarget.h"
#include "Engine/Rendering/Renderer/Frame/View/HZBLayout.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraphImportedResourceTable.h"
#include "Engine/System/Config/OcclusionCullingSettings.h"

namespace sw
{
    namespace
    {
        static_assert( ( 1u << ( HZBLayout::kTileMip + 1u ) ) == HZBLayout::kOcclusionTileSize, "16 px 밉의 텍셀 하나가 가림 타일 한 변이어야 한다(hzb_build.hlsl kTileMip)" );
    } // namespace

    void HZBOcclusion::ensurePlaceholder( IRHIDevice* pDevice )
    {
        // 컬링 디스패치의 t2 자리표 — 가림을 보지 않는 슬롯도 빈 슬롯으로 디스패치하지 않는다(DX12 는 빈 디스크립터를 읽으면 폴트). 깊이 1 은 아무것도 가리지 않는다.
        constexpr float32 kFarDepth[2] = { 1.0f, 1.0f };
        if ( _placeholder.ensureCapacity( pDevice, sizeof( kFarDepth ), 1, kRHIStructuredReadUsage, true, false, kFarDepth ) == false )
            SW_LOG_ERROR_ID( "HZBOcclusion.FailedCreatePlaceholder", "Failed to create the HZB placeholder - GPU culling binds no buffer at t2" );
    }

    void HZBOcclusion::release( IRHIDevice* pDevice )
    {
        _placeholder.release( pDevice );
        _readback.shutdown();
        _mailbox.clear();
    }

    void HZBOcclusion::registerFrameResources( RenderGraphImportedResourceTable& table, uint32 viewSlot, const FrameViewTarget& target )
    {
        if ( target._depthHistory.hasHZB() == false )
            return;
        // 프레임 시작의 상태는 셰이더 읽기다(지난 프레임 컬링 · 반사가 읽었다) — 아니어도 첫 사용(짓기, UAV)이 달라 전이는 늘 나간다.
        table.registerBuffer( ViewGraphResource::getHZB()._name, viewSlot, target._depthHistory._hzb, RenderGraphAccess::ShaderRead );
        table.registerBuffer( ViewGraphResource::getOcclusionTiles()._name, viewSlot, target._depthHistory._occlusionTiles, RenderGraphAccess::ShaderRead );
    }

    bool HZBOcclusion::record( const RenderGraphPassContext& graphContext, uint32 viewSlot, const ComputePipeline& pipeline, uint32 depthWidth, uint32 depthHeight,
                               const float4x4& viewProj, bool bWriteTiles, FrameViewTarget& target ) const
    {
        target._depthHistory._bHZBValid = SW_FALSE;
        // 버퍼가 없는 뷰는 등록하지 않았다(`registerFrameResources`) 짓지 않는다. 있는데 선언 · 등록이 없으면 그래프가 전이를 내지 않았으므로 짓지 않는다(오류는 문맥이 남겼다).
        // 프레임 패스는 파이프라인 XML 의 `HZBBuild` 가, 뷰 패스는 부르는 패스 종류가 두 이름을 UAV 로 선언한다.
        const RenderGraphBufferUAV pyramid     = ViewGraphResource::getHZB();
        const bool                 bHasBuffers = target._depthHistory.hasHZB();
        const bool                 bDeclared   = bHasBuffers && graphContext.getBuffer( pyramid, viewSlot ) != nullptr && graphContext.getBuffer( ViewGraphResource::getOcclusionTiles(), viewSlot ) != nullptr;
        if ( graphContext.getCommandList() == nullptr || bDeclared == false )
            return false;
        IRHIPassCommandList& cmd    = *graphContext.getCommandList();
        const HZBLayout      layout = HZBLayout::make( depthWidth, depthHeight );
        const bool           bReady = pipeline.isValid() && target._depthHistory._copy.isValid();
        if ( bReady == false || layout._mipCount == 0 )
            return false;
        if ( layout._texelCount > target._depthHistory._hzb._capacityElements )
        {
            // 버퍼는 풀(텍스처) 크기의 배치로 만든다(`FrameViewResources::ensureHZB`) — 사각형은 그보다 크지 않다. 여기 오면 두 곳의 크기가 어긋났다.
            SW_LOG_ERROR_ONCE_ID( "HZBOcclusion.PyramidOverCapacity", "HZB pyramid for %#x%# needs %# texels but the buffer holds %# - this view builds no HZB", depthWidth, depthHeight,
                                  layout._texelCount, target._depthHistory._hzb._capacityElements );
            return false;
        }

        // 깊이 사본은 방금 RT 로 썼고 복사 풀스크린이 끝에 RW 텍스처 상태로 넘겨 두었다(`FramePassExecutor::recordDepthHistory` · `recordSceneDepthHZB` — 짓는 세 자리 모두 그 복사 뒤다).
        ComputeShaderParameters<HZBBuildShader> parameters;
        parameters._hzb        = target._depthHistory._hzb._uav;
        parameters._tileDepths = target._depthHistory._occlusionTiles._uav;
        if ( parameters.apply( cmd, pipeline ) == false )
            return false;
        shadermath::HZBBuildRootConstants constants{};
        constants._depthIndex  = cmd.bindComputeRWTexture( HZBBuildShader::kDepthHistorySlot, target._depthHistory._copy._uav );
        constants._depthWidth  = depthWidth;
        constants._depthHeight = depthHeight;
        constants._tileColumns = bWriteTiles ? target._depthHistory._occlusionColumns : 0u;
        constants._tileRows    = bWriteTiles ? target._depthHistory._occlusionRows : 0u;
        for ( uint32 mip = 0; mip < layout._mipCount; ++mip )
        {
            // 밉 m 은 밉 m-1 을 읽는다 — 앞 디스패치의 쓰기가 끝나야 한다(같은 버퍼라 상태 전이로는 알 수 없다).
            if ( mip > 0 )
                graphContext.uavBarrier( pyramid, viewSlot );
            constants._mip               = mip;
            const HZBLayout::Mip& level  = layout._arrMip[mip];
            const bool            bTiles = mip == HZBLayout::kTileMip && constants._tileColumns > 0;
            const uint32          countX = bTiles && target._depthHistory._occlusionColumns > level._width ? target._depthHistory._occlusionColumns : level._width;
            const uint32          countY = bTiles && target._depthHistory._occlusionRows > level._height ? target._depthHistory._occlusionRows : level._height;
            cmd.setComputeRootConstants( sizeof( constants ) / sizeof( uint32 ), &constants, 0 );
            cmd.dispatchThreads( countX, countY, 1 );
        }
        target._depthHistory._hzbLayout   = layout;
        target._depthHistory._hzbViewProj = viewProj;
        target._depthHistory._bHZBValid   = SW_TRUE;
        return true;
    }

    shared_ptr<OcclusionTileSnapshot> HZBOcclusion::allocateSnapshot()
    {
        // 사본은 도착하는 프레임마다 나온다. 우편함 · 게임 스레드가 놓은(use_count 1 = 풀만 든) 사본의 `_listTileDepth` 용량을 되써 프레임당 힙 할당 둘(제어 블록 · 타일 배열)을 없앤다.
        // 풀만 든 사본은 우편함이 건네 줄 수 없어(건네는 쪽은 우편함 포인터를 복사한다) 읽는 쪽과 경합하지 않는다.
        for ( const shared_ptr<OcclusionTileSnapshot>& pPooled : _listSnapshotPool )
        {
            if ( pPooled.use_count() == 1 )
                return pPooled;
        }
        _listSnapshotPool.push_back( make_shared<OcclusionTileSnapshot>() );
        return _listSnapshotPool.back();
    }

    void HZBOcclusion::requestReadback( IRHICommandList& cmd, IRHIDevice* pDevice, bool bEnabled, const FrameViewTarget& view )
    {
        // 켜져 있지 않으면 고리를 비워 둔다(읽기 버퍼를 만들지 않는다). 켰다 끄면 남은 사본도 치운다.
        const bool bReadable = bEnabled && pDevice != nullptr;
        if ( bReadable == false )
        {
            if ( _readback.isInitialized() )
            {
                _readback.shutdown();
                _mailbox.clear();
            }
            return;
        }

        // 먼저 도착한 사본을 우편함에 올린다. 요청 때 기록을 버리는 프레임이었으면 올리지 않고 비운다.
        vector<uint8>&            bytes  = _listScratchReadbackByte;
        uint64                    serial = 0;
        const ReadbackMeta* const pMeta  = _readback.takeLatest( bytes, serial );
        if ( pMeta != nullptr )
        {
            const ReadbackMeta& meta = *pMeta;
            if ( meta._bValid == SW_FALSE )
            {
                _mailbox.clear();
            }
            else
            {
                shared_ptr<OcclusionTileSnapshot> pSnapshot = allocateSnapshot();
                pSnapshot->_viewProj                        = meta._viewProj;
                pSnapshot->_columns                         = meta._columns;
                pSnapshot->_rows                            = meta._rows;
                pSnapshot->_tileSize                        = HZBLayout::kOcclusionTileSize;
                pSnapshot->_depthWidth                      = meta._depthWidth;
                pSnapshot->_depthHeight                     = meta._depthHeight;
                pSnapshot->_serial                          = serial;
                // 타일마다 (최소, 최대) 깊이다(hzb_build.hlsl).
                const size_t tileCount = bytes.size() / sizeof( float2 );
                pSnapshot->_listTileDepth.resize( tileCount );
                pSnapshot->_listTileMinDepth.resize( tileCount );
                for ( size_t tile = 0; tile < tileCount; ++tile )
                {
                    float2 minMax{};
                    Memory::copy( &minMax, bytes.data() + tile * sizeof( float2 ), sizeof( float2 ) );
                    pSnapshot->_listTileMinDepth[tile] = minMax._x;
                    pSnapshot->_listTileDepth[tile]    = minMax._y;
                }
                if ( pSnapshot->isValid() )
                    _mailbox.publish( std::move( pSnapshot ) );
                else
                    _mailbox.clear();
            }
        }

        // 이번 프레임에 타일을 짓지 않았으면 복사할 것이 없다. 격자 크기가 바뀌었으면 읽기 버퍼를 다시 만든다.
        if ( view._depthHistory._bOcclusionTilesThisFrame == SW_FALSE || view._depthHistory._occlusionTiles.isValid() == false )
            return;
        const uint32 elementCount = view._depthHistory._occlusionColumns * view._depthHistory._occlusionRows;
        const bool   bResized     = _readback.isInitialized() && _readback.getElementCount() != elementCount;
        if ( bResized )
        {
            _readback.shutdown();
            _mailbox.clear();
        }
        if ( _readback.isInitialized() == false && _readback.initialize( pDevice, sizeof( float2 ), elementCount ) == false )
            return; // 만들지 못했다 — 이유는 initialize 가 남겼다. 가림을 보지 않는 채로 둔다.

        ReadbackMeta meta{};
        meta._viewProj    = view._depthHistory._hzbViewProj;
        meta._columns     = view._depthHistory._occlusionColumns;
        meta._rows        = view._depthHistory._occlusionRows;
        meta._depthWidth  = static_cast<float32>( view._depthHistory._hzbLayout._depthWidth ); // 타일을 지은 사각형과 같다(지난 사각형)
        meta._depthHeight = static_cast<float32>( view._depthHistory._hzbLayout._depthHeight );
        meta._bValid      = view._bHistoryReset == SW_FALSE ? SW_TRUE : SW_FALSE;
        // 프레임 그래프가 끝나 타일은 등록 접근(셰이더 읽기, `registerFrameResources`)이다. 복사 뒤에도 그 상태로 되돌린다.
        if ( _readback.request( cmd, view._depthHistory._occlusionTiles._buffer, RHIBufferState::ShaderResource, meta ) == false )
            return; // 읽기 버퍼가 모두 쓰이는 중이다. 이 프레임은 건너뛰고 다음 프레임이 다시 요청한다(기다리지 않는다).
    }

    bool HZBOcclusion::usesOcclusion( const FrameViewTarget& view )
    {
        return view._depthHistory._bHZBValid == SW_TRUE && view._depthHistory._hzbLayout._mipCount > 0;
    }

    void HZBOcclusion::fillCullParams( const FrameViewTarget& view, const OcclusionCullingSettings& config, shadermath::GPUCullView& inoutParams )
    {
        const bool bOccludes       = usesOcclusion( view );
        inoutParams._hzbControl[3] = bOccludes ? config._footprintTexels : 0u;
        if ( bOccludes == false )
            return;
        inoutParams._hzbViewProj   = view._depthHistory._hzbViewProj;
        inoutParams._hzbControl[0] = view._depthHistory._hzbLayout._depthWidth;
        inoutParams._hzbControl[1] = view._depthHistory._hzbLayout._depthHeight;
        inoutParams._hzbControl[2] = view._depthHistory._hzbLayout._mipCount;
        inoutParams._hzbDepthBias  = config._depthBias;
    }
} // namespace sw
