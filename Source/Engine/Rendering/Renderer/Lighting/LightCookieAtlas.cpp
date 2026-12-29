#include "pch.h"

#include "Engine/Rendering/Renderer/Lighting/LightCookieAtlas.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Rendering/Renderer/Lighting/GPULightBuffer.h"
#include "Engine/System/Config/EngineDefaultAssets.h"

namespace sw
{
    namespace
    {
        /** @brief 아틀라스 렌더 타깃의 이름입니다(텍스처 캐시 밖 — 렌더러가 소유한다). */
        constexpr string_view kAtlasName   = "lightcookieatlas";
        constexpr RHIFormat   kAtlasFormat = RHIFormat::R8G8B8A8_UNORM;
    } // namespace

    RHIPipelineStateDesc LightCookieAtlas::makeCellPSODesc()
    {
        return RHIPipelineStateDesc::makeFullScreen( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>()._shaderFullscreenBlit.get(), kAtlasFormat, 1 );
    }

    void LightCookieAtlas::ensurePSO( FramePSOManager& psoManager, bool bHasCookies )
    {
        _cellPSO = bHasCookies ? psoManager.requestGlobalPSO( makeCellPSODesc(), "2D light cookie atlas" )._pso : RHIPipelineStateHandle{ 0 };
    }

    LightCookieAtlas::LightCookieAtlas() = default;

    LightCookieAtlas::~LightCookieAtlas() = default;

    void LightCookieAtlas::computeCellRect( uint32 cell, uint32& outX, uint32& outY, uint32& outSize )
    {
        outSize = shaderslot::kLightCookieAtlasSize / shaderslot::kLightCookieCellsPerRow;
        outX    = ( cell % shaderslot::kLightCookieCellsPerRow ) * outSize;
        outY    = ( cell / shaderslot::kLightCookieCellsPerRow ) * outSize;
    }

    uint32 LightCookieAtlas::findFreeCell() const
    {
        for ( uint32 cell = 0; cell < shaderslot::kLightCookieCellCount; ++cell )
        {
            if ( ContainerUtil::containsIf( _listEntry, [cell]( const Entry& entry )
            { return entry._cell == cell; } ) == false )
                return cell;
        }
        return shaderslot::kLightCookieCellCount;
    }

    const Texture2D* LightCookieAtlas::findAtlas() const
    {
        return ( _atlas != nullptr && _atlas->isRHIValid() ) ? _atlas.get() : nullptr;
    }

