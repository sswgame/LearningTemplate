#include "pch.h"

#include "Editor/Panels/RenderTarget/Model/RenderTargetViewModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Editor/Common/EditorProfileScope.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/View/EditorRenderViewSubsystem.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Graphics/Debug/RenderTargetRegistrySubsystem.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Rendering/Renderer/Debug/RenderDebugRegistrySubsystem.h"

namespace sw::editor
{
    namespace
    {
        /// @brief 자동일 때 스냅샷을 다시 읽는 간격(UI 프레임)입니다. 읽기는 GPU 를 기다리므로 매 프레임 하지 않는다.
        constexpr uint32 kAutoRefreshFrames = 30;

        /** @brief ImGui 텍스처 등록 창구입니다(에디터 범위가 먼저 내려갔으면 nullptr). */
        EditorRenderViewSubsystem* findRenderView()
        {
            return editor::findSubsystem<EditorRenderViewSubsystem>();
        }
    } // namespace

    RenderTargetViewModel::RenderTargetViewModel()
        : _listTarget{}
        , _listSerial{ 0 }
        , _selectedName{}
        , _lastGeneration{ 0 }
        , _previewImage{ EditorViewImageUse::DebugTarget }
        , _viewParams{}
        , _pSnapshot{ sw::make_shared<RenderTargetReadback>() }
        , _snapshotPath{}
        , _snapshotHandle{}
        , _snapshotSerial{ 0 }
        , _pSnapshotTextureID{ nullptr }
        , _snapshotDepthRange{ 0.0f, 1.0f }
        , _histogram{}
        , _histogramJob{}
        , _histogramTexture{ 0 }
        , _histogramMip{ 0 }
        , _probedPixel{}
        , _probedTexel{}
        , _mip{ 0 }
        , _pendingReadbackSerial{ 0 }
        , _autoRefreshCountdown{ 0 }
        , _bRefreshRequested{ SW_FALSE }
        , _bSnapshotImageDirty{ SW_FALSE }
        , _bAutoRefresh{ SW_FALSE }
        , _bProbedPixel{ SW_FALSE }
        , _bHasHistogram{ SW_FALSE }
        , _bHistogramDirty{ SW_FALSE }
        , _bExposureDragging{ SW_FALSE }
    {
    }

    void RenderTargetViewModel::gather( RenderTargetViewState& outState )
    {
        refreshTargetsIfStale();
        commitSelection();
        const RenderTargetInfo* pSelected = findSelected();
        if ( pSelected != nullptr && _mip >= pSelected->_mipCount )
            _mip = 0;
        // 고른 타깃이 바뀌면 읽어 둔 픽셀 값은 다른 이미지의 것이다.
        if ( _pSnapshot->_texture != nullptr && hasSnapshot() == false )
            _bProbedPixel = SW_FALSE;
        syncPreviewTexture();
        syncSnapshot();
        syncHistogram();
        applySnapshotTextureIfReady();

        if ( outState._listSerial != _listSerial )
        {
            outState._listTarget = _listTarget;
            outState._listSerial = _listSerial;
        }
        outState._selectedName                           = _selectedName;
        outState._viewParams                             = _viewParams;
        outState._pLiveTextureID                         = _previewImage.getTextureID();
        outState._pSnapshotTextureID                     = _pSnapshotTextureID;
        outState._snapshotDepthRange                     = _snapshotDepthRange;
        outState._histogram                              = _histogram;
        const bool bHistogramOfSnapshot                  = _histogramTexture == _pSnapshot->_texture && _histogramMip == _pSnapshot->_mip;
        outState._bHasHistogram                          = _bHasHistogram != SW_FALSE && bHistogramOfSnapshot && hasSnapshot() ? SW_TRUE : SW_FALSE;
        outState._probedPixel                            = _probedPixel;
        outState._probedTexel                            = _probedTexel;
        outState._mip                                    = _mip;
        const RenderDebugRegistrySubsystem* const pDebug = editor::findSubsystem<RenderDebugRegistrySubsystem>();
        outState._frameDebugger                          = pDebug != nullptr ? pDebug->getFrameDebugger() : FrameDebuggerSettings{};
        outState._bHasSnapshot                           = hasSnapshot() ? SW_TRUE : SW_FALSE;
        outState._bAutoRefresh                           = _bAutoRefresh;
        outState._bProbedPixel                           = _bProbedPixel;
    }

    void RenderTargetViewModel::shutdown()
    {
        _previewImage.release();
        releaseSnapshotTexture();
    }

