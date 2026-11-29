#include "pch.h"

#include "Engine/Renderer/Lighting/Light2DCookieAtlas.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Graphics/RHI/RHIPipelineStateDesc.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Graphics/Shader/Compile/ShaderCompiler.h"
#include "Engine/Graphics/Texture/Texture2D.h"
#include "Engine/Graphics/Texture/TextureCache.h"
#include "Engine/Renderer/Lighting/GPULightBuffer.h"

namespace sw
{
    RHIPipelineStateDesc Light2DCookieAtlas::makeCellPSODesc( const string& shaderPath, RHIFormat atlasFormat )
    {
        RHIPipelineStateDesc desc{};
        desc._vertexShaderPath               = shaderPath;
        desc._pixelShaderPath                = shaderPath;
        desc._vertexEntryPoint               = string( ShaderStageInfo::resolveEntryPoint( string_view{}, ShaderStage::Vertex ) );
        desc._pixelEntryPoint                = string( ShaderStageInfo::resolveEntryPoint( string_view{}, ShaderStage::Pixel ) );
        desc._numRenderTargets               = 1;
        desc._arrRTVFormat[0]                = atlasFormat;
        desc._depthStencilFormat             = RHIFormat::Unknown;
        desc._renderState._bEnableDepthWrite = SW_FALSE;
        return desc;
    }

    namespace
    {
        struct Light2DCookieAtlasInternal
        {
            /** @brief 아틀라스 렌더 타깃의 이름입니다(텍스처 캐시 밖 — 렌더러가 소유한다). */
            static constexpr string_view kAtlasName = "light2dcookieatlas";

            static TextureCache* findTextureCache()
            {
                if ( engine::areEngineSubsystemsBound() == false )
                    return nullptr;
                return &engine::getSubsystem<AssetManager>().getAssetCache<TextureCache>();
            }
        };
    } // namespace

    Light2DCookieAtlas::Light2DCookieAtlas() = default;

    Light2DCookieAtlas::~Light2DCookieAtlas() = default;

    void Light2DCookieAtlas::computeCellRect( uint32 cell, uint32& outX, uint32& outY, uint32& outSize )
    {
        outSize = shaderslot::kLight2DCookieAtlasSize / shaderslot::kLight2DCookieCellsPerRow;
        outX    = ( cell % shaderslot::kLight2DCookieCellsPerRow ) * outSize;
        outY    = ( cell / shaderslot::kLight2DCookieCellsPerRow ) * outSize;
    }

    uint32 Light2DCookieAtlas::findFreeCell() const
    {
        for ( uint32 cell = 0; cell < shaderslot::kLight2DCookieCellCount; ++cell )
        {
            bool bTaken = false;
            for ( const Entry& entry : _listEntry )
            {
                bTaken = bTaken || entry._cell == cell;
            }
            if ( bTaken == false )
                return cell;
        }
        return shaderslot::kLight2DCookieCellCount;
    }

    const Texture2D* Light2DCookieAtlas::findAtlas() const
    {
        return ( _atlas != nullptr && _atlas->isRHIValid() ) ? _atlas.get() : nullptr;
    }