    void LightCookieAtlas::assignCells( IRHIDevice* pDevice, const vector<GPULightCookie>& listCookie, vector<GPULight>& inoutListLight )
    {
        _bHasCookies         = SW_FALSE;
        TextureCache* pCache = AssetManager::findAssetCache<TextureCache>( engine::EngineScopeUtil::findSubsystem<AssetManager>() );
        if ( pDevice == nullptr || pCache == nullptr )
            return;
        for ( Entry& entry : _listEntry )
        {
            entry._bUsed = SW_FALSE;
        }

        // 크기 · 포맷이 고정이라 한 장치에서 한 번 못 만들면 다시 해도 같다. 장치를 놓을 때(`release`) 다시 시도한다.
        const bool bAtlasMissing = listCookie.empty() == false && _atlas == nullptr;
        if ( bAtlasMissing && _atlasCreate.canAttempt() )
        {
            _atlas = make_unique<Texture2D>();
            if ( _atlas->createRenderTarget( pDevice, kAtlasName, shaderslot::kLightCookieAtlasSize, shaderslot::kLightCookieAtlasSize, kAtlasFormat,
                                             RenderTargetColorSpace::Linear ) ==
                 false )
            {
                SW_LOG_ERROR_ID( "LightCookieAtlas.AtlasNotCreated", "The light cookie atlas render target could not be created - cookie lights draw without cookies" );
                _atlas.reset();
                _atlasCreate.record( RHISubmitResult::Rejected );
            }
        }
        const Texture2D* pAtlas = findAtlas();
        // 디바이스가 바뀌어 아틀라스를 새로 만들었으면 내용이 비었다 — 모든 칸을 다시 그린다.
        const RHITextureHandle atlasHandle = pAtlas != nullptr ? pAtlas->getHandle() : RHITextureHandle{ 0 };
        if ( atlasHandle != _drawnAtlasHandle )
        {
            for ( Entry& entry : _listEntry )
            {
                entry._drawnHandle = RHITextureHandle{ 0 };
            }
        }
        _drawnAtlasHandle = atlasHandle;

        const auto isDrawable = [pAtlas, &inoutListLight]( const GPULightCookie& cookie )
        { return pAtlas != nullptr && cookie._lightIndex < inoutListLight.size(); };
        const auto findEntry = [this]( const GPULightCookie& cookie )
        { return VectorUtil::findIf( _listEntry, [&cookie]( const Entry& entry )
          { return entry._path == cookie._texturePath; } ); };
        for ( const GPULightCookie& cookie : listCookie )
        {
            Entry* pEntry = isDrawable( cookie ) ? findEntry( cookie ) : nullptr;
            if ( pEntry != nullptr )
                pEntry->_bUsed = SW_TRUE;
        }
        // 안 쓰인 쿠키는 칸과 텍스처를 돌려준다. 새 쿠키가 칸을 찾기 전에 비워야, 쿠키 묶음이 통째로 바뀌는 프레임(씬 전환)에 칸이 다 차 있어도 거짓 "칸 부족" 이 나지 않는다.
        VectorUtil::removeIf( _listEntry, []( const Entry& entry )
        { return entry._bUsed == SW_FALSE; } );

        bool bOverflow = false;
        for ( const GPULightCookie& cookie : listCookie )
        {
            if ( isDrawable( cookie ) == false )
                continue;
            Entry* pEntry = findEntry( cookie );
            if ( pEntry == nullptr )
            {
                const uint32 cell = findFreeCell();
                if ( cell >= shaderslot::kLightCookieCellCount )
                {
                    if ( _bOverflowReported == SW_FALSE && bOverflow == false )
                    {
                        SW_LOG_ERROR_ID( "LightCookieAtlas.CellsExhausted", "Light cookies need more than %# atlas cells ('%#' has none) - that light draws without its cookie",
                                         shaderslot::kLightCookieCellCount, cookie._texturePath.c_str() );
                    }
                    bOverflow = true;
                    continue;
                }
                // 렌더 스레드는 디스크를 기다리지 않는다 — 요청만 내고, 업로드는 이 스레드의 펌프(`TextureCache::completePendingLoads`)가 한다.
                Entry entry{};
                entry._path = cookie._texturePath;
                entry._load = pCache->request( cookie._texturePath.view(), TaskExecutionThread::Worker, TextureStreamingGroup::NeverStream );
                entry._cell = cell;
                _listEntry.push_back( std::move( entry ) );
                pEntry = &_listEntry.back();
            }
            if ( pEntry->_load.hasFailed() && pEntry->_bFailureReported == SW_FALSE )
            {
                SW_LOG_ERROR_ID( "LightCookieAtlas.CookieLoadFailed", "Light cookie '%#' could not be loaded (%#) - that light draws without its cookie", cookie._texturePath.c_str(),
                                 pEntry->_load.getError().c_str() );
                pEntry->_bFailureReported = SW_TRUE;
            }
            const Texture2D* pReady = pEntry->findReadyTexture();
            if ( pReady == nullptr )
                continue; // 읽는 중이거나 못 읽었다 — 칸 번호를 적지 않아 그 빛은 쿠키 없이 그린다
            if ( _cellPSO == nullptr && pReady->getHandle() != pEntry->_drawnHandle )
                continue; // 칸을 그릴 PSO 가 아직 없다 — 그리지 않은 칸을 빛이 읽지 않게 한다
            inoutListLight[cookie._lightIndex]._extra._w = static_cast<float32>( pEntry->_cell );
            _bHasCookies                                 = SW_TRUE;
        }
        // 부족이 풀린 뒤 다시 모자라면 또 알린다. 모자란 동안은 한 번만 남긴다.
        _bOverflowReported = bOverflow ? SW_TRUE : SW_FALSE;

        if ( _cellPSO == nullptr )
            return; // 그린 핸들을 적지 않는다 — PSO 가 선 프레임에 아래 목록에 오른다
        // 그릴 칸 — 새 칸, 텍스처가 다시 읽힌 칸(핸들이 바뀜), 아틀라스가 새로 만들어진 프레임의 모든 칸.
        for ( Entry& entry : _listEntry )
        {
            const Texture2D* pTexture = entry.findReadyTexture();
            if ( pTexture == nullptr )
                continue;
            const RHITextureHandle handle = pTexture->getHandle();
            // 내용이 바뀌면(밉 올리기 · 핫 리로드 · 장치 교체) 텍스처 핸들이 바뀐다 — SRV 번호는 그대로라 핸들로 견준다. 전역 다시 읽기 세대는 보지 않는다.
            const bool bChanged = handle != entry._drawnHandle;
            const bool bRedraw  = bChanged || entry._bRedrawNextFrame == SW_TRUE;
            if ( bRedraw && handle != nullptr )
            {
                _listPendingDraw.push_back( CellDraw{ entry._cell, pTexture } );
                entry._drawnHandle = handle;
                // 블릿은 쿠키를 SRV 번호로 읽는다. 로드 때 예약한 번호를 업로드가 다시 묶으면 셰이더 가시 사본은 다음 프레임부터 새 텍스처라(D3D12 · Vulkan),
                // 이번 블릿은 로드 중 자리 텍스처를 구웠을 수 있다 — 다음 프레임에 한 번 더 그린다.
                entry._bRedrawNextFrame = bChanged ? SW_TRUE : SW_FALSE;
            }
        }
    }

    void LightCookieAtlas::release( IRHIDevice* pDevice )
    {
        _listEntry.clear(); // 핸들이 쥔 참조를 놓는다
        _listPendingDraw.clear();
        if ( _atlas != nullptr && pDevice != nullptr )
            _atlas->releaseRHI( pDevice );
        _atlas.reset();
        _cellPSO          = nullptr;
        _drawnAtlasHandle = nullptr;
        _bHasCookies      = SW_FALSE;
        _atlasCreate.reset();
    }
} // namespace sw