    void RenderTargetViewModel::selectTarget( const string& name )
    {
        _selectedName = name;
    }

    void RenderTargetViewModel::requestRefresh()
    {
        _bRefreshRequested = SW_TRUE;
    }

    void RenderTargetViewModel::setAutoRefresh( bool bAutoRefresh )
    {
        _bAutoRefresh = bAutoRefresh ? SW_TRUE : SW_FALSE;
    }

    void RenderTargetViewModel::setChannel( RenderTargetChannel channel )
    {
        if ( _viewParams._channel == channel )
            return;
        _viewParams._channel = channel;
        _bSnapshotImageDirty = SW_TRUE;
    }

    void RenderTargetViewModel::setExposure( float32 exposure )
    {
        _viewParams.setExposure( exposure );
        _bSnapshotImageDirty = SW_TRUE;
    }

    void RenderTargetViewModel::setExposureDragging( bool bDragging )
    {
        if ( _bExposureDragging != SW_FALSE && bDragging == false )
            _bSnapshotImageDirty = SW_TRUE; // 미뤄 둔 분포를 센다
        _bExposureDragging = bDragging ? SW_TRUE : SW_FALSE;
    }

    void RenderTargetViewModel::setMip( uint32 mip )
    {
        const RenderTargetInfo* pSelected = findSelected();
        const uint32            mipCount  = pSelected != nullptr ? MathUtil::max( pSelected->_mipCount, 1u ) : 1u;
        _mip                              = MathUtil::min( mip, mipCount - 1u );
    }

    void RenderTargetViewModel::setStopAfterPass( const string& passName )
    {
        RenderDebugRegistrySubsystem* const pDebug = editor::findSubsystem<RenderDebugRegistrySubsystem>();
        if ( pDebug == nullptr )
            return;
        FrameDebuggerSettings frameDebuggerSettings{};
        frameDebuggerSettings._stopPass = passName;
        frameDebuggerSettings._stopDraw = MathUtil::kMaxUInt32; // 그 패스의 드로우는 모두 — 패스 끝이 경계다
        frameDebuggerSettings._bEnabled = passName.empty() ? SW_FALSE : SW_TRUE;
        pDebug->setFrameDebugger( frameDebuggerSettings );
        // 그림이 바뀐다 — 스냅샷을 다시 읽는다(멈춤은 다음 프레임부터 듣는다).
        _bRefreshRequested = SW_TRUE;
    }

    void RenderTargetViewModel::setLinearizeDepth( bool bLinearize )
    {
        _viewParams._bLinearizeDepth = bLinearize ? SW_TRUE : SW_FALSE;
        _bSnapshotImageDirty         = SW_TRUE;
    }

    void RenderTargetViewModel::setAutoDepthRange( bool bAutoRange )
    {
        _viewParams._bAutoDepthRange = bAutoRange ? SW_TRUE : SW_FALSE;
        _bSnapshotImageDirty         = SW_TRUE;
    }

    void RenderTargetViewModel::setDepthPlanes( float32 nearPlane, float32 farPlane )
    {
        _viewParams.setDepthPlanes( nearPlane, farPlane );
        _bSnapshotImageDirty = SW_TRUE;
    }

    void RenderTargetViewModel::setFixedRange( bool bFixed )
    {
        _viewParams._bFixedRange = bFixed ? SW_TRUE : SW_FALSE;
        _bSnapshotImageDirty     = SW_TRUE;
    }

    void RenderTargetViewModel::setValueRange( float32 low, float32 high )
    {
        _viewParams.setValueRange( low, high );
        _bSnapshotImageDirty = SW_TRUE;
    }

