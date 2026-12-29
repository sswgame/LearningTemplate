#include "pch.h"

#include "Engine/Rendering/Renderer/Canvas/CanvasTextureReferences.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Graphics/Canvas/CanvasDrawList.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/Rendering/Renderer/Frame/Resource/RenderPSOCache.h"

namespace sw
{
    CanvasTextureReferences::CanvasTextureReferences()
        : _pathTextures{}
        , _listTarget{}
    {
    }

    CanvasTextureReferences::~CanvasTextureReferences() = default;

    void CanvasTextureReferences::prepareTargets( IRHIDevice& device, const CanvasFrameData& frame, const RenderPSOCache& psoCache )
    {
        for ( CanvasTargetReference& state : _listTarget )
        {
            state._bSeen = SW_FALSE;
        }
        const bool bServices = engine::EngineScopeUtil::isEveryEngineSubsystemBound();
        for ( const CanvasTargetDrawList& target : frame._listTarget )
        {
            CanvasTargetReference* pState = findTarget( target._targetPath );
            const bool             bNew   = pState == nullptr;
            if ( bNew )
            {
                pState        = &_listTarget.emplace_back();
                pState->_path = target._targetPath;
            }
            pState->_bSeen = SW_TRUE;
            if ( bServices == false )
                continue;
            uint32 width  = 0;
            uint32 height = 0;
            if ( toTargetExtent( target._pList->_targetSize._x, target._pList->_targetSize._y, width, height ) == false )
            {
                if ( bNew ) // 대상마다 한 번만 남긴다. 크기가 맞을 때까지 빌리지도 그리지도 않는다
                {
                    SW_LOG_ERROR_ID( "Canvas.CanvasTargetSizeInvalid", "Canvas target '%#' has size %#x%# outside 1..%# - it is not drawn", target._targetPath.c_str(),
                                     target._pList->_targetSize._x, target._pList->_targetSize._y, constant::texture::kMaxDimension2D );
                }
                continue;
            }
            TextureCache& textures = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<TextureCache>();
            if ( pState->_pTexture != nullptr )
            {
                // 위젯이 그리기 크기를 바꿨으면 텍스처를 그 크기로 다시 만든다(같은 객체, 새 GPU 자원). 다시 만든 텍스처는 비어 있으므로 다시 그린다.
                const bool bResized = pState->_pTexture->getWidth() != width || pState->_pTexture->getHeight() != height;
                if ( bResized && textures.resizeRenderTarget( target._targetPath.view(), width, height, &device ) )
                    pState->_drawnRevision = 0;
                continue;
            }
            // 머티리얼과 같은 경로로 캐시에 요청한다 — 처음 만드는 크기는 위젯의 그리기 크기다. 렌더 타깃을 그려지기 전 상태로 두는 0 채우기 전송은 진행 중인 프레임 뒤에
            // 실행되므로(전송 계약 3) 그 자리에서 기다리면 앞 프레임의 GPU 일을 기다린다 — 이 스레드의 펌프가 끝내고, 그 전 프레임은 이 대상을 그리지 않는다.
            if ( pState->_load.isValid() == false )
            {
                textures.getRenderTargetDeclarationSink().declareRenderTarget( target._targetPath.view(), width, height, RenderTargetColorSpace::DisplaySignal ); // Canvas 는 감마 공간에 그린다
                pState->_load = textures.request( target._targetPath.view(), TaskExecutionThread::Worker, TextureStreamingGroup::NeverStream );
            }
            if ( pState->_load.isReady() == false )
                continue; // 만드는 중이거나 만들지 못했다(이유는 캐시가 남겼다 — 실패한 핸들을 쥐어 다시 묻지 않는다)
            pState->_pTexture      = pState->_load.getOperation()->getTexture();
            pState->_drawnRevision = 0;
            // 준비될 때 한 번 대상 포맷을 셋업 PSO 와 대조한다 — 없으면 거절을 알리고 그리지 않는다(`CanvasRenderer::drawTargets` 는 다른 포맷의 PSO 로 대신 그리지 않는다).
            RHIPipelineStateHandle pso{ 0 };
            const bool             bHasPSO = psoCache.tryGetOutputPSO( "Canvas", pState->_pTexture->getFormat(), pso ) && pso != nullptr;
            if ( bHasPSO == false )
            {
                SW_LOG_ERROR_ID( "Canvas.CanvasTargetFormatNo", "Canvas target '%#' has format %# with no canvas PSO from setup - it is rejected and never drawn (add the format to FramePSOManager::collectOutputPSOJobs)",
                                 target._targetPath.c_str(), static_cast<uint32>( pState->_pTexture->getFormat() ) );
            }
        }

        // 이번 목록에 없는 대상(위젯 컴포넌트가 사라졌다)은 돌려준다.
        // 지운 칸의 핸들이 쥔 참조를 놓는다(캐시에 돌려준다).
        VectorUtil::removeIf( _listTarget, []( const CanvasTargetReference& state )
        { return state._bSeen != SW_TRUE; } );
    }

    void CanvasTextureReferences::requestPathTextures( const CanvasDrawList& list )
    {
        for ( const CanvasBatch& batch : list._listBatch )
        {
            for ( uint32 slot = 0; slot < batch._textureCount; ++slot )
            {
                const hashed_string& path = batch._arrTexture[slot]._texturePath;
                if ( path.empty() || batch._arrTexture[slot]._texture != nullptr )
                    continue;
                // 다 읽기 전 프레임은 그 이미지를 빼고 그린다(`PathTextureSet`).
                _pathTextures.request( path );
            }
        }
    }

    bool CanvasTextureReferences::toTargetExtent( float32 width, float32 height, uint32& outWidth, uint32& outHeight )
    {
        // 이 꼴의 비교는 NaN 이면 false 라 NaN 도 함께 걸러진다.
        constexpr float32 kMax         = static_cast<float32>( constant::texture::kMaxDimension2D );
        const bool        bWidthValid  = 1.0f <= width && width <= kMax;
        const bool        bHeightValid = 1.0f <= height && height <= kMax;
        if ( bWidthValid == false || bHeightValid == false )
            return false;
        outWidth  = static_cast<uint32>( width );
        outHeight = static_cast<uint32>( height );
        return true;
    }

    CanvasTargetReference* CanvasTextureReferences::findTarget( const hashed_string& path )
    {
        return VectorUtil::findBy<&CanvasTargetReference::_path>( _listTarget, path );
    }

    void CanvasTextureReferences::release()
    {
        // 경로 이미지 · 렌더 타깃의 참조는 핸들이 쥐었다 — 놓으면 캐시에 돌려준다(`Material::releaseTextureAssets` 와 같다).
        _pathTextures.release();
        _listTarget.clear();
    }
} // namespace sw
