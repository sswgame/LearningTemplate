#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Resource/FrameDecals.h"

#include "Core/Algorithm/ContainerUtil.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHIUploadPhase.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderFramePacket.h"
#include "Engine/Rendering/Renderer/Frame/Resource/PathTextureSet.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderView.h"

namespace sw
{
    void FrameDecals::prepare( const RHIUploadPhase& phase, const RenderFramePacket& packet, bool bHasDecalPass, PathTextureSet& inoutPathTextures )
    {
        _listDraw.clear();
        if ( bHasDecalPass == false || packet._listDecal.empty() )
            return;
        IRHIDevice& device = phase.getDevice();
        _listUploadScratch.clear();
        // 이번 프레임에 그리는 뷰(주 시점 · 그리는 추가 뷰)의 절두체. 컬링을 멈춘 진단 실행(`_bFreezeCulling`)은 거르지 않는다 — 멈춘 절두체로 패스를 고르는 쪽과 목록이 어긋나지 않게.
        vector<Frustum>& listViewFrustum = _listFrustumScratch;
        const bool       bCullToViews    = packet._settings._bFreezeCulling == SW_FALSE;
        if ( bCullToViews )
            RenderViewRequest::collectDrawnFrustums( packet._viewProj, packet._listView, listViewFrustum );
        for ( const DecalDrawData& decal : packet._listDecal )
        {
            // 텍스처를 적었는데 아직 읽는 중이면 이 프레임은 그 데칼을 빼고 그린다(흰색 · 평평한 노멀로 대신 그리지 않는다).
            const Texture2D* pAlbedo        = decal._albedoTexture.isSet() ? inoutPathTextures.requestReady( decal._albedoTexture, "decal albedo" ) : nullptr;
            const Texture2D* pNormal        = decal._normalTexture.isSet() ? inoutPathTextures.requestReady( decal._normalTexture, "decal normal" ) : nullptr;
            const bool       bAlbedoPending = decal._albedoTexture.isSet() && pAlbedo == nullptr;
            const bool       bNormalPending = decal._normalTexture.isSet() && pNormal == nullptr;
            if ( bAlbedoPending || bNormalPending )
                continue;
            Draw draw;
            draw._element._world = decal._world;
            if ( bCullToViews && draw._element.overlapsAny( listViewFrustum ) == false )
                continue; // 어느 뷰에도 닿지 않는다 — 덮을 픽셀이 없다(텍스처는 위에서 청해 쥐고 있다)
            draw._element._worldToLocal = decal._worldToLocal;
            draw._element._color        = decal._color;
            draw._element._surface      = decal._surface;
            draw._element._channels     = decal._channels;
            draw._renderLayerMask       = decal._renderLayerMask;
            if ( pAlbedo != nullptr )
            {
                draw._arrTextureSRV[0]       = pAlbedo->getSRV();
                draw._element._albedoTexture = Texture2D::getMaterialTextureIndex( device, pAlbedo->getSRV(), 0, pAlbedo );
            }
            if ( pNormal != nullptr )
            {
                draw._arrTextureSRV[1]       = pNormal->getSRV();
                draw._element._normalTexture = Texture2D::getMaterialTextureIndex( device, pNormal->getSRV(), 1, pNormal );
            }
            _listDraw.push_back( draw );
            _listUploadScratch.push_back( draw._element );
        }
        // 데칼 원소는 객체 빈도 데이터라 패스 상수(그리기마다 슬롯)가 아니라 구조 버퍼 하나로 프레임에 한 번 올린다 — Decal 패스는 인스턴스 그리기로 읽는다(유니티 URP 데칼 인스턴싱과 같은 꼴).
        const uint32 decalCount = static_cast<uint32>( _listDraw.size() );
        if ( decalCount == 0 )
            return;
        if ( _buffer.ensureCapacity( &device, static_cast<uint32>( sizeof( GPUDecal ) ), decalCount, kRHIStructuredReadUsage, true, false, nullptr ) == false )
        {
            // ensureCapacity 가 크기와 usage 를 오류로 남겼다 — 원소 없이 그리지 않는다(Decal 패스가 버퍼가 없으면 데칼을 건너뛴다).
            _listDraw.clear();
            return;
        }
        // 못 올렸으면 이번 프레임은 데칼 없이 그린다(낡은 원소를 그리지 않는다). 다음 프레임이 다시 낸다.
        if ( _buffer.upload( phase, _listUploadScratch.data(), decalCount * static_cast<uint32>( sizeof( GPUDecal ) ) ) != RHISubmitResult::Accepted )
            _listDraw.clear();
    }

    void FrameDecals::release( IRHIDevice* pDevice )
    {
        _buffer.release( pDevice );
    }

    bool FrameDecals::overlapsView( const Frustum& frustum, uint32 viewLayerMask ) const
    {
        return ContainerUtil::containsIf( _listDraw, [&frustum, viewLayerMask]( const Draw& draw )
        { return draw.isInLayers( viewLayerMask ) && draw._element.overlaps( frustum ); } );
    }
} // namespace sw