    bool RenderTargetViewModel::probePixel( const float2& localPosition, const float2& drawSize, RenderTargetPixelProbe& outProbe )
    {
        const RenderTargetInfo* pSelected = findSelected();
        if ( pSelected == nullptr || hasSnapshot() == false )
            return false;
        int2 texel{};
        if ( RenderTargetViewParams::mapPreviewToTexel( localPosition, drawSize, _pSnapshot->_layout._width, _pSnapshot->_layout._height, texel ) == false )
            return false;
        float4     value{};
        const bool bDepth = pSelected->_bDepth != SW_FALSE;
        if ( RenderTargetReadback::readPixel( _pSnapshot->_byte, _pSnapshot->_layout, pSelected->_format, bDepth, static_cast<uint32>( texel._x ),
                                              static_cast<uint32>( texel._y ), value ) == false )
            return false;
        _probedPixel  = value;
        _probedTexel  = texel;
        _bProbedPixel = SW_TRUE;

        outProbe._texel    = texel;
        outProbe._value    = value;
        outProbe._bDepth   = bDepth ? SW_TRUE : SW_FALSE;
        outProbe._bGBuffer = SW_FALSE;
        outProbe._listDecodedValue.clear();
        if ( bDepth )
        {
            outProbe._linearDepth  = RenderTargetViewParams::linearizeDepth( value._x, _viewParams._nearPlane, _viewParams._farPlane );
            outProbe._channelCount = 1;
            return true;
        }
        // G버퍼 첨부면 명세(`GBufferAttachmentDesc`)의 뜻으로 채널을 이름 짓고 값을 푼다(노멀은 옥타헤드럴을 풀어 단위 벡터) — 셰이더 읽기와 같은 식이다.
        const GBufferAttachmentDesc* pDesc = GBufferLayout::findAttachment( pSelected->_name );
        outProbe._channelCount             = RenderTargetReadback::getChannelCount( pSelected->_format, false );
        for ( uint32 channelIndex = 0; channelIndex < 4; ++channelIndex )
        {
            outProbe._arrMeaning[channelIndex] = ( pDesc != nullptr && channelIndex < pDesc->_channelCount ) ? pDesc->_arrChannel[channelIndex]._pMeaning : nullptr;
        }
        if ( pDesc != nullptr )
        {
            outProbe._bGBuffer = SW_TRUE;
            GBufferLayout::decodeTexel( *pDesc, value, outProbe._listDecodedValue );
        }
        return true;
    }

    void RenderTargetViewModel::refreshTargetsIfStale()
    {
        // 엔진 서비스는 에디터 로케이터로 받는다. `EngineSubsystems.h` 는 Engine/App/Test 전용이다.
        RenderTargetRegistrySubsystem& registry = editor::getSubsystem<RenderTargetRegistrySubsystem>();

        const uint64 generation = registry.getGeneration();
        if ( generation == _lastGeneration && _listTarget.empty() == false )
            return;

        _lastGeneration = generation;
        registry.snapshot( _listTarget );
        ++_listSerial;

        // 목록이 새로 만들어졌으면 보관하고 있던 텍스처 id 는 이미 사라진 핸들을 가리킬 수 있다.
        // 창 크기가 바뀌면 트랜지언트가 모두 다시 만들어지는데, 그때 그대로 그리면 백엔드가 죽는다.
        _previewImage.release();
    }

    void RenderTargetViewModel::commitSelection()
    {
        // 고른 것이 사라졌으면(파이프라인이 바뀌었다) 선택을 놓는다. 없는 이름을 보관하고 있으면 미리보기가 영영 빈 채로 남는다.
        if ( _selectedName.empty() == false && findSelected() == nullptr )
            _selectedName.clear();
        if ( _selectedName.empty() == false )
            return;

        // 아무것도 고르지 않았으면 화면에 나가는 것을 고른다. 열자마자 지금 보이는 이미지가 뜬다.
        // 이름순 첫 번째로 두면 AOColor 가 잡혀서 "이게 뭐지" 부터 시작하게 된다.
        for ( const RenderTargetInfo& info : _listTarget )
        {
            if ( info._bPresented != SW_FALSE )
            {
                _selectedName = info._name;
                return;
            }
        }
        for ( const RenderTargetInfo& info : _listTarget )
        {
            if ( info._bDepth == SW_FALSE )
            {
                _selectedName = info._name;
                return;
            }
        }
    }

    bool RenderTargetViewModel::hasSnapshot() const
    {
        const RenderTargetInfo* pSelected = findSelected();
        return pSelected != nullptr && _pSnapshot->_bSucceeded != SW_FALSE && _pSnapshot->_texture == pSelected->_texture && _pSnapshot->_mip == _mip;
    }

    void RenderTargetViewModel::releaseSnapshotTexture()
    {
        EditorRenderViewSubsystem* pRenderView = findRenderView();
        if ( pRenderView != nullptr )
            pRenderView->unregisterUITexture( _pSnapshotTextureID );
        _pSnapshotTextureID = nullptr;
        if ( _snapshotPath.empty() )
            return;
        // 이미 낸 draw 스냅샷이 이 텍스처를 그릴 수 있다 — 참조(로드 핸들)는 그 프레임들 뒤에 놓는다.
        if ( pRenderView != nullptr )
            pRenderView->retireAfterDrawn( _snapshotHandle );
        _snapshotHandle = TextureHandle{};
        if ( AssetManager* pAssets = editor::findSubsystem<AssetManager>() )
            pAssets->getAssetCache<TextureCache>().releaseCPUTexture( _snapshotPath );
        _snapshotPath.clear();
    }