    void Light2DCookieAtlas::assignCells( IRHIDevice* pDevice, const vector<GPULightCookie>& listCookie, vector<GPULight>& inoutListLight )
    {
        using Internal       = Light2DCookieAtlasInternal;
        _bHasCookies         = SW_FALSE;
        TextureCache* pCache = Internal::findTextureCache();
        if ( pDevice == nullptr || pCache == nullptr )
            return;
        for ( Entry& entry : _listEntry )
        {
            entry._bUsed = SW_FALSE;
        }

        if ( listCookie.empty() == false && _atlas == nullptr )
        {
            _atlas = make_unique<Texture2D>();
            if ( _atlas->createRenderTarget( pDevice, Internal::kAtlasName, shaderslot::kLight2DCookieAtlasSize, shaderslot::kLight2DCookieAtlasSize, RHIFormat::R8G8B8A8_UNORM,
                                             RenderTargetColorSpace::Linear ) ==
                 false )
            {
                SW_LOG_ERROR_ID( "Light2DCookieAtlas.DLightCookieAtlas", "The 2D light cookie atlas render target could not be created - cookie lights draw without cookies" );
                _atlas.reset();
            }
        }
        const Texture2D* pAtlas = findAtlas();
        // 디바이스가 바뀌어 아틀라스를 새로 만들었으면 내용이 비었다 — 모든 칸을 다시 그린다.
        const RHITextureHandle atlasHandle     = pAtlas != nullptr ? pAtlas->getHandle() : RHITextureHandle{ 0 };
        const bool             bAtlasRecreated = atlasHandle != _drawnAtlasHandle;
        _drawnAtlasHandle                      = atlasHandle;

        for ( const GPULightCookie& cookie : listCookie )
        {
            if ( pAtlas == nullptr || cookie._lightIndex >= inoutListLight.size() )
                continue;
            Entry* pEntry = nullptr;
            for ( Entry& entry : _listEntry )
            {
                if ( entry._path == cookie._texturePath )
                    pEntry = &entry;
            }
            if ( pEntry == nullptr )
            {
                const uint32 cell = findFreeCell();
                if ( cell >= shaderslot::kLight2DCookieCellCount )
                {
                    if ( _bOverflowReported == SW_FALSE )
                        SW_LOG_ERROR_ID( "Light2DCookieAtlas.DLightCookiesNeed", "2D light cookies need more than %# atlas cells ('%#' has none) - that light draws without its cookie",
                                         shaderslot::kLight2DCookieCellCount, cookie._texturePath.c_str() );
                    _bOverflowReported = SW_TRUE;
                    continue;
                }
                // 렌더 스레드는 디스크를 기다리지 않는다 — 요청만 내고, 업로드는 이 스레드의 펌프(`TextureCache::completePendingLoads`)가 한다.
                Entry entry{};
                entry._path = cookie._texturePath;
                entry._load = pCache->request( cookie._texturePath.view(), AssetLoadStart::Async, TextureStreamingGroup::NeverStream );
                entry._cell = cell;
                _listEntry.push_back( std::move( entry ) );
                pEntry = &_listEntry.back();
            }
            pEntry->_bUsed = SW_TRUE;
            if ( pEntry->_load.hasFailed() && pEntry->_bFailureReported == SW_FALSE )
            {
                SW_LOG_ERROR_ID( "Light2DCookieAtlas.DLightCookieCould", "2D light cookie '%#' could not be loaded (%#) - that light draws without its cookie", cookie._texturePath.c_str(),
                                 pEntry->_load.getError().c_str() );
                pEntry->_bFailureReported = SW_TRUE;
            }
            if ( pEntry->findReadyTexture() == nullptr )
                continue; // 읽는 중이거나 못 읽었다 — 칸 번호를 적지 않아 그 빛은 쿠키 없이 그린다
            inoutListLight[cookie._lightIndex]._extra._w = static_cast<float32>( pEntry->_cell );
            _bHasCookies                                 = SW_TRUE;
        }

        // 안 쓰인 쿠키는 칸과 텍스처를 돌려준다(다음 프레임에 다른 쿠키가 그 칸을 받는다).
        for ( size_t index = 0; index < _listEntry.size(); )
        {
            if ( _listEntry[index]._bUsed == SW_TRUE )
            {
                ++index;
                continue;
            }
            _listEntry.erase( _listEntry.begin() + static_cast<std::ptrdiff_t>( index ) );
        }
        // 그릴 칸 — 새 칸, 텍스처가 다시 읽힌 칸(핸들이 바뀜), 아틀라스가 새로 만들어진 프레임의 모든 칸.
        for ( Entry& entry : _listEntry )
        {
            const Texture2D* pTexture = entry.findReadyTexture();
            if ( pTexture == nullptr )
                continue;
            const RHITextureHandle handle = pTexture->getHandle();
            // 내용이 바뀌면(밉 올리기 · 핫 리로드 · 장치 교체) 텍스처 핸들이 바뀐다 — SRV 번호는 그대로라(R-6) 핸들로 견준다. 전역 다시 읽기 세대는 보지 않는다.
            const bool bChanged = bAtlasRecreated || handle != entry._drawnHandle;
            if ( ( bChanged || entry._bRedrawNextFrame == SW_TRUE ) && handle != nullptr )
            {
                _listPendingDraw.push_back( CellDraw{ entry._cell, pTexture } );
                entry._drawnHandle = handle;
                // 블릿은 쿠키를 SRV 번호로 읽는다. 로드 때 예약한 번호를 업로드가 다시 묶으면 셰이더 가시 사본은 다음 프레임부터 새 텍스처라(D3D12 · Vulkan),
                // 이번 블릿은 로드 중 자리 텍스처를 구웠을 수 있다 — 다음 프레임에 한 번 더 그린다.
                entry._bRedrawNextFrame = bChanged ? SW_TRUE : SW_FALSE;
            }
        }
    }

    void Light2DCookieAtlas::release( IRHIDevice* pDevice )
    {
        _listEntry.clear(); // 핸들이 쥔 참조를 놓는다
        _listPendingDraw.clear();
        if ( _atlas != nullptr && pDevice != nullptr )
            _atlas->releaseRHI( pDevice );
        _atlas.reset();
        _drawnAtlasHandle = nullptr;
        _bHasCookies      = SW_FALSE;
    }
} // namespace sw