    void RenderTargetViewModel::applySnapshotTextureIfReady()
    {
        if ( _pSnapshotTextureID != nullptr || _snapshotHandle.isReady() == false )
            return;
        EditorRenderViewSubsystem* pRenderView   = findRenderView();
        const Texture2D*           pTexture      = editor::getSubsystem<AssetManager>().getAssetCache<TextureCache>().find( _snapshotPath );
        const bool                 bTextureReady = pTexture != nullptr && pTexture->isRHIValid();
        if ( bTextureReady == false || pRenderView == nullptr )
            return;
        _pSnapshotTextureID = pRenderView->registerUITexture( pTexture->getHandle(), pTexture->getRenderTargetColorSpace() );
    }

    void RenderTargetViewModel::syncPreviewTexture()
    {
        const RenderTargetInfo* pSelected = findSelected();
        // 깊이 첨부는 등록하지 않는다. 색으로 샘플링할 수 없어 CPU 스냅샷(선형화한 회색)으로 본다.
        const bool bPreviewable = ( pSelected != nullptr ) && ( pSelected->_bDepth == SW_FALSE );
        // 렌더 그래프 첨부는 텍스처 객체가 없어 렌더 타깃 색 공간도 없다(`DebugTarget` — 형식만 본다, 디버그 뷰라 담긴 값 그대로).
        _previewImage.sync( bPreviewable ? pSelected->_texture : RHITextureHandle{} );
    }

    void RenderTargetViewModel::syncSnapshot()
    {
        RenderTargetRegistrySubsystem& registry           = editor::getSubsystem<RenderTargetRegistrySubsystem>();
        const RenderTargetInfo*        pSelected          = findSelected();
        const bool                     bTargetNotReadable = pSelected == nullptr || RenderTargetReadback::isDecodableFormat( pSelected->_format, pSelected->_bDepth != SW_FALSE ) == false;
        if ( bTargetNotReadable )
            return;

        // 도착한 결과를 받는다. 다른 타깃의 결과(고르기를 바꾼 사이 도착)는 버리고 다시 읽는다.
        if ( _pendingReadbackSerial != 0 && registry.getReadbackSerial() == _pendingReadbackSerial )
        {
            _pendingReadbackSerial = 0;
            SW_EDITOR_PROFILE_SCOPE( "renderTargets.copyReadback" );
            shared_ptr<RenderTargetReadback> pArrived = sw::make_shared<RenderTargetReadback>();
            const bool                       bCopied  = registry.copyReadback( *pArrived );
            if ( bCopied )
                _pSnapshot = std::move( pArrived );
            const bool bSelectedRead = bCopied && _pSnapshot->_texture == pSelected->_texture && _pSnapshot->_mip == _mip;
            if ( bSelectedRead )
                _bSnapshotImageDirty = SW_TRUE;
        }

        // 다시 읽을 때: 고른 타깃의 스냅샷이 없을 때, 다시 읽기 요청, 자동 간격.
        bool bWantReadback = ( _pSnapshot->_texture != pSelected->_texture ) || ( _pSnapshot->_mip != _mip ) || ( _bRefreshRequested != SW_FALSE );
        if ( _bAutoRefresh != SW_FALSE )
        {
            if ( _autoRefreshCountdown == 0 )
            {
                bWantReadback         = true;
                _autoRefreshCountdown = kAutoRefreshFrames;
            }
            else
            {
                --_autoRefreshCountdown;
            }
        }
        if ( bWantReadback && _pendingReadbackSerial == 0 )
        {
            _pendingReadbackSerial = registry.requestReadback( pSelected->_texture, _mip );
            _bRefreshRequested     = SW_FALSE;
        }

        if ( _bSnapshotImageDirty != SW_FALSE )
        {
            _bSnapshotImageDirty = SW_FALSE;
            rebuildSnapshotTexture();
        }
    }

    void RenderTargetViewModel::syncHistogram()
    {
        RenderTargetHistogramResult result{};
        EditorJobPoll               poll = _histogramJob.take( result );
        if ( poll == EditorJobPoll::Ready )
        {
            _histogram        = result._histogram;
            _histogramTexture = result._texture;
            _histogramMip     = result._mip;
            _bHasHistogram    = result._bBuilt ? SW_TRUE : SW_FALSE;
        }
        // 도는 잡이 있으면 새로 내지 않는다 — 새 요청은 앞 결과를 버리므로, 세는 것보다 자주 갱신하면 분포가 영영 안 나온다.
        const RenderTargetInfo* pSelected  = findSelected();
        const bool              bCanStart  = poll != EditorJobPoll::Running && _bHistogramDirty != SW_FALSE;
        const bool              bHasTarget = pSelected != nullptr && hasSnapshot();
        if ( bCanStart && bHasTarget )
        {
            _bHistogramDirty = SW_FALSE;
            RenderTargetHistogramInput input{};
            input._pSnapshot  = _pSnapshot;
            input._viewParams = _viewParams;
            input._pTasks     = editor::findSubsystem<TaskSubsystem>();
            input._format     = pSelected->_format;
            input._bDepth     = pSelected->_bDepth != SW_FALSE;
            _histogramJob.start<&RenderTargetViewModel::countHistogram>( "renderTargets.histogram", std::move( input ) );
            poll = EditorJobPoll::Running;
        }
        EditorRenderViewSubsystem* const pRenderView = findRenderView();
        if ( poll == EditorJobPoll::Running && pRenderView != nullptr )
            pRenderView->requestAnimationFrame(); // 끝난 분포를 받을 프레임이 온다(에디터 유휴로 들지 않는다)
    }

    optional<RenderTargetHistogramResult> RenderTargetViewModel::countHistogram( const RenderTargetHistogramInput& input, const StopToken& /*stopToken*/ )
    {
        const RenderTargetReadback& snapshot = *input._pSnapshot;
        RenderTargetHistogramResult result{};
        result._texture = snapshot._texture;
        result._mip     = snapshot._mip;
        result._bBuilt  = result._histogram.build( snapshot._byte, snapshot._layout, input._format, input._bDepth, input._viewParams, input._pTasks );
        return result;
    }

    void RenderTargetViewModel::rebuildSnapshotTexture()
    {
        const RenderTargetInfo* pSelected = findSelected();
        releaseSnapshotTexture();
        if ( pSelected == nullptr || hasSnapshot() == false )
        {
            _bHasHistogram = SW_FALSE;
            return;
        }
        // 분포는 색 그대로 보기(GPU 텍스처)에서도 센다 — 스냅샷은 고르면 늘 읽는다. 노출을 끄는 동안은 지난 분포를 둔다(화소를 두 번 훑는다).
        if ( _bExposureDragging == SW_FALSE )
            _bHistogramDirty = SW_TRUE;

        // 창이 GPU 텍스처를 그대로 그리는 보기면 CPU 미리보기를 만들지 않는다(자동 새로 고침마다 화소를 모두 바꾸던 일).
        const bool bLiveView = _viewParams.needsSnapshotImage( pSelected->_bDepth != SW_FALSE ) == false && _mip == 0;
        if ( bLiveView )
            return;

        SW_EDITOR_PROFILE_SCOPE( "renderTargets.previewImage" );
        RenderTargetPreviewImage image{};
        if ( RenderTargetViewParams::makePreviewImage( _pSnapshot->_byte, _pSnapshot->_layout, pSelected->_format, pSelected->_bDepth != SW_FALSE, _viewParams,
                                                       image ) == false )
            return;
        _snapshotDepthRange = float2{ image._depthLow, image._depthHigh };

        IRHIDevice* const pDevice = editor::getSubsystem<EditorRenderViewSubsystem>().getRHIDevice();
        if ( pDevice == nullptr )
            return;
        // 스냅샷마다 새 경로다. 쓰던 것에 다시 올리면 아직 그것을 그리는 프레임과 겹친다(옛 것은 위 해제가 그 프레임들 뒤에 놓는다).
        TextureCache&                            textures = editor::getSubsystem<AssetManager>().getAssetCache<TextureCache>();
        StringBuilder<constant::buffer::kMax256> snapshotPathBuilder;
        snapshotPathBuilder.appendFormat( "%#editor/rendertargetpreview%#", TextureCache::kCPUTexturePrefix, ++_snapshotSerial );
        _snapshotPath = snapshotPathBuilder.toString();
        if ( textures.createCPUTexture( _snapshotPath, image._width, image._height, std::move( image._byte ) ) == false )
        {
            SW_LOG_WARNING_ID( "RenderTargetPanel.RenderTargetPreviewX", "Render target preview %#x%# could not be made ('%#')", image._width, image._height, _snapshotPath.c_str() );
            _snapshotPath.clear();
            return;
        }
        _snapshotHandle = textures.request( _snapshotPath, ExecutionPlacement::Worker, TextureStreamingGroup::NeverStream );
        applySnapshotTextureIfReady();
    }
} // namespace sw::editor
